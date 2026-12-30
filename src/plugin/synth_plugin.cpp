/* Copyright 2013-2019 Matt Tytel
 *
 * pylon is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * pylon is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with pylon.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "synth_plugin.h"
#if !HEADLESS
#include "linux_window_helper.h"
#endif
#include "nova_ipc_server.h"
#include "nova_output_bus.h"
#include "nova_pitch_processor.h"
#include "nova_session_key.h"
#include "nova_spectral_morph.h"
#include "synth_editor.h"
#include "sound_engine.h"
#include "load_save.h"

#include <unistd.h>
#include <unordered_set>
#if defined(__linux__) && !HEADLESS
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#endif

SynthPlugin::SynthPlugin()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", AudioChannelSet::stereo(), true)
                         .withInput("Kick / Rhythm", AudioChannelSet::stereo(), false)
                         .withInput("Vocal / Lead", AudioChannelSet::stereo(), false)
                         .withOutput("Output", AudioChannelSet::stereo(), true)),
      audio_hold_samples_(0),
      synth_hold_samples_(0),
      tail_hold_samples_(0),
      sc_kick_bus_hold_samples_(0),
      sc_vox_bus_hold_samples_(0),
      last_reported_latency_(0),
      was_idle_(false),
#if NOVA_FX_PLUGIN
      tail_from_audio_(true),
#else
      tail_from_audio_(false),
#endif
      alive_flag_(std::make_shared<std::atomic<bool>>(true))
{
  last_seconds_time_ = 0.0;

  vital::Value* bpm_control = controls_.count("beats_per_minute") ? controls_["beats_per_minute"] : nullptr;

  // Expose Macro 1..8 (CUTOFF..AIR) as the top 8 VST3 parameters (indices 0..7)
  // for instant Bitwig Remote Control Page 1 binding on Akai MPK / PreSonus ATOM.
  for (int m = 1; m <= vital::kNumTotalMacros; ++m) {
    std::string mname = "macro_control_" + std::to_string(m);
    if (controls_.count(mname) == 0 || bridge_lookup_.count(mname) > 0)
      continue;
    ValueBridge* bridge = new ValueBridge(mname, controls_[mname]);
    bridge->setBpmValue(bpm_control);
    bridge->setListener(this);
    bridge_lookup_[mname] = bridge;
    addParameter(bridge);
  }

  int num_params = vital::Parameters::getNumParameters();
  for (int i = 0; i < num_params; ++i) {
    const vital::ValueDetails* details = vital::Parameters::getDetails(i);
    if (controls_.count(details->name) == 0 || bridge_lookup_.count(details->name) > 0)
      continue;

    ValueBridge* bridge = new ValueBridge(details->name, controls_[details->name]);
    bridge->setBpmValue(bpm_control);
    bridge->setListener(this);
    bridge_lookup_[details->name] = bridge;
    addParameter(bridge);
  }

  bypass_parameter_ = bridge_lookup_["bypass"];

  // Wire atomic 128-bit held-note mask into NovaPitchProcessor for Vocoder Mode 0 chord lock
  if (engine_ && engine_->getNovaPitchProcessor())
    engine_->getNovaPitchProcessor()->setHeldNoteMaskPtr(&held_notes_lo_, &held_notes_hi_);

  // Load optional direct hardware MIDI CC map (~/.novasynth/hardware_map.json)
  if (midi_manager_) {
    File hw_map = File::getSpecialLocation(File::userHomeDirectory)
                      .getChildFile(".novasynth")
                      .getChildFile("hardware_map.json");
    if (hw_map.existsAsFile()) {
      try {
        json j = json::parse(hw_map.loadFileAsString().toStdString());
        if (j.is_object() && j.count("cc_map") && j["cc_map"].is_object()) {
          MidiManager::midi_map mmap = midi_manager_->getMidiLearnMap();
          for (auto it = j["cc_map"].begin(); it != j["cc_map"].end(); ++it) {
            int cc = std::atoi(it.key().c_str());
            if (cc < 0 || cc > 127 || !it.value().is_string())
              continue;
            std::string pname = it.value().get<std::string>();
            if (vital::Parameters::isParameter(pname))
              mmap[cc][pname] = &vital::Parameters::getDetails(pname);
          }
          midi_manager_->setMidiLearnMap(mmap);
        }
      }
      catch (...) {
      }
    }
  }

  // Sync initial key/scale from ~/.local/state/nova/session-context.json if present
  {
    nova_key::SessionContext ctx;
    if (nova_key::readSessionContext(ctx) && ctx.valid) {
      if (controls_.count("nova_key_root"))
        controls_["nova_key_root"]->set(static_cast<vital::mono_float>(ctx.key_root));
      if (controls_.count("nova_key_scale"))
        controls_["nova_key_scale"]->set(static_cast<vital::mono_float>(ctx.scale_id));
      if (controls_.count("sample_transpose_quantize"))
        controls_["sample_transpose_quantize"]->set(
            static_cast<vital::mono_float>(nova_key::vitalTransposeQuantizeMask(ctx.key_root, ctx.scale_id)));
    }
  }

  // Pre-cache raw vital::Value* pointers once so publishRealtimeInfoSnapshot() is 100% lock-free & allocation-free
  auto lookupControl = [this](const char* name) -> vital::Value* {
    auto it = controls_.find(name);
    return (it != controls_.end()) ? it->second : nullptr;
  };
  for (int i = 0; i < vital::kNumTotalMacros; ++i) {
    std::string key = "macro_control_" + std::to_string(i + 1);
    auto it = controls_.find(key);
    rt_ptrs_.macros[static_cast<size_t>(i)] = (it != controls_.end()) ? it->second : nullptr;
    realtime_info_.macros[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
  }
  rt_ptrs_.env_1_attack = lookupControl("env_1_attack");
  rt_ptrs_.env_1_decay = lookupControl("env_1_decay");
  rt_ptrs_.beats_per_minute = lookupControl("beats_per_minute");
  rt_ptrs_.nova_key_root = lookupControl("nova_key_root");
  rt_ptrs_.nova_key_scale = lookupControl("nova_key_scale");
  rt_ptrs_.nova_pitch_snap = lookupControl("nova_pitch_snap");
  rt_ptrs_.nova_pitch_speed = lookupControl("nova_pitch_speed");
  rt_ptrs_.nova_pitch_smooth = lookupControl("nova_pitch_smooth");
  rt_ptrs_.nova_pitch_humanize = lookupControl("nova_pitch_humanize");
  rt_ptrs_.nova_pitch_note_mask = lookupControl("nova_pitch_note_mask");
  rt_ptrs_.nova_pitch_mix = lookupControl("nova_pitch_mix");
  rt_ptrs_.nova_formant_shift = lookupControl("nova_formant_shift");
  rt_ptrs_.nova_vocal_double = lookupControl("nova_vocal_double");
  rt_ptrs_.nova_harmony_mix = lookupControl("nova_harmony_mix");
  rt_ptrs_.nova_harmony_mode = lookupControl("nova_harmony_mode");
  rt_ptrs_.nova_vocoder_mix = lookupControl("nova_vocoder_mix");
  rt_ptrs_.nova_vocoder_mode = lookupControl("nova_vocoder_mode");
  rt_ptrs_.nova_midi_vocal_mix = lookupControl("nova_midi_vocal_mix");
  rt_ptrs_.nova_midi_vocal_formant = lookupControl("nova_midi_vocal_formant");
  rt_ptrs_.nova_neural_timbre_mix = lookupControl("nova_neural_timbre_mix");
  rt_ptrs_.nova_neural_timbre_formant = lookupControl("nova_neural_timbre_formant");
  rt_ptrs_.nova_neural_timbre_preserve = lookupControl("nova_neural_timbre_preserve");
  rt_ptrs_.nova_sub_mono_hz = lookupControl("nova_sub_mono_hz");
  rt_ptrs_.nova_pocket_hpf_hz = lookupControl("nova_pocket_hpf_hz");
  rt_ptrs_.nova_pump_depth = lookupControl("nova_pump_depth");
  rt_ptrs_.nova_pump_rate = lookupControl("nova_pump_rate");
  rt_ptrs_.nova_pump_shape = lookupControl("nova_pump_shape");
  rt_ptrs_.nova_output_trim_db = lookupControl("nova_output_trim_db");
  rt_ptrs_.nova_stutter_clean = lookupControl("nova_stutter_clean");
  rt_ptrs_.nova_comp_stereo_link = lookupControl("nova_comp_stereo_link");
  rt_ptrs_.nova_comp_sc_hpf_hz = lookupControl("nova_comp_sc_hpf_hz");
  publishRealtimeInfoSnapshot();

  ipc_server_ = std::make_unique<NovaIpcServer>(this);
  ipc_server_->start();
  writer_pid_ = static_cast<uint32_t>(getpid());
#if NOVA_FX_PLUGIN
  riff_shm_ = nova_riff::initRiffShm();
  if (riff_shm_)
    riff_chart_seq_.store(nova_riff::updateMetadata(riff_shm_, ipc_server_->socketPath(), getTrackName()),
                          std::memory_order_relaxed);
#endif
  LoadSave::warmPresetMetaCacheAsync();
}

SynthPlugin::~SynthPlugin() {
  if (alive_flag_)
    alive_flag_->store(false, std::memory_order_release);
  if (ipc_server_)
    ipc_server_->stop();
  ipc_server_.reset();
  midi_manager_ = nullptr;
  keyboard_state_ = nullptr;
}

SynthGuiInterface* SynthPlugin::getGuiInterface() {
  AudioProcessorEditor* editor = getActiveEditor();
  if (editor)
    return dynamic_cast<SynthGuiInterface*>(editor);
  return nullptr;
}

void SynthPlugin::beginChangeGesture(const std::string& name) {
  if (bridge_lookup_.count(name))
    bridge_lookup_[name]->beginChangeGesture();
}

void SynthPlugin::endChangeGesture(const std::string& name) {
  if (bridge_lookup_.count(name))
    bridge_lookup_[name]->endChangeGesture();
}

void SynthPlugin::setValueNotifyHost(const std::string& name, vital::mono_float value) {
  if (in_set_state_.load(std::memory_order_relaxed))
    return;
  if (bridge_lookup_.count(name)) {
    vital::mono_float plugin_value = bridge_lookup_[name]->convertToPluginValue(value);
    bridge_lookup_[name]->setValueNotifyHost(plugin_value);
  }
}

void SynthPlugin::applyHostParameterNotifications(const std::vector<std::string>& names) {
  if (in_set_state_.load(std::memory_order_relaxed))
    return;
  for (const std::string& name : names) {
    auto bit = bridge_lookup_.find(name);
    auto cit = controls_.find(name);
    if (bit == bridge_lookup_.end() || cit == controls_.end() || bit->second == nullptr || cit->second == nullptr)
      continue;
    vital::mono_float live_value = cit->second->value();
    vital::mono_float plugin_value = bit->second->convertToPluginValue(live_value);
    bit->second->beginChangeGesture();
    bit->second->setValueNotifyHost(plugin_value);
    bit->second->endChangeGesture();
  }
}

void SynthPlugin::notifyHostParametersChanged(const std::vector<std::string>& names) {
  if (names.empty() || in_set_state_.load(std::memory_order_relaxed))
    return;

  std::vector<std::string> unique_names;
  unique_names.reserve(names.size());
  std::unordered_set<std::string> seen;
  seen.reserve(names.size());
  for (const std::string& n : names) {
    if (seen.insert(n).second && bridge_lookup_.count(n) > 0)
      unique_names.push_back(n);
  }
  if (unique_names.empty())
    return;

  MessageManager* mm = MessageManager::getInstanceWithoutCreating();
  if (mm != nullptr && !mm->isThisTheMessageThread()) {
    auto alive = alive_flag_;
    SynthPlugin* p = this;
    MessageManager::callAsync([p, alive, batch = std::move(unique_names)]() {
      if (!alive || !alive->load(std::memory_order_acquire) || p == nullptr)
        return;
      p->applyHostParameterNotifications(batch);
    });
    return;
  }

  applyHostParameterNotifications(unique_names);
}

bool SynthPlugin::isTrackNameClaimedByOther(const std::string& track_name) const {
  return ipc_server_ ? ipc_server_->isTrackNameClaimedByOther(track_name) : false;
}

const CriticalSection& SynthPlugin::getCriticalSection() {
  return getCallbackLock();
}

void SynthPlugin::pauseProcessing(bool pause) {
  suspendProcessing(pause);
}

const String SynthPlugin::getName() const {
  return JucePlugin_Name;
}

bool SynthPlugin::isBusesLayoutSupported(const BusesLayout& layouts) const {
  const AudioChannelSet& out = layouts.getMainOutputChannelSet();
  if (out != AudioChannelSet::stereo() && out != AudioChannelSet::mono())
    return false;
  if (layouts.inputBuses.size() > 3)
    return false;
  for (int b = 0; b < layouts.inputBuses.size(); ++b) {
    const AudioChannelSet& in = layouts.inputBuses.getReference(b);
    if (in != AudioChannelSet::disabled() &&
        in != AudioChannelSet::mono() &&
        in != AudioChannelSet::stereo())
      return false;
  }
  return true;
}

const String SynthPlugin::getInputChannelName(int channel_index) const {
  return String(channel_index + 1);
}

const String SynthPlugin::getOutputChannelName(int channel_index) const {
  return String(channel_index + 1);
}

bool SynthPlugin::isInputChannelStereoPair(int index) const {
  return true;
}

bool SynthPlugin::isOutputChannelStereoPair(int index) const {
  return true;
}

bool SynthPlugin::acceptsMidi() const {
#if JucePlugin_WantsMidiInput
  return true;
#else
  return false;
#endif
}

bool SynthPlugin::producesMidi() const {
#if JucePlugin_ProducesMidiOutput
  return true;
#else
  return false;
#endif
}

bool SynthPlugin::silenceInProducesSilenceOut() const {
  return false;
}

double SynthPlugin::getTailLengthSeconds() const {
  return 0.0;
}

const String SynthPlugin::getProgramName(int index) {
  SynthGuiInterface* editor = getGuiInterface();
  if (editor == nullptr || editor->getSynth() == nullptr)
    return "";

  return editor->getSynth()->getPresetName();
}

void SynthPlugin::prepareToPlay(double sample_rate, int buffer_size) {
#if defined(__linux__) && !HEADLESS
  static std::once_flag s_mlock_once;
  std::call_once(s_mlock_once, []() {
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
      const int err = errno;
      if (err != EPERM && err != ENOMEM)
        std::fprintf(stderr, "[NOVA] mlockall skipped (errno=%d: %s)\n", err, std::strerror(err));
    }
  });
#endif
  engine_->setSampleRate(sample_rate);
  engine_->updateAllModulationSwitches();
  midi_manager_->setSampleRate(sample_rate);
  wake_requested_.store(true, std::memory_order_release);
  publishRealtimeInfoSnapshot();
  if (ipc_server_)
    ipc_server_->updateRegistry();
}

void SynthPlugin::releaseResources() {
}

bool SynthPlugin::loadPatchJson(const json& state) {
  bool ok = SynthBase::loadPatchJson(state);
  wake_requested_.store(true, std::memory_order_release);
  publishRealtimeInfoSnapshot();
  return ok;
}

bool SynthPlugin::setRiffChartJson(const std::string& raw_json, std::string* err) {
  if (raw_json.size() >= nova_riff::kNovaRiffMaxChartBytes) {
    if (err)
      *err = "chart_too_large";
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(riff_chart_mutex_);
    riff_chart_json_ = raw_json;
  }
  has_riff_chart_.store(!raw_json.empty(), std::memory_order_relaxed);
  riff_chart_bytes_.store(static_cast<uint32_t>(raw_json.size()), std::memory_order_relaxed);

#if NOVA_FX_PLUGIN
  std::string sock_path = ipc_server_ ? ipc_server_->socketPath() : "";
  std::string track = getTrackName();
  if (!riff_shm_)
    riff_shm_ = nova_riff::initRiffShm();
  uint64_t seq = nova_riff::publishChart(riff_shm_, raw_json, sock_path, track);
  if (seq == 0) {
    if (err)
      *err = "shm_publish_failed";
    return false;
  }
  riff_chart_seq_.store(seq, std::memory_order_relaxed);
#endif
  return true;
}

std::string SynthPlugin::getRiffChartJson() const {
  std::lock_guard<std::mutex> lock(riff_chart_mutex_);
  return riff_chart_json_;
}

void SynthPlugin::publishRiffMetadata() {
#if NOVA_FX_PLUGIN
  if (!riff_shm_)
    riff_shm_ = nova_riff::initRiffShm();
  std::string sock_path = ipc_server_ ? ipc_server_->socketPath() : "";
  uint64_t seq = nova_riff::updateMetadata(riff_shm_, sock_path, getTrackName());
  if (seq != 0)
    riff_chart_seq_.store(seq, std::memory_order_relaxed);
#endif
}

void SynthPlugin::markHostChartStateDirtyNow() {
  updateHostDisplay();
  if (bypass_parameter_) {
    const float cur = bypass_parameter_->getValue();
    bypass_parameter_->beginChangeGesture();
    bypass_parameter_->setValueNotifyHost(cur);
    bypass_parameter_->endChangeGesture();
  }
}

void SynthPlugin::publishRealtimeInfoSnapshot() noexcept {
  auto readVal = [](const vital::Value* v, float def) noexcept -> float {
    return v ? v->value() : def;
  };

  float m[vital::kNumTotalMacros];
  for (int i = 0; i < vital::kNumTotalMacros; ++i) {
    m[i] = readVal(rt_ptrs_.macros[static_cast<size_t>(i)], 0.0f);
    realtime_info_.macros[static_cast<size_t>(i)].store(m[i], std::memory_order_relaxed);
  }

  double m3 = std::clamp<double>(m[2], 0.0, 1.0);
  double m4 = std::clamp<double>(m[3], 0.0, 1.0);
  double m6 = std::clamp<double>(m[5], 0.0, 1.0);

#if NOVA_FX_PLUGIN
  int attack_ms = (m3 <= 1e-5) ? 1 : static_cast<int>(std::lround(1.0 + std::pow(m3, 2.2) * 1800.0));
  int decay_ms = static_cast<int>(std::lround(35.0 + (m4 * m4) * 3200.0));
#else
  int attack_ms = 1;
  if (m3 > 1e-4 || rt_ptrs_.env_1_attack == nullptr) {
    attack_ms = (m3 <= 1e-5) ? 1 : static_cast<int>(std::lround(1.0 + std::pow(m3, 2.2) * 1800.0));
  }
  else {
    double ea = static_cast<double>(rt_ptrs_.env_1_attack->value());
    double ea2 = ea * ea;
    attack_ms = std::max(1, static_cast<int>(std::lround((ea2 * ea2) * 1000.0)));
  }

  int decay_ms = 35;
  if (m4 > 1e-4 || rt_ptrs_.env_1_decay == nullptr) {
    decay_ms = static_cast<int>(std::lround(35.0 + (m4 * m4) * 3200.0));
  }
  else {
    double ed = static_cast<double>(rt_ptrs_.env_1_decay->value());
    double ed2 = ed * ed;
    decay_ms = std::max(1, static_cast<int>(std::lround((ed2 * ed2) * 1000.0)));
  }
#endif
  int space_ms = (m6 < 0.01) ? 0 : static_cast<int>(std::lround(180.0 + std::pow(m6, 1.6) * 2600.0));

  realtime_info_.attack_ms.store(attack_ms, std::memory_order_relaxed);
  realtime_info_.decay_ms.store(decay_ms, std::memory_order_relaxed);
  realtime_info_.space_ms.store(space_ms, std::memory_order_relaxed);
  realtime_info_.bpm.store(rt_ptrs_.beats_per_minute ? (rt_ptrs_.beats_per_minute->value() * 60.0f) : 120.0f,
                           std::memory_order_relaxed);
  realtime_info_.sample_rate.store(engine_ ? engine_->getSampleRate() : 48000, std::memory_order_relaxed);
  realtime_info_.active_voices.store(engine_ ? engine_->getNumActiveVoices() : 0, std::memory_order_relaxed);
  realtime_info_.detected_mode.store(std::clamp(getDetectedMode(), 0, 3), std::memory_order_relaxed);
  realtime_info_.key_root.store(static_cast<int>(std::lround(readVal(rt_ptrs_.nova_key_root, 0.0f))),
                                std::memory_order_relaxed);
  realtime_info_.key_scale.store(static_cast<int>(std::lround(readVal(rt_ptrs_.nova_key_scale, 0.0f))),
                                 std::memory_order_relaxed);
  realtime_info_.nova_pitch_snap.store(readVal(rt_ptrs_.nova_pitch_snap, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pitch_speed.store(readVal(rt_ptrs_.nova_pitch_speed, 0.5f), std::memory_order_relaxed);
  realtime_info_.nova_pitch_smooth.store(readVal(rt_ptrs_.nova_pitch_smooth, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pitch_humanize.store(readVal(rt_ptrs_.nova_pitch_humanize, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pitch_note_mask.store(static_cast<int>(std::lround(readVal(rt_ptrs_.nova_pitch_note_mask, 0.0f))) & 0x0FFF,
                                            std::memory_order_relaxed);
  realtime_info_.nova_pitch_mix.store(readVal(rt_ptrs_.nova_pitch_mix, 1.0f), std::memory_order_relaxed);
  realtime_info_.nova_formant_shift.store(readVal(rt_ptrs_.nova_formant_shift, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_vocal_double.store(readVal(rt_ptrs_.nova_vocal_double, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_harmony_mix.store(readVal(rt_ptrs_.nova_harmony_mix, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_harmony_mode.store(static_cast<int>(std::lround(readVal(rt_ptrs_.nova_harmony_mode, 0.0f))),
                                         std::memory_order_relaxed);
  const float voc_mix = readVal(rt_ptrs_.nova_vocoder_mix, 0.0f);
  const int voc_mode = std::clamp(static_cast<int>(std::lround(readVal(rt_ptrs_.nova_vocoder_mode, 0.0f))), 0, 3);
  realtime_info_.nova_vocoder_mix.store(voc_mix, std::memory_order_relaxed);
  realtime_info_.nova_vocoder_mode.store(voc_mode, std::memory_order_relaxed);
  realtime_info_.nova_midi_vocal_mix.store(readVal(rt_ptrs_.nova_midi_vocal_mix, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_midi_vocal_formant.store(readVal(rt_ptrs_.nova_midi_vocal_formant, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_neural_timbre_mix.store(readVal(rt_ptrs_.nova_neural_timbre_mix, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_neural_timbre_formant.store(readVal(rt_ptrs_.nova_neural_timbre_formant, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_neural_timbre_preserve.store(readVal(rt_ptrs_.nova_neural_timbre_preserve, 1.0f), std::memory_order_relaxed);
  {
    const uint64_t h_lo = held_notes_lo_.load(std::memory_order_relaxed);
    const uint64_t h_hi = held_notes_hi_.load(std::memory_order_relaxed);
    const uint32_t held_cnt = static_cast<uint32_t>(__builtin_popcountll(h_lo) + __builtin_popcountll(h_hi));
    vital::NovaFxTelemetry& tel = getFxTelemetry();
    tel.vocoder_midi_held.store(held_cnt, std::memory_order_relaxed);
    tel.vocoder_mode.store(static_cast<uint32_t>(voc_mode), std::memory_order_relaxed);
    tel.vocoder_mix.store(voc_mix, std::memory_order_relaxed);
  }
  realtime_info_.nova_sub_mono_hz.store(readVal(rt_ptrs_.nova_sub_mono_hz, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pocket_hpf_hz.store(readVal(rt_ptrs_.nova_pocket_hpf_hz, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pump_depth.store(readVal(rt_ptrs_.nova_pump_depth, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pump_rate.store(readVal(rt_ptrs_.nova_pump_rate, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_pump_shape.store(readVal(rt_ptrs_.nova_pump_shape, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_output_trim_db.store(readVal(rt_ptrs_.nova_output_trim_db, 0.0f), std::memory_order_relaxed);
  realtime_info_.nova_stutter_clean.store(
      static_cast<int>(std::lround(readVal(rt_ptrs_.nova_stutter_clean, 0.0f))), std::memory_order_relaxed);
  realtime_info_.nova_comp_stereo_link.store(
      static_cast<int>(std::lround(readVal(rt_ptrs_.nova_comp_stereo_link, 0.0f))), std::memory_order_relaxed);
  realtime_info_.nova_comp_sc_hpf_hz.store(readVal(rt_ptrs_.nova_comp_sc_hpf_hz, 0.0f), std::memory_order_relaxed);
}

bool SynthPlugin::enqueueIpcMidi(uint8_t type, uint8_t note, uint8_t velocity, uint8_t channel) noexcept {
  uint32_t head = ipc_midi_head_.load(std::memory_order_relaxed);
  uint32_t next = (head + 1u) & static_cast<uint32_t>(kIpcMidiCapacity - 1u);
  if (next == ipc_midi_tail_.load(std::memory_order_acquire))
    return false;
  ipc_midi_ring_[head] = IpcMidiEvent{
    static_cast<uint8_t>(note & 0x7Fu),
    static_cast<uint8_t>(velocity & 0x7Fu),
    static_cast<uint8_t>(std::clamp<int>(channel, 1, 16)),
    type
  };
  ipc_midi_head_.store(next, std::memory_order_release);
  return true;
}

void SynthPlugin::enqueueIpcAllNotesOff(uint8_t channel) noexcept {
  uint32_t head = ipc_midi_head_.load(std::memory_order_relaxed);
  uint32_t next = (head + 1u) & static_cast<uint32_t>(kIpcMidiCapacity - 1u);
  if (next == ipc_midi_tail_.load(std::memory_order_acquire))
    return;
  ipc_midi_ring_[head] = IpcMidiEvent{ 0u, 0u, channel, 2u };
  ipc_midi_head_.store(next, std::memory_order_release);
}

void SynthPlugin::processBlock(AudioSampleBuffer& buffer, MidiBuffer& midi_messages) {
  static constexpr double kSecondsPerMinute = 60.0f;

  if (bypass_parameter_->getValue()) {
    processBlockBypassed(buffer, midi_messages);
    publishRealtimeInfoSnapshot();
    return;
  }

  int total_samples = buffer.getNumSamples();
  double sr = std::max(8000.0, AudioProcessor::getSampleRate());
  double sample_time = 1.0 / sr;

  // CRITICAL JUCE Multi-Bus Isolation: ALWAYS slice per-bus via getBusBuffer(),
  // NEVER read raw buffer.getReadPointer(0) (which leaks Bus 1 Kick if Bus 0 is disabled!).
  AudioSampleBuffer main_in = getBusBuffer(buffer, true, 0);
  AudioSampleBuffer main_out = getBusBuffer(buffer, false, 0);
  int num_in_channels = main_in.getNumChannels();
  int num_channels = main_out.getNumChannels();

  bool sc_kick_bus_enabled = (getBusCount(true) > 1 && getBus(true, 1)->isEnabled());
  bool sc_vox_bus_enabled = (getBusCount(true) > 2 && getBus(true, 2)->isEnabled());
  AudioSampleBuffer sc_kick_buf = sc_kick_bus_enabled ? getBusBuffer(buffer, true, 1) : AudioSampleBuffer();
  AudioSampleBuffer sc_vox_buf = sc_vox_bus_enabled ? getBusBuffer(buffer, true, 2) : AudioSampleBuffer();

  constexpr float kSilenceThreshold = 1.584893e-5f; // -96 dBFS
  constexpr double kIdleQuietSeconds = 0.25;          // 250 ms quiet decay before true idle sleep

  auto scanPeak = [&](const AudioSampleBuffer& buf) -> float {
    float pk = 0.0f;
    int chs = buf.getNumChannels();
    for (int c = 0; c < chs; ++c) {
      const float* rp = buf.getReadPointer(c);
      for (int i = 0; i < total_samples; ++i) {
        float a = std::abs(rp[i]);
        if (a > pk) pk = a;
      }
    }
    return pk;
  };

  AudioPlayHead* play_head = getPlayHead();
  double host_ppq_base = 0.0;
  double host_bps = 2.0;
  bool host_playing = false;
  if (play_head) {
    play_head->getCurrentPosition(position_info_);
    if (position_info_.bpm) {
      engine_->setBpm(position_info_.bpm);
      host_bps = position_info_.bpm / kSecondsPerMinute;
    }

    host_playing = position_info_.isPlaying;
    host_ppq_base = position_info_.ppqPosition;
    if (position_info_.isPlaying) {
      last_seconds_time_ = position_info_.ppqPosition / host_bps;
    }
  }

  // Always propagate transport state BEFORE smart-idle early return, and catch exact
  // Bitwig transport Stop falling edge (playing: true -> false) so all held preview notes,
  // preset audition, slice audition, stutter, and Beat Flip halt immediately!
  const bool host_stopped_edge = (was_host_playing_ && !host_playing);
  was_host_playing_ = host_playing;
  if (play_head)
    engine_->setTransport(host_ppq_base, host_playing);

  if (host_stopped_edge) {
    notifyHostTransportStopped();
    if ((ipc_held_lo_ | ipc_held_hi_) != 0ULL) {
      int off_ch = std::clamp<int>(ipc_held_channel_, 1, 16);
      uint64_t m = ipc_held_lo_;
      while (m) {
        int bit = __builtin_ctzll(m);
        m &= (m - 1ULL);
        midi_messages.addEvent(MidiMessage::noteOff(off_ch, bit), 0);
      }
      m = ipc_held_hi_;
      while (m) {
        int bit = __builtin_ctzll(m);
        m &= (m - 1ULL);
        midi_messages.addEvent(MidiMessage::noteOff(off_ch, 64 + bit), 0);
      }
      ipc_held_lo_ = 0ULL;
      ipc_held_hi_ = 0ULL;
      ipc_watchdog_samples_ = 0;
    }
    midi_messages.addEvent(MidiMessage::controllerEvent(1, 64, 0), 0);
    midi_messages.addEvent(MidiMessage::allNotesOff(1), 0);
    engine_->allNotesOff(0);
    held_notes_lo_.store(0ULL, std::memory_order_relaxed);
    held_notes_hi_.store(0ULL, std::memory_order_relaxed);
    getFxTelemetry().vocoder_midi_held.store(0u, std::memory_order_relaxed);
  }

  // Scan Main Bus 0 incoming audio early so stopped silent idle blocks skip aux/mod/telemetry work.
  float max_abs_in = (num_in_channels > 0 && total_samples > 0) ? scanPeak(main_in) : 0.0f;
  if (max_abs_in > kSilenceThreshold)
    audio_hold_samples_ = static_cast<int>(kIdleQuietSeconds * sr);

#if NOVA_FX_PLUGIN
  if (!was_idle_ || host_playing || host_stopped_edge || max_abs_in > kSilenceThreshold) {
    nova_riff::NovaRiffShm* rshm = riff_shm_;
    if (rshm) {
      const float* dry_ch0 = (num_in_channels > 0 && total_samples > 0) ? main_in.getReadPointer(0) : nullptr;
      uint32_t rflags = nova_riff::kFlagTapActive;
      if (play_head) {
        if (position_info_.isPlaying)
          rflags |= nova_riff::kFlagIsPlaying;
        if (position_info_.isLooping)
          rflags |= nova_riff::kFlagIsLooping;
        if (position_info_.isRecording)
          rflags |= nova_riff::kFlagIsRecording;
      }
      nova_riff::writeTransportAndDiBlock(
          rshm,
          dry_ch0,
          dry_ch0 ? total_samples : 0,
          play_head ? position_info_.ppqPosition : 0.0,
          (play_head && position_info_.bpm > 0.0) ? position_info_.bpm : 120.0,
          play_head ? position_info_.ppqLoopStart : 0.0,
          play_head ? position_info_.ppqLoopEnd : 0.0,
          play_head ? static_cast<int64_t>(position_info_.timeInSamples) : 0,
          rflags,
          static_cast<uint32_t>(std::lround(sr)),
          static_cast<uint32_t>(std::max(0, total_samples)),
          writer_pid_);
    }
  }
#endif

  // Drain lock-free IPC live MIDI chord/note ringbuffer at sample offset 0 (zero locks!)
  {
    uint32_t tail = ipc_midi_tail_.load(std::memory_order_relaxed);
    uint32_t head = ipc_midi_head_.load(std::memory_order_acquire);
    while (tail != head) {
      const IpcMidiEvent ev = ipc_midi_ring_[tail];
      tail = (tail + 1u) & static_cast<uint32_t>(kIpcMidiCapacity - 1u);
      int ch = std::clamp<int>(ev.channel, 1, 16);
      if (ev.type == 1u && ev.velocity > 0u) {
        midi_messages.addEvent(MidiMessage::noteOn(ch, static_cast<int>(ev.note), static_cast<uint8>(ev.velocity)), 0);
        if (ev.note < 64u)
          ipc_held_lo_ |= (1ULL << ev.note);
        else
          ipc_held_hi_ |= (1ULL << (ev.note - 64u));
        ipc_held_channel_ = static_cast<uint8_t>(ch);
        ipc_watchdog_samples_ = static_cast<int>(12.0 * sr);
      }
      else if (ev.type == 0u || (ev.type == 1u && ev.velocity == 0u)) {
        midi_messages.addEvent(MidiMessage::noteOff(ch, static_cast<int>(ev.note)), 0);
        if (ev.note < 64u)
          ipc_held_lo_ &= ~(1ULL << ev.note);
        else
          ipc_held_hi_ &= ~(1ULL << (ev.note - 64u));
        if ((ipc_held_lo_ | ipc_held_hi_) == 0ULL)
          ipc_watchdog_samples_ = 0;
      }
      else if (ev.type == 2u) {
        int off_ch = (ev.channel >= 1u && ev.channel <= 16u) ? static_cast<int>(ev.channel)
                                                             : static_cast<int>(ipc_held_channel_);
        uint64_t m = ipc_held_lo_;
        while (m) {
          int bit = __builtin_ctzll(m);
          m &= (m - 1ULL);
          midi_messages.addEvent(MidiMessage::noteOff(off_ch, bit), 0);
        }
        m = ipc_held_hi_;
        while (m) {
          int bit = __builtin_ctzll(m);
          m &= (m - 1ULL);
          midi_messages.addEvent(MidiMessage::noteOff(off_ch, 64 + bit), 0);
        }
        midi_messages.addEvent(MidiMessage::allNotesOff(off_ch), 0);
        ipc_held_lo_ = 0ULL;
        ipc_held_hi_ = 0ULL;
        ipc_watchdog_samples_ = 0;
        held_notes_lo_.store(0ULL, std::memory_order_relaxed);
        held_notes_hi_.store(0ULL, std::memory_order_relaxed);
      }
    }
    ipc_midi_tail_.store(tail, std::memory_order_release);

    // 12-second stuck-note watchdog for IPC-injected live notes
    if ((ipc_held_lo_ | ipc_held_hi_) != 0ULL) {
      ipc_watchdog_samples_ -= total_samples;
      if (ipc_watchdog_samples_ <= 0) {
        int off_ch = std::clamp<int>(ipc_held_channel_, 1, 16);
        uint64_t m = ipc_held_lo_;
        while (m) {
          int bit = __builtin_ctzll(m);
          m &= (m - 1ULL);
          midi_messages.addEvent(MidiMessage::noteOff(off_ch, bit), 0);
        }
        m = ipc_held_hi_;
        while (m) {
          int bit = __builtin_ctzll(m);
          m &= (m - 1ULL);
          midi_messages.addEvent(MidiMessage::noteOff(off_ch, 64 + bit), 0);
        }
        midi_messages.addEvent(MidiMessage::allNotesOff(off_ch), 0);
        uint64_t cur_lo = held_notes_lo_.load(std::memory_order_relaxed) & ~ipc_held_lo_;
        uint64_t cur_hi = held_notes_hi_.load(std::memory_order_relaxed) & ~ipc_held_hi_;
        held_notes_lo_.store(cur_lo, std::memory_order_relaxed);
        held_notes_hi_.store(cur_hi, std::memory_order_relaxed);
        ipc_held_lo_ = 0ULL;
        ipc_held_hi_ = 0ULL;
        ipc_watchdog_samples_ = 0;
      }
    }
  }

  if (wake_requested_.exchange(false, std::memory_order_acq_rel))
    param_wake_samples_ = static_cast<int>(kIdleQuietSeconds * sr);

  const bool midi_non_empty = !midi_messages.isEmpty();
  bool has_midi_activity = false;
  uint64_t held_lo = held_notes_lo_.load(std::memory_order_relaxed);
  uint64_t held_hi = held_notes_hi_.load(std::memory_order_relaxed);
  if (midi_non_empty) {
    for (const MidiMessageMetadata meta : midi_messages) {
      const MidiMessage& msg = meta.getMessage();
      if (msg.isNoteOn()) {
        int n = msg.getNoteNumber();
        if (n >= 0 && n < 64) held_lo |= (1ULL << n);
        else if (n >= 64 && n < 128) held_hi |= (1ULL << (n - 64));
        has_midi_activity = true;
      }
      else if (msg.isNoteOff()) {
        int n = msg.getNoteNumber();
        if (n >= 0 && n < 64) held_lo &= ~(1ULL << n);
        else if (n >= 64 && n < 128) held_hi &= ~(1ULL << (n - 64));
      }
      else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
        held_lo = 0ULL;
        held_hi = 0ULL;
      }
      else if (msg.isSustainPedalOn()) {
        has_midi_activity = true;
      }
    }
    held_notes_lo_.store(held_lo, std::memory_order_relaxed);
    held_notes_hi_.store(held_hi, std::memory_order_relaxed);
    getFxTelemetry().vocoder_midi_held.store(
        static_cast<uint32_t>(__builtin_popcountll(held_lo) + __builtin_popcountll(held_hi)),
        std::memory_order_relaxed);
  }
#if !NOVA_FX_PLUGIN
  if (has_midi_activity || engine_->getNumPressedNotes() > 0 || engine_->getNumActiveVoices() > 0)
    synth_hold_samples_ = static_cast<int>(kIdleQuietSeconds * sr);
#else
  synth_hold_samples_ = 0;
#endif

  bool audio_active = (audio_hold_samples_ > 0);
  bool synth_active = (synth_hold_samples_ > 0);
  bool param_active = (param_wake_samples_ > 0);
  int mode = (synth_active ? 1 : 0) | (audio_active ? 2 : 0);
  setDetectedMode(mode);

  if (audio_hold_samples_ > 0)
    audio_hold_samples_ = std::max(0, audio_hold_samples_ - total_samples);
  if (synth_hold_samples_ > 0)
    synth_hold_samples_ = std::max(0, synth_hold_samples_ - total_samples);
  if (param_wake_samples_ > 0)
    param_wake_samples_ = std::max(0, param_wake_samples_ - total_samples);

  // True Audio-Thread Idle Sleep: skip modulation, aux scans, DSP, and telemetry snapshots
  // whenever input/output stayed <= -96 dBFS for >250 ms, no active voices, and no wake events.
  if (mode == 0 && !param_active && tail_hold_samples_ <= 0) {
    main_out.clear();
    if (!was_idle_) {
      was_idle_ = true;
      engine_->clearPeakMeter();
      publishRealtimeInfoSnapshot();
    }
    if (midi_non_empty) {
      processModulationChanges();
      if (total_samples)
        processKeyboardEvents(midi_messages, total_samples);
      processMidi(midi_messages, 0, total_samples);
    }
    last_seconds_time_ += total_samples * sample_time;
    return;
  }

  processModulationChanges();
  if (total_samples && (midi_non_empty || !was_idle_))
    processKeyboardEvents(midi_messages, total_samples);

  if (sc_kick_bus_enabled && sc_kick_buf.getNumChannels() > 0 && total_samples > 0) {
    if (scanPeak(sc_kick_buf) > kSilenceThreshold)
      sc_kick_bus_hold_samples_ = static_cast<int>(kIdleQuietSeconds * sr);
  }
  else {
    sc_kick_bus_hold_samples_ = 0;
  }
  if (sc_vox_bus_enabled && sc_vox_buf.getNumChannels() > 0 && total_samples > 0) {
    if (scanPeak(sc_vox_buf) > kSilenceThreshold)
      sc_vox_bus_hold_samples_ = static_cast<int>(kIdleQuietSeconds * sr);
  }
  else {
    sc_vox_bus_hold_samples_ = 0;
  }

  if (was_idle_) {
    was_idle_ = false;
    engine_->notifyWakeFromIdle();
  }
#if NOVA_FX_PLUGIN
  tail_from_audio_ = true;
#else
  if (mode != 0)
    tail_from_audio_ = (mode == 2); // pure audio-in FX mode only; synth (1) & hybrid (3) keep SynthVoiceHandler alive!
#endif
  // Opt 3 — Skip status_outputs updates when plugin editor is closed
  engine_->setStatusUpdatesEnabled(getActiveEditor() != nullptr);

  vital::NovaOutputBus* nova_bus = engine_->getNovaOutputBus();
  vital::NovaSpectralMorphProcessor* nova_morph = engine_->getNovaSpectralMorph();
  if (nova_morph) {
    int desired_lat = nova_morph->getLatencySamples();
    if (desired_lat != last_reported_latency_) {
      last_reported_latency_ = desired_lat;
      setLatencySamples(desired_lat);
    }
  }
  bool use_bus_kick = (sc_kick_bus_hold_samples_ > 0 && sc_kick_buf.getNumChannels() > 0);
  bool use_bus_vox = (sc_vox_bus_hold_samples_ > 0 && sc_vox_buf.getNumChannels() > 0);
  if (nova_bus) {
    if (!use_bus_kick)
      nova_bus->clearDirectKickActive();
    if (!use_bus_vox)
      nova_bus->clearDirectVocalActive();
  }
  if (nova_morph && !use_bus_vox)
    nova_morph->clearSidechainActive();
  if (sc_kick_bus_hold_samples_ > 0)
    sc_kick_bus_hold_samples_ = std::max(0, sc_kick_bus_hold_samples_ - total_samples);
  if (sc_vox_bus_hold_samples_ > 0)
    sc_vox_bus_hold_samples_ = std::max(0, sc_vox_bus_hold_samples_ - total_samples);

  vital::poly_float input_block[vital::kMaxBufferSize];
  float sc_mono_scratch[vital::kMaxBufferSize];
  bool need_audio_in = (mode == 2 || mode == 3) || (mode == 0 && (tail_hold_samples_ > 0 || param_active) && tail_from_audio_);
  for (int sample_offset = 0; sample_offset < total_samples;) {
    int num_samples = std::min<int>(total_samples - sample_offset, vital::kMaxBufferSize);

    // Feed direct VST3 Aux Sidechain Buses 1 & 2 into NovaOutputBus (isolated from Main audio!)
    if (nova_bus && use_bus_kick) {
      const float* kl = sc_kick_buf.getReadPointer(0, sample_offset);
      const float* kr = (sc_kick_buf.getNumChannels() > 1) ? sc_kick_buf.getReadPointer(1, sample_offset) : kl;
      for (int i = 0; i < num_samples; ++i)
        sc_mono_scratch[i] = 0.5f * (kl[i] + kr[i]);
      nova_bus->feedDirectKickBlock(sc_mono_scratch, num_samples, sr);
    }
    if (use_bus_vox) {
      const float* vl = sc_vox_buf.getReadPointer(0, sample_offset);
      const float* vr = (sc_vox_buf.getNumChannels() > 1) ? sc_vox_buf.getReadPointer(1, sample_offset) : vl;
      if (nova_bus) {
        for (int i = 0; i < num_samples; ++i)
          sc_mono_scratch[i] = 0.5f * (vl[i] + vr[i]);
        nova_bus->feedDirectVocalBlock(sc_mono_scratch, num_samples, sr);
      }
      if (nova_morph)
        nova_morph->feedSidechainBlock(vl, vr, num_samples);
    }

    engine_->correctToTime(last_seconds_time_);
    engine_->setTransport(host_ppq_base + (static_cast<double>(sample_offset) / sr) * host_bps, host_playing);
    processMidi(midi_messages, sample_offset, sample_offset + num_samples);

    if (need_audio_in) {
      if (num_in_channels > 0) {
        const float* in_l = main_in.getReadPointer(0, sample_offset);
        const float* in_r = (num_in_channels > 1) ? main_in.getReadPointer(1, sample_offset) : in_l;
        for (int i = 0; i < num_samples; ++i)
          input_block[i] = vital::poly_float(in_l[i], in_r[i], 0.0f, 0.0f);
      }
      else {
        for (int i = 0; i < num_samples; ++i)
          input_block[i] = 0.0f;
      }

      if (mode == 3)
        processAudioHybridWithInput(&main_out, input_block, num_channels, num_samples, sample_offset);
      else
        processAudioWithInput(&main_out, input_block, num_channels, num_samples, sample_offset);
    }
    else {
      processAudio(&main_out, num_channels, num_samples, sample_offset);
    }

    last_seconds_time_ += num_samples * sample_time;
    sample_offset += num_samples;
  }

  // Let real reverb/delay tails decay cleanly down below -96 dBFS, then sleep after >250 ms quiet!
  if (engine_->hasTailEffectsActive()) {
    const int quiet_hold = static_cast<int>(kIdleQuietSeconds * sr);
    float max_abs_out = (num_channels > 0 && total_samples > 0) ? scanPeak(main_out) : 0.0f;
    if (max_abs_out > kSilenceThreshold)
      tail_hold_samples_ = quiet_hold;
    else if (mode != 0)
      tail_hold_samples_ = std::max(tail_hold_samples_, quiet_hold);
    else
      tail_hold_samples_ = std::max(0, tail_hold_samples_ - total_samples);
  }
  else {
    tail_hold_samples_ = 0;
  }

  publishRealtimeInfoSnapshot();
}

bool SynthPlugin::hasEditor() const {
  return true;
}

AudioProcessorEditor* SynthPlugin::createEditor() {
  return new SynthEditor(*this);
}

void SynthPlugin::parameterChanged(std::string name, vital::mono_float value) {
  valueChangedExternal(name, value);
  wake_requested_.store(true, std::memory_order_release);
  publishRealtimeInfoSnapshot();
}

void SynthPlugin::getStateInformation(MemoryBlock& dest_data) {
  json data = LoadSave::stateToJson(this, getCallbackLock());
  data["tuning"] = getTuning()->stateToJson();

  std::string chart_copy = getRiffChartJson();
  if (!chart_copy.empty()) {
    try {
      data["nova_riff_chart"] = json::parse(chart_copy);
    }
    catch (...) {
      data["nova_riff_chart"] = chart_copy;
    }
  }

  String data_string = data.dump();
  MemoryOutputStream stream;
  stream.writeString(data_string);
  dest_data.append(stream.getData(), stream.getDataSize());
}

void SynthPlugin::setStateInformation(const void* data, int size_in_bytes) {
  struct ScopedSetState {
    std::atomic<bool>& flag;
    ScopedSetState(std::atomic<bool>& f) : flag(f) { flag.store(true, std::memory_order_relaxed); }
    ~ScopedSetState() { flag.store(false, std::memory_order_relaxed); }
  } set_state_guard(in_set_state_);

  MemoryInputStream stream(data, size_in_bytes, false);
  String data_string = stream.readEntireStreamAsString();

  std::string restored_chart;
  bool has_restored_chart = false;

  pauseProcessing(true);
  try {
    json json_data = json::parse(data_string.toStdString());
    LoadSave::jsonToState(this, save_info_, json_data);

    if (json_data.count("tuning"))
      getTuning()->jsonToState(json_data["tuning"]);

    if (json_data.count("nova_riff_chart") && !json_data["nova_riff_chart"].is_null()) {
      restored_chart = json_data["nova_riff_chart"].is_string()
                           ? json_data["nova_riff_chart"].get<std::string>()
                           : json_data["nova_riff_chart"].dump();
      has_restored_chart = true;
    }
  }
  catch (const json::exception&) {
    // Never pop a blocking native AlertWindow inside a sandboxed DAW plugin host.
  }
  pauseProcessing(false);

  if (has_restored_chart)
    setRiffChartJson(restored_chart);

  wake_requested_.store(true, std::memory_order_release);
  publishRealtimeInfoSnapshot();

  SynthGuiInterface* editor = getGuiInterface();
  if (editor)
    editor->updateFullGui();

  if (ipc_server_)
    ipc_server_->updateRegistry();
}

void SynthPlugin::updateTrackProperties(const TrackProperties& properties) {
  std::string host_name = properties.name.trim().toStdString();
  std::string host_color;
  if (!properties.colour.isTransparent()) {
    host_color = String::formatted("#%02X%02X%02X",
                                   properties.colour.getRed(),
                                   properties.colour.getGreen(),
                                   properties.colour.getBlue()).toStdString();
  }
  if (host_name.empty() && host_color.empty())
    return;

  std::string prev_name = getTrackName();
  std::string prev_color = getTrackColor();
  std::string prev_source = getTrackSource();
  std::string final_name = host_name.empty() ? prev_name : host_name;
  std::string final_color = host_color.empty() ? prev_color : host_color;
  std::string final_source = host_name.empty() ? prev_source : "host";

  if (final_name == prev_name && final_color == prev_color && final_source == prev_source)
    return;

  setTrackMeta(final_name, final_color, final_source);

  if (ipc_server_)
    ipc_server_->updateRegistry();

  auto updateUi = [final_name](SynthPlugin* p) {
#if !HEADLESS
#if NOVA_FX_PLUGIN
    String base_title = "NOVA Synth FX";
#else
    String base_title = "NOVA Synth";
#endif
    String win_title = final_name.empty()
                           ? base_title
                           : (base_title + " - " + String::fromUTF8(final_name.c_str()));
    if (AudioProcessorEditor* ed = p->getActiveEditor()) {
      ed->setName(win_title);
      nova_x11::setWindowTitle(ed, win_title);
    }
#endif
    if (SynthGuiInterface* gui = p->getGuiInterface())
      gui->updateFullGui();
  };

  MessageManager* mm = MessageManager::getInstanceWithoutCreating();
  if (mm != nullptr && !mm->isThisTheMessageThread()) {
    auto alive = alive_flag_;
    SynthPlugin* p = this;
    MessageManager::callAsync([p, alive, updateUi]() {
      if (!alive || !alive->load(std::memory_order_acquire) || p == nullptr)
        return;
      updateUi(p);
    });
  }
  else {
    updateUi(this);
  }
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
  return new SynthPlugin();
}
