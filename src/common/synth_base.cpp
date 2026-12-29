/* Copyright 2013-2019 Matt Tytel
 *
 * vital is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * vital is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with vital.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "synth_base.h"

#include "sample_source.h"
#include "sound_engine.h"
#include "load_save.h"
#include "memory.h"
#include "modulation_connection_processor.h"
#include "nova_bwpreset_sync.h"
#include "nova_session_key.h"
#include "startup.h"
#include "synth_gui_interface.h"
#include "synth_parameters.h"
#include "utils.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <thread>

SynthBase::SynthBase() : expired_(false) {
  expired_ = LoadSave::isExpired();
  self_reference_ = std::make_shared<SynthBase*>();
  *self_reference_ = this;

  engine_ = std::make_unique<vital::SoundEngine>();
  engine_->setTuning(&tuning_);
  engine_->setFxTelemetry(&fx_telemetry_);
  for (auto& ts : macro_hw_touch_ms_)
    ts.store(0, std::memory_order_relaxed);
  ui_view_ = LoadSave::loadUiView();

  mod_connections_.reserve(vital::kMaxModulationConnections);

  for (int i = 0; i < vital::kNumOscillators; ++i) {
    vital::Wavetable* wavetable = engine_->getWavetable(i);
    if (wavetable) {
      wavetable_creators_[i] = std::make_unique<WavetableCreator>(wavetable);
      wavetable_creators_[i]->init();
    }
  }

  keyboard_state_ = std::make_unique<MidiKeyboardState>();
  midi_manager_ = std::make_unique<MidiManager>(this, keyboard_state_.get(), &save_info_, this);

  last_played_note_ = 0.0f;
  last_num_pressed_ = 0;
  audio_memory_ = std::make_unique<vital::StereoMemory>(vital::kAudioMemorySamples);
  memset(oscilloscope_memory_, 0, 2 * vital::kOscilloscopeMemoryResolution * sizeof(vital::poly_float));
  memset(oscilloscope_memory_write_, 0, 2 * vital::kOscilloscopeMemoryResolution * sizeof(vital::poly_float));
  memory_reset_period_ = vital::kOscilloscopeMemoryResolution;
  memory_input_offset_ = 0;
  memory_index_ = 0;

  controls_ = engine_->getControls();

  Startup::doStartupChecks(midi_manager_.get());
}

SynthBase::~SynthBase() { }

void SynthBase::valueChanged(const std::string& name, vital::mono_float value) {
  controls_[name]->set(value);
}

void SynthBase::valueChangedInternal(const std::string& name, vital::mono_float value) {
  valueChanged(name, value);
  setValueNotifyHost(name, value);
}

void SynthBase::valueChangedThroughMidi(const std::string& name, vital::mono_float value) {
  controls_[name]->set(value);
  if (!recalling_snapshot_ && name.size() == 15 && name.compare(0, 14, "macro_control_") == 0) {
    int idx = static_cast<int>(name[14] - '1');
    if (idx >= 0 && idx < vital::kNumTotalMacros)
      notifyHardwareMacroTouch(idx);
  }
  ValueChangedCallback* callback = new ValueChangedCallback(self_reference_, name, value);
  setValueNotifyHost(name, value);
  callback->post();
}

void SynthBase::pitchWheelMidiChanged(vital::mono_float value) {
  ValueChangedCallback* callback = new ValueChangedCallback(self_reference_, "pitch_wheel", value);
  callback->post();
}

void SynthBase::modWheelMidiChanged(vital::mono_float value) {
  ValueChangedCallback* callback = new ValueChangedCallback(self_reference_, "mod_wheel", value);
  callback->post();
}

void SynthBase::pitchWheelGuiChanged(vital::mono_float value) {
  engine_->setZonedPitchWheel(value, 0, vital::kNumMidiChannels - 1);
}

void SynthBase::modWheelGuiChanged(vital::mono_float value) {
  engine_->setModWheelAllChannels(value);
}

void SynthBase::presetChangedThroughMidi(File preset) {
  SynthGuiInterface* gui_interface = getGuiInterface();
  if (gui_interface) {
    gui_interface->updateFullGui();
    gui_interface->notifyFresh();
  }
}

void SynthBase::valueChangedExternal(const std::string& name, vital::mono_float value) {
  valueChanged(name, value);
  if (name == "mod_wheel")
    engine_->setModWheelAllChannels(value);
  else if (name == "pitch_wheel")
    engine_->setZonedPitchWheel(value, 0, vital::kNumMidiChannels - 1);
  else if (!recalling_snapshot_ && name.size() == 15 && name.compare(0, 14, "macro_control_") == 0) {
    int idx = static_cast<int>(name[14] - '1');
    if (idx >= 0 && idx < vital::kNumTotalMacros)
      notifyHardwareMacroTouch(idx);
  }

  ValueChangedCallback* callback = new ValueChangedCallback(self_reference_, name, value);
  callback->post();
}

vital::ModulationConnection* SynthBase::getConnection(const std::string& source, const std::string& destination) {
  for (vital::ModulationConnection* connection : mod_connections_) {
    if (connection->source_name == source && connection->destination_name == destination)
      return connection;
  }
  return nullptr;
}

int SynthBase::getConnectionIndex(const std::string& source, const std::string& destination) {
  vital::ModulationConnectionBank& modulation_bank = getModulationBank();
  for (int i = 0; i < vital::kMaxModulationConnections; ++i) {
    vital::ModulationConnection* connection = modulation_bank.atIndex(i);
    if (connection->source_name == source && connection->destination_name == destination)
      return i;
  }
  return -1;
}

vital::modulation_change SynthBase::createModulationChange(vital::ModulationConnection* connection) {
  vital::modulation_change change;
  change.source = engine_->getModulationSource(connection->source_name);
  change.mono_destination = engine_->getMonoModulationDestination(connection->destination_name);
  change.mono_modulation_switch = engine_->getMonoModulationSwitch(connection->destination_name);
  VITAL_ASSERT(change.source != nullptr);
  VITAL_ASSERT(change.mono_destination != nullptr);
  VITAL_ASSERT(change.mono_modulation_switch != nullptr);

  change.destination_scale = vital::Parameters::getParameterRange(connection->destination_name);
  change.poly_modulation_switch = engine_->getPolyModulationSwitch(connection->destination_name);
  change.poly_destination = engine_->getPolyModulationDestination(connection->destination_name);
  change.modulation_processor = connection->modulation_processor.get();

  int num_audio_rate = 0;
  vital::ModulationConnectionBank& modulation_bank = getModulationBank();
  for (int i = 0; i < vital::kMaxModulationConnections; ++i) {
    if (modulation_bank.atIndex(i)->source_name == connection->source_name &&
        modulation_bank.atIndex(i)->destination_name != connection->destination_name &&
        !modulation_bank.atIndex(i)->modulation_processor->isControlRate()) {
      num_audio_rate++;
    }
  }
  change.num_audio_rate = num_audio_rate;
  return change;
}

bool SynthBase::isInvalidConnection(const vital::modulation_change& change) {
  return change.poly_destination && change.poly_destination->router() == change.modulation_processor;
}

void SynthBase::connectModulation(vital::ModulationConnection* connection) {
  vital::modulation_change change = createModulationChange(connection);
  if (isInvalidConnection(change)) {
    connection->destination_name = "";
    connection->source_name = "";
  }
  else if (mod_connections_.count(connection) == 0) {
    change.disconnecting = false;
    mod_connections_.push_back(connection);
    modulation_change_queue_.enqueue(change);
    mod_state_version_.fetch_add(1, std::memory_order_relaxed);
  }
}

bool SynthBase::connectModulation(const std::string& source, const std::string& destination) {
  vital::ModulationConnection* connection = getConnection(source, destination);
  bool create = connection == nullptr;
  if (create)
    connection = getModulationBank().createConnection(source, destination);

  if (connection)
    connectModulation(connection);

  return create;
}

void SynthBase::disconnectModulation(vital::ModulationConnection* connection) {
  if (mod_connections_.count(connection) == 0)
    return;

  vital::modulation_change change = createModulationChange(connection);
  connection->source_name = "";
  connection->destination_name = "";

  mod_connections_.remove(connection);
  change.disconnecting = true;
  modulation_change_queue_.enqueue(change);
  mod_state_version_.fetch_add(1, std::memory_order_relaxed);
}

void SynthBase::disconnectModulation(const std::string& source, const std::string& destination) {
  vital::ModulationConnection* connection = getConnection(source, destination);
  if (connection)
    disconnectModulation(connection);
}

void SynthBase::clearModulations() {
  clearModulationQueue();
  
  while (mod_connections_.size()) {
    vital::ModulationConnection* connection = *mod_connections_.begin();
    mod_connections_.remove(connection);
    vital::modulation_change change = createModulationChange(connection);
    change.disconnecting = true;
    engine_->disconnectModulation(change);
    connection->source_name = "";
    connection->destination_name = "";
  }

  int num_connections = static_cast<int>(getModulationBank().numConnections());
  for (int i = 0; i < num_connections; ++i)
    getModulationBank().atIndex(i)->modulation_processor->lineMapGenerator()->initLinear();
  mod_state_version_.fetch_add(1, std::memory_order_relaxed);

  engine_->disableUnnecessaryModSources();
}

void SynthBase::forceShowModulation(const std::string& source, bool force) {
  if (force)
    engine_->enableModSource(source);
  else if (!isSourceConnected(source))
    engine_->disableModSource(source);
}

bool SynthBase::isModSourceEnabled(const std::string& source) {
  return engine_->isModSourceEnabled(source);
}

int SynthBase::getNumModulations(const std::string& destination) {
  int connections = 0;
  for (vital::ModulationConnection* connection : mod_connections_) {
    if (connection->destination_name == destination)
      connections++;
  }
  return connections;
}

std::vector<vital::ModulationConnection*> SynthBase::getSourceConnections(const std::string& source) {
  std::vector<vital::ModulationConnection*> connections;
  for (vital::ModulationConnection* connection : mod_connections_) {
    if (connection->source_name == source)
      connections.push_back(connection);
  }
  return connections;
}

bool SynthBase::isSourceConnected(const std::string& source) {
  for (vital::ModulationConnection* connection : mod_connections_) {
    if (connection->source_name == source)
      return true;
  }
  return false;
}

std::vector<vital::ModulationConnection*> SynthBase::getDestinationConnections(const std::string& destination) {
  std::vector<vital::ModulationConnection*> connections;
  for (vital::ModulationConnection* connection : mod_connections_) {
    if (connection->destination_name == destination)
      connections.push_back(connection);
  }
  return connections;
}

const vital::StatusOutput* SynthBase::getStatusOutput(const std::string& name) {
  return engine_->getStatusOutput(name);
}

vital::Wavetable* SynthBase::getWavetable(int index) {
  return engine_->getWavetable(index);
}

WavetableCreator* SynthBase::getWavetableCreator(int index) {
  return wavetable_creators_[index].get();
}

vital::Sample* SynthBase::getSample() {
  return engine_->getSample();
}

LineGenerator* SynthBase::getLfoSource(int index) {
  return engine_->getLfoSource(index);
}

void SynthBase::invalidateStateCaches() {
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  wt_cache_valid_ = false;
  sample_cache_valid_ = false;
  cached_wavetables_json_ = json();
  cached_sample_json_ = json();
  loaded_wt_valid_ = false;
  loaded_sample_valid_ = false;
  loaded_lfos_valid_ = false;
  loaded_mods_valid_ = false;
}

bool SynthBase::matchesLoadedWavetables(uint64_t hash) const {
  std::array<uint64_t, vital::kNumOscillators> cur{};
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    WavetableCreator* wc = wavetable_creators_[i].get();
    cur[static_cast<size_t>(i)] = wc ? wc->getStateVersion() : 0;
  }
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  return loaded_wt_valid_ && loaded_wt_hash_ == hash && loaded_wt_versions_ == cur;
}

void SynthBase::recordLoadedWavetablesHash(uint64_t hash) {
  std::array<uint64_t, vital::kNumOscillators> cur{};
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    WavetableCreator* wc = wavetable_creators_[i].get();
    cur[static_cast<size_t>(i)] = wc ? wc->getStateVersion() : 0;
  }
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  loaded_wt_hash_ = hash;
  loaded_wt_versions_ = cur;
  loaded_wt_valid_ = true;
}

bool SynthBase::matchesLoadedSample(uint64_t hash) const {
  vital::Sample* sample = engine_ ? engine_->getSample() : nullptr;
  uint64_t cur = sample ? sample->getStateVersion() : 0;
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  return loaded_sample_valid_ && loaded_sample_hash_ == hash && loaded_sample_version_ == cur;
}

void SynthBase::recordLoadedSampleHash(uint64_t hash) {
  vital::Sample* sample = engine_ ? engine_->getSample() : nullptr;
  uint64_t cur = sample ? sample->getStateVersion() : 0;
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  loaded_sample_hash_ = hash;
  loaded_sample_version_ = cur;
  loaded_sample_valid_ = true;
}

bool SynthBase::matchesLoadedLfos(uint64_t hash) const {
  std::array<int, vital::kNumLfos> cur{};
  for (int i = 0; i < vital::kNumLfos; ++i) {
    LineGenerator* lfo = engine_ ? engine_->getLfoSource(i) : nullptr;
    cur[static_cast<size_t>(i)] = lfo ? lfo->getRenderCount() : 0;
  }
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  return loaded_lfos_valid_ && loaded_lfos_hash_ == hash && loaded_lfo_counts_ == cur;
}

void SynthBase::recordLoadedLfosHash(uint64_t hash) {
  std::array<int, vital::kNumLfos> cur{};
  for (int i = 0; i < vital::kNumLfos; ++i) {
    LineGenerator* lfo = engine_ ? engine_->getLfoSource(i) : nullptr;
    cur[static_cast<size_t>(i)] = lfo ? lfo->getRenderCount() : 0;
  }
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  loaded_lfos_hash_ = hash;
  loaded_lfo_counts_ = cur;
  loaded_lfos_valid_ = true;
}

bool SynthBase::matchesLoadedModulations(uint64_t hash) const {
  uint64_t cur = mod_state_version_.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  return loaded_mods_valid_ && loaded_mods_hash_ == hash && loaded_mod_version_ == cur;
}

void SynthBase::recordLoadedModulationsHash(uint64_t hash) {
  uint64_t cur = mod_state_version_.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  loaded_mods_hash_ = hash;
  loaded_mod_version_ = cur;
  loaded_mods_valid_ = true;
}

void SynthBase::recordLoadedStructuralHashesFromSettings(const json& settings) {
  if (!settings.is_object())
    return;
  if (settings.count("wavetables") && settings["wavetables"].is_array()) {
    uint64_t wh = LoadSave::hashJsonSubtree(settings["wavetables"]);
#if HEADLESS
    uint64_t on_mask = 0;
    for (int i = 0; i < vital::kNumOscillators; ++i) {
      std::string on_key = "osc_" + std::to_string(i + 1) + "_on";
      auto it = controls_.find(on_key);
      if (it == controls_.end() || it->second->value() > 0.5f)
        on_mask |= (1ULL << i);
    }
    wh ^= (on_mask * 1099511628211ULL);
#endif
    recordLoadedWavetablesHash(wh);
  }
  if (settings.count("sample") && settings["sample"].is_object())
    recordLoadedSampleHash(LoadSave::hashJsonSubtree(settings["sample"]));
  if (settings.count("lfos") && settings["lfos"].is_array())
    recordLoadedLfosHash(LoadSave::hashJsonSubtree(settings["lfos"]));
  if (settings.count("modulations") && settings["modulations"].is_array())
    recordLoadedModulationsHash(LoadSave::hashJsonSubtree(settings["modulations"]));
  else
    recordLoadedModulationsHash(0);
}

SynthBase::SnapshotFastCache SynthBase::buildSnapshotFastCache(const json& state) const {
  SnapshotFastCache cache;
  if (!state.is_object())
    return cache;

  cache.lock_preset_key = state.value("lock_preset_key", false);
  for (int i = 0; i < vital::kNumTotalMacros; ++i) {
    std::string mkey = "macro" + std::to_string(i + 1);
    if (state.count(mkey) && state[mkey].is_string()) {
      cache.macro_names[static_cast<size_t>(i)] = state[mkey].get<std::string>();
      cache.has_macro_name[static_cast<size_t>(i)] = true;
    }
  }

  if (state.count("synth_version") && state["synth_version"].is_string() &&
      state.count("settings") && state["settings"].is_object()) {
    cache.is_full_patch = true;
    const std::string& ver = state["synth_version"].get_ref<const std::string&>();
    const json& settings = state["settings"];
    if (LoadSave::compareFeatureVersionStrings(ver, ProjectInfo::versionString) > 0 ||
        LoadSave::compareVersionStrings(ver, ProjectInfo::versionString) < 0 ||
        settings.count("sub_octave")) {
      cache.ready = false;
      return cache;
    }
    if (settings.count("wavetables") && settings["wavetables"].is_array()) {
      cache.has_wt = true;
      uint64_t wh = LoadSave::hashJsonSubtree(settings["wavetables"]);
#if HEADLESS
      uint64_t on_mask = 0;
      for (int i = 0; i < vital::kNumOscillators; ++i) {
        std::string on_key = "osc_" + std::to_string(i + 1) + "_on";
        float v = (settings.count(on_key) && settings[on_key].is_number())
            ? settings[on_key].get<float>()
            : vital::Parameters::getDetails(on_key).default_value;
        if (v > 0.5f)
          on_mask |= (1ULL << i);
      }
      wh ^= (on_mask * 1099511628211ULL);
#endif
      cache.wt_hash = wh;
    }
    if (settings.count("sample") && settings["sample"].is_object()) {
      cache.has_sample = true;
      cache.sample_hash = LoadSave::hashJsonSubtree(settings["sample"]);
    }
    if (settings.count("lfos") && settings["lfos"].is_array()) {
      cache.has_lfos = true;
      cache.lfos_hash = LoadSave::hashJsonSubtree(settings["lfos"]);
    }
    if (settings.count("modulations") && settings["modulations"].is_array()) {
      cache.has_mods = true;
      cache.mods_hash = LoadSave::hashJsonSubtree(settings["modulations"]);
    }
    cache.controls.reserve(controls_.size());
    for (const auto& kv : controls_) {
      const std::string& name = kv.first;
      vital::mono_float next;
      auto sit = settings.find(name);
      if (sit != settings.end() && sit.value().is_number())
        next = sit.value().get<float>();
      else
        next = vital::Parameters::getDetails(name).default_value;
      cache.controls.emplace_back(name, next);
    }
    cache.ready = true;
    return cache;
  }

  // Partial parameter-delta snapshot
  cache.is_full_patch = false;
  const json& params_obj = (state.count("settings") && state["settings"].is_object()) ? state["settings"] : state;
  cache.controls.reserve(params_obj.size());
  for (auto it = params_obj.begin(); it != params_obj.end(); ++it) {
    if (!it.value().is_number())
      continue;
    const std::string& name = it.key();
    if (controls_.count(name) == 0)
      continue;
    vital::mono_float val = it.value().get<float>();
    if (vital::Parameters::isParameter(name)) {
      const vital::ValueDetails& details = vital::Parameters::getDetails(name);
      val = std::clamp(val, details.min, details.max);
    }
    cache.controls.emplace_back(name, val);
  }
  cache.ready = true;
  return cache;
}

json SynthBase::getCachedWavetablesJson() {
  if (getWavetableCreator(0) == nullptr)
    return json();

  std::array<uint64_t, vital::kNumOscillators> cur_versions{};
  for (int i = 0; i < vital::kNumOscillators; ++i) {
    WavetableCreator* wc = getWavetableCreator(i);
    cur_versions[static_cast<size_t>(i)] = wc ? wc->getStateVersion() : 0;
  }

  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  if (wt_cache_valid_ && cached_wt_versions_ == cur_versions)
    return cached_wavetables_json_;

  json wavetables = json::array();
  for (int i = 0; i < vital::kNumOscillators; ++i)
    wavetables.push_back(getWavetableCreator(i)->stateToJson());
  cached_wavetables_json_ = std::move(wavetables);
  cached_wt_versions_ = cur_versions;
  wt_cache_valid_ = true;
  return cached_wavetables_json_;
}

json SynthBase::getCachedSampleJson() {
  vital::Sample* sample = getSample();
  if (!sample)
    return json();

  uint64_t cur_ver = sample->getStateVersion();
  std::lock_guard<std::mutex> lock(state_cache_mutex_);
  if (sample_cache_valid_ && cached_sample_version_ == cur_ver)
    return cached_sample_json_;

  cached_sample_json_ = sample->stateToJson();
  cached_sample_version_ = cur_ver;
  sample_cache_valid_ = true;
  return cached_sample_json_;
}

json SynthBase::saveToJson() {
  return LoadSave::stateToJson(this, getCriticalSection());
}

int SynthBase::getSampleRate() {
  return engine_->getSampleRate();
}

void SynthBase::initEngine() {
  clearModulations();
  if (getWavetableCreator(0)) {
    for (int i = 0; i < vital::kNumOscillators; ++i) {
      if (WavetableCreator* wc = getWavetableCreator(i))
        wc->init();
    }

    if (vital::Sample* sample = engine_->getSample())
      sample->init();
  }

  for (int i = 0; i < vital::kNumLfos; ++i) {
    if (LineGenerator* lfo = getLfoSource(i))
      lfo->initTriangle();
  }
  invalidateStateCaches();

  vital::control_map controls = engine_->getControls();
  for (auto& control : controls) {
    vital::ValueDetails details = vital::Parameters::getDetails(control.first);
    control.second->set(details.default_value);
  }
  checkOversampling();
  invalidateStateCaches();

  clearActiveFile();
}

void SynthBase::loadTuningFile(const File& file) {
  tuning_.loadFile(file);
}

void SynthBase::loadInitPreset() {
  std::map<std::string, vital::mono_float> before;
  for (const auto& kv : controls_)
    before[kv.first] = kv.second->value();

  pauseProcessing(true);
  engine_->allSoundsOff();
  initEngine();
  LoadSave::initSaveInfo(save_info_);
  pauseProcessing(false);

  std::vector<std::string> changed;
  changed.reserve(64);
  for (const auto& kv : controls_) {
    const std::string& name = kv.first;
    bool is_macro = (name.size() == 15 && name.compare(0, 14, "macro_control_") == 0);
    auto it = before.find(name);
    if (is_macro || it == before.end() || std::abs(kv.second->value() - it->second) > 1e-6f)
      changed.push_back(name);
  }
  if (!changed.empty())
    notifyHostParametersChanged(changed);
}

bool SynthBase::saveSnapshot(const std::string& slot) {
  if (slot != "A" && slot != "B" && slot != "C")
    return false;
  json state = saveToJson();
  state.erase("snapshots");
  state.erase("active_snapshot");
  if (state.count("settings") && state["settings"].is_object())
    recordLoadedStructuralHashesFromSettings(state["settings"]);
  SnapshotFastCache cache = buildSnapshotFastCache(state);
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  snapshots_[slot] = std::move(state);
  snapshot_caches_[slot] = std::move(cache);
  active_snapshot_ = slot;
  return true;
}

bool SynthBase::recallSnapshot(const std::string& slot) {
  SnapshotFastCache fast_cache;
  bool use_fast_path = false;
  json full_state_fallback;
  {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    auto it = snapshots_.find(slot);
    if (it == snapshots_.end() || !it->second.is_object())
      return false;
    active_snapshot_ = slot;

    auto cit = snapshot_caches_.find(slot);
    if (cit != snapshot_caches_.end() && cit->second.ready) {
      const SnapshotFastCache& c = cit->second;
      bool struct_match = !c.is_full_patch ||
          ((!c.has_wt || matchesLoadedWavetables(c.wt_hash)) &&
           (!c.has_sample || matchesLoadedSample(c.sample_hash)) &&
           (!c.has_lfos || matchesLoadedLfos(c.lfos_hash)) &&
           (!c.has_mods || matchesLoadedModulations(c.mods_hash)));
      if (struct_match) {
        fast_cache = c;
        use_fast_path = true;
      }
    }
    if (!use_fast_path)
      full_state_fallback = it->second;
  }

  if (!use_fast_path) {
    // Structural change (different wavetable/sample/LFO/modulation or legacy version): full load
    struct RecallGuard {
      bool& flag;
      explicit RecallGuard(bool& f) : flag(f) { flag = true; }
      ~RecallGuard() { flag = false; }
    } guard(recalling_snapshot_);
    return loadFromJson(full_state_fallback);
  }

  // Zero-stall <0.2ms fast path: update only changed numeric controls + macro names!
  std::vector<std::string> changed_names;
  changed_names.reserve(64);
  bool oversampling_changed = false;
  bool key_changed = false;
  bool mod_wheel_changed = false;
  vital::mono_float mod_wheel_val = 0.0f;
  {
    const ScopedLock lock(getCriticalSection());
    for (const auto& kv : fast_cache.controls) {
      auto cit = controls_.find(kv.first);
      if (cit == controls_.end() || cit->second == nullptr)
        continue;
      vital::mono_float prev = cit->second->value();
      vital::mono_float next = kv.second;
      if (std::abs(next - prev) > 1e-6f) {
        cit->second->set(next);
        changed_names.push_back(kv.first);
        if (kv.first == "oversampling")
          oversampling_changed = true;
        else if (kv.first == "nova_key_root" || kv.first == "nova_key_scale" ||
                 kv.first == "sample_transpose_quantize")
          key_changed = true;
        else if (kv.first == "mod_wheel") {
          mod_wheel_changed = true;
          mod_wheel_val = next;
        }
      }
    }
    for (int i = 0; i < vital::kNumTotalMacros; ++i) {
      if (fast_cache.has_macro_name[static_cast<size_t>(i)])
        setMacroName(i, String(fast_cache.macro_names[static_cast<size_t>(i)]));
    }
  }
  if (mod_wheel_changed)
    modWheelGuiChanged(mod_wheel_val);

  // Always ensure host sees all 8 macro values + recalled parameter deltas outside callback lock.
  for (int m = 1; m <= vital::kNumTotalMacros; ++m) {
    std::string mname = "macro_control_" + std::to_string(m);
    if (controls_.count(mname) &&
        std::find(changed_names.begin(), changed_names.end(), mname) == changed_names.end())
      changed_names.push_back(mname);
  }
  if (!changed_names.empty())
    notifyHostParametersChanged(changed_names);
#if !HEADLESS
  if (!fast_cache.lock_preset_key && (key_changed || !fast_cache.is_full_patch))
    syncToActiveSessionKey(true);
#endif
  if (oversampling_changed)
    checkOversampling();
  return true;
}

bool SynthBase::hasSnapshot(const std::string& slot) const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return snapshots_.count(slot) > 0;
}

std::string SynthBase::getActiveSnapshot() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return active_snapshot_;
}

std::vector<std::string> SynthBase::getSnapshotSlots() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  std::vector<std::string> slots;
  for (const auto& kv : snapshots_)
    slots.push_back(kv.first);
  return slots;
}

json SynthBase::exportSnapshotsJson() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  json out = json::object();
  static const char* kSlots[3] = { "A", "B", "C" };
  for (const char* slot : kSlots) {
    auto it = snapshots_.find(slot);
    if (it != snapshots_.end() && it->second.is_object()) {
      json clean = it->second;
      clean.erase("snapshots");
      clean.erase("active_snapshot");
      out[slot] = std::move(clean);
    }
  }
  return out;
}

void SynthBase::importSnapshotsJson(const json& data, bool clear_if_absent) {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  if (data.count("snapshots") && data["snapshots"].is_object()) {
    snapshots_.clear();
    snapshot_caches_.clear();
    const json& src = data["snapshots"];
    static const char* kSlots[3] = { "A", "B", "C" };
    for (const char* slot : kSlots) {
      if (src.count(slot) && src[slot].is_object()) {
        json clean = src[slot];
        clean.erase("snapshots");
        clean.erase("active_snapshot");
        snapshot_caches_[slot] = buildSnapshotFastCache(clean);
        snapshots_[slot] = std::move(clean);
      }
    }
    if (data.count("active_snapshot") && data["active_snapshot"].is_string()) {
      std::string as = data["active_snapshot"].get<std::string>();
      if ((as == "A" || as == "B" || as == "C") && snapshots_.count(as))
        active_snapshot_ = as;
      else
        active_snapshot_.clear();
    }
    else {
      active_snapshot_.clear();
    }
  }
  else if (clear_if_absent) {
    snapshots_.clear();
    snapshot_caches_.clear();
    active_snapshot_.clear();
  }
}

void SynthBase::clearSnapshots() {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  snapshots_.clear();
  snapshot_caches_.clear();
  active_snapshot_.clear();
}

void SynthBase::setRole(const std::string& role) {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  std::string cleaned;
  for (char c : role) {
    if (c >= 'A' && c <= 'Z')
      cleaned.push_back(static_cast<char>(c - 'A' + 'a'));
    else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
      cleaned.push_back(c);
    else if (c == ' ' || c == '/')
      cleaned.push_back('_');
  }
  role_ = cleaned;
}

std::string SynthBase::getRole() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return role_;
}

void SynthBase::setTrackMeta(const std::string& track_name, const std::string& track_color,
                             const std::string& source) {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  track_name_ = track_name;
  track_color_ = track_color;
  if (!track_name.empty())
    track_source_ = source.empty() ? "ipc" : source;
  else if (source == "host" || track_source_ != "host")
    track_source_.clear();
}

std::string SynthBase::getTrackName() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return track_name_;
}

std::string SynthBase::getTrackColor() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return track_color_;
}

std::string SynthBase::getTrackSource() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return track_source_;
}

bool SynthBase::hasHostTrackMeta() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return track_source_ == "host" && !track_name_.empty();
}

void SynthBase::notifyHardwareMacroTouch(int macro_index) noexcept {
  if (macro_index < 0 || macro_index >= vital::kNumTotalMacros)
    return;
  int64_t now_ms = static_cast<int64_t>(Time::getMillisecondCounterHiRes());
  macro_hw_touch_ms_[static_cast<size_t>(macro_index)].store(now_ms, std::memory_order_relaxed);
}

double SynthBase::getHardwareMacroTouchAgeSec(int macro_index) const noexcept {
  if (macro_index < 0 || macro_index >= vital::kNumTotalMacros)
    return 1e9;
  int64_t touched_ms = macro_hw_touch_ms_[static_cast<size_t>(macro_index)].load(std::memory_order_relaxed);
  if (touched_ms <= 0)
    return 1e9;
  double now_ms = Time::getMillisecondCounterHiRes();
  return std::max(0.0, (now_ms - static_cast<double>(touched_ms)) * 0.001);
}

float SynthBase::getHardwareMacroTouchAlpha(int macro_index) const noexcept {
  double age = getHardwareMacroTouchAgeSec(macro_index);
  if (age >= kHardwareTouchHaloSec)
    return 0.0f;
  double t = std::clamp(1.0 - (age / kHardwareTouchHaloSec), 0.0, 1.0);
  return static_cast<float>(t * t * (3.0 - 2.0 * t));
}

void SynthBase::triggerSaveToast(const std::string& label) {
  {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    last_save_toast_label_ = label.empty() ? "SAVED + BITWIG SYNCED" : label;
  }
  int64_t now_ms = static_cast<int64_t>(Time::getMillisecondCounterHiRes());
  last_save_toast_ms_.store(now_ms, std::memory_order_relaxed);
}

double SynthBase::getSaveToastAgeSec() const noexcept {
  int64_t ts = last_save_toast_ms_.load(std::memory_order_relaxed);
  if (ts <= 0)
    return 1e9;
  double now_ms = Time::getMillisecondCounterHiRes();
  return std::max(0.0, (now_ms - static_cast<double>(ts)) * 0.001);
}

float SynthBase::getSaveToastAlpha(double hold_sec, double fade_sec) const noexcept {
  double age = getSaveToastAgeSec();
  if (age < 0.0 || age >= hold_sec + std::max(0.05, fade_sec))
    return 0.0f;
  if (age <= hold_sec)
    return 1.0f;
  double u = 1.0 - ((age - hold_sec) / std::max(0.05, fade_sec));
  return static_cast<float>(std::clamp(u, 0.0, 1.0));
}

std::string SynthBase::getSaveToastLabel() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return last_save_toast_label_;
}

bool SynthBase::syncToActiveSessionKey(bool notify_host) {
  nova_key::SessionContext ctx;
  if (!nova_key::readSessionContext(ctx) || !ctx.valid)
    return false;

  std::vector<std::string> changed;
  if (controls_.count("nova_key_root")) {
    vital::mono_float kr = static_cast<vital::mono_float>(ctx.key_root);
    if (std::abs(controls_["nova_key_root"]->value() - kr) > 1e-6f)
      changed.push_back("nova_key_root");
    controls_["nova_key_root"]->set(kr);
  }
  if (controls_.count("nova_key_scale")) {
    vital::mono_float ks = static_cast<vital::mono_float>(ctx.scale_id);
    if (std::abs(controls_["nova_key_scale"]->value() - ks) > 1e-6f)
      changed.push_back("nova_key_scale");
    controls_["nova_key_scale"]->set(ks);
  }
  if (controls_.count("sample_transpose_quantize")) {
    vital::mono_float qmask = static_cast<vital::mono_float>(
        nova_key::vitalTransposeQuantizeMask(ctx.key_root, ctx.scale_id));
    if (std::abs(controls_["sample_transpose_quantize"]->value() - qmask) > 1e-6f)
      changed.push_back("sample_transpose_quantize");
    controls_["sample_transpose_quantize"]->set(qmask);
  }
  if (notify_host && !changed.empty())
    notifyHostParametersChanged(changed);
  return true;
}

std::string SynthBase::getUiView() const {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  return ui_view_;
}

void SynthBase::setUiView(const std::string& mode, bool persist) {
  std::string norm = (mode == "perform") ? "perform" : "design";
  {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    ui_view_ = norm;
  }
  if (persist)
    LoadSave::saveUiView(norm);
}

void SynthBase::setUiViewChangeCallback(std::function<void(const std::string&)> callback) {
  std::lock_guard<std::mutex> lock(snapshot_mutex_);
  ui_view_callback_ = std::move(callback);
}

void SynthBase::notifyUiViewChanged() {
  std::function<void(const std::string&)> cb;
  std::string cur;
  {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    cb = ui_view_callback_;
    cur = ui_view_;
  }
  if (cb)
    cb(cur);
}

std::string SynthBase::inferRole() {
  {
    std::lock_guard<std::mutex> lock(snapshot_mutex_);
    if (!role_.empty())
      return role_;
  }
  if (controls_.count("nova_bus_role")) {
    int bus_role = static_cast<int>(std::lround(controls_["nova_bus_role"]->value()));
    if (bus_role == 2)
      return "kick";
    if (bus_role == 1)
      return "vocal";
  }
  String norm = LoadSave::normalizeStyleName(getStyle(), getPresetName());
  if (norm == "Bass / Sub") return "bass";
  if (norm == "Supersaw") return "chords";
  if (norm == "Pad") return "pad";
  if (norm == "Pluck / Keys") return "pluck";
  if (norm == "Lead") return "lead";
  if (norm == "Wub / FX Hit") return "wub";
  if (norm == "Vocal Chop") return "vocal_chop";
  if (norm == "Vocal FX") return "vocal";
  if (norm == "Bus / Pump FX") return "bus_fx";
#if NOVA_FX_PLUGIN
  return "fx";
#else
  return "synth";
#endif
}

bool SynthBase::loadFromJson(const json& data) {
  pauseProcessing(true);
  engine_->allSoundsOff();
  try {
    bool result = LoadSave::jsonToState(this, save_info_, data);
    pauseProcessing(false);
    return result;
  }
  catch (const json::exception& e) {
    pauseProcessing(false);
    throw e;
  }
}

bool SynthBase::loadFromFile(File preset, std::string& error) {
  if (!preset.exists())
    return false;
  
  try {
    json parsed_json_state = json::parse(preset.loadFileAsString().toStdString(), nullptr);
    if (!loadFromJson(parsed_json_state)) {
      error = "Preset was created with a newer version.";
      return false;
    }

    active_file_ = preset;
  }
  catch (const json::exception& e) {
    error = "Preset file is corrupted.";
    return false;
  }
  
  if (getPresetName().isEmpty())
    setPresetName(preset.getFileNameWithoutExtension());

  SynthGuiInterface* gui_interface = getGuiInterface();
  if (gui_interface) {
    gui_interface->updateFullGui();
    gui_interface->notifyFresh();
  }

  return true;
}

void SynthBase::renderAudioToFile(File file, float seconds, float bpm, std::vector<int> notes, bool render_images) {
  static constexpr int kSampleRate = 44100;
  static constexpr int kPreProcessSamples = 44100;
  static constexpr int kFadeSamples = 200;
  static constexpr int kBufferSize = 64;
  static constexpr int kVideoRate = 30;
  static constexpr int kImageNumberPlaces = 3;
  static constexpr int kImageWidth = 500;
  static constexpr int kImageHeight = 250;
  static constexpr int kOscilloscopeResolution = 512;
  static constexpr float kFadeRatio = 0.3f;

  ScopedLock lock(getCriticalSection());

  processModulationChanges();
  engine_->setSampleRate(kSampleRate);
  engine_->setBpm(bpm);
  engine_->updateAllModulationSwitches();

  double sample_time = 1.0 / getSampleRate();
  double current_time = -kPreProcessSamples * sample_time;

  for (int samples = 0; samples < kPreProcessSamples; samples += kBufferSize) {
    engine_->correctToTime(current_time);
    current_time += kBufferSize * sample_time;
    engine_->process(kBufferSize);
  }

  for (int note : notes)
    engine_->noteOn(note, 0.7f, 0, 0);

  file.deleteFile();
  std::unique_ptr<FileOutputStream> file_stream = file.createOutputStream();
  WavAudioFormat wav_format;
  std::unique_ptr<AudioFormatWriter> writer(wav_format.createWriterFor(file_stream.get(), kSampleRate, 2, 16, {}, 0));

  int on_samples = seconds * kSampleRate;
  int total_samples = on_samples + seconds * kSampleRate * kFadeRatio;
  std::unique_ptr<float[]> left_buffer = std::make_unique<float[]>(kBufferSize);
  std::unique_ptr<float[]> right_buffer = std::make_unique<float[]>(kBufferSize);
  float* buffers[2] = { left_buffer.get(), right_buffer.get() };
  const vital::mono_float* engine_output = (const vital::mono_float*)engine_->output(0)->buffer;

#if JUCE_MODULE_AVAILABLE_juce_graphics
  int current_image_index = -1;
  PNGImageFormat png;
  File images_folder = File::getCurrentWorkingDirectory().getChildFile("images");
  if (!images_folder.exists() && render_images)
    images_folder.createDirectory();
  const vital::poly_float* memory = getOscilloscopeMemory();
#endif

  for (int samples = 0; samples < total_samples; samples += kBufferSize) {
    engine_->correctToTime(current_time);
    current_time += kBufferSize * sample_time;
    engine_->process(kBufferSize);
    updateMemoryOutput(kBufferSize, engine_->output(0)->buffer);

    if (on_samples > samples && on_samples <= samples + kBufferSize) {
      for (int note : notes)
        engine_->noteOff(note, 0.5f, 0, 0);
    }

    for (int i = 0; i < kBufferSize; ++i) {
      vital::mono_float t = (total_samples - samples) / (1.0f * kFadeSamples);
      t = vital::utils::min(t, 1.0f);
      left_buffer[i] = t * engine_output[vital::poly_float::kSize * i];
      right_buffer[i] = t * engine_output[vital::poly_float::kSize * i + 1];
    }

    writer->writeFromFloatArrays(buffers, 2, kBufferSize);

  #if JUCE_MODULE_AVAILABLE_juce_graphics
    int image_index = (samples * kVideoRate) / kSampleRate;
    if (image_index > current_image_index && render_images) {
      current_image_index = image_index;
      String number(image_index);
      while (number.length() < kImageNumberPlaces)
        number = "0" + number;

      File image_file = images_folder.getChildFile("rendered_image" + number + ".png");
      FileOutputStream image_file_stream(image_file);
      Image image(Image::RGB, kImageWidth, kImageHeight, true);
      Graphics g(image);
      g.fillAll(Colour(0xff1d2125));

      Path left_path;
      Path right_path;
      left_path.startNewSubPath(-2.0f, kImageHeight / 2);
      right_path.startNewSubPath(-2.0f, kImageHeight / 2);

      for (int i = 0; i < kOscilloscopeResolution; ++i) {
        float t = i / (kOscilloscopeResolution - 1.0f);
        float memory_spot = (1.0f * i * vital::kOscilloscopeMemoryResolution) / kOscilloscopeResolution;
        int memory_index = memory_spot;
        float remainder = memory_spot - memory_index;
        vital::poly_float from = memory[memory_index];
        vital::poly_float to = memory[memory_index + 1];
        vital::poly_float y = -vital::utils::interpolate(from, to, remainder) * kImageHeight / 2.0f + kImageHeight / 2;
        left_path.lineTo(t * kImageWidth, y[0]);
        right_path.lineTo(t * kImageWidth, y[1]);
      }
      left_path.lineTo(kImageWidth + 2.0f, kImageHeight / 2.0f);
      right_path.lineTo(kImageWidth + 2.0f, kImageHeight / 2.0f);

      g.setColour(Colour(0x64aa88ff));
      g.fillPath(left_path);
      g.fillPath(right_path);

      g.setColour(Colour(0xffaa88ff));
      g.strokePath(left_path, PathStrokeType(2.0f, PathStrokeType::curved, PathStrokeType::rounded));
      g.strokePath(right_path, PathStrokeType(2.0f, PathStrokeType::curved, PathStrokeType::rounded));

      png.writeImageToStream(image, image_file_stream);
    }
  #endif
  }

  writer->flush();
  file_stream->flush();

  writer = nullptr;
  file_stream.release();
}

void SynthBase::renderAudioForResynthesis(float* data, int samples, int note) {
  static constexpr int kPreProcessSamples = 44100;
  static constexpr int kBufferSize = 64;

  ScopedLock lock(getCriticalSection());

  double sample_time = 1.0 / getSampleRate();
  double current_time = -kPreProcessSamples * sample_time;

  engine_->allSoundsOff();
  for (int s = 0; s < kPreProcessSamples; s += kBufferSize) {
    engine_->correctToTime(current_time);
    current_time += kBufferSize * sample_time;
    engine_->process(kBufferSize);
  }

  engine_->noteOn(note, 0.7f, 0, 0);
  const vital::poly_float* engine_output = engine_->output(0)->buffer;
  float max_value = 0.01f;
  for (int s = 0; s < samples; s += kBufferSize) {
    int num_samples = std::min(samples - s, kBufferSize);
    engine_->correctToTime(current_time);
    current_time += num_samples * sample_time;
    engine_->process(num_samples);

    for (int i = 0; i < num_samples; ++i) {
      float sample = engine_output[i][0];
      data[s + i] = sample;
      max_value = std::max(max_value, fabsf(sample));
    }
  }

  float scale = 1.0f / max_value;
  for (int s = 0; s < samples; ++s)
    data[s] *= scale;

  engine_->allSoundsOff();
}

bool SynthBase::saveToFile(File preset) {
  String ext = preset.getFileExtension().toLowerCase();
  if (ext != ".novasynth" && ext != ".novasynthfx") {
#if NOVA_FX_PLUGIN
    preset = preset.withFileExtension(String(vital::kFxPresetExtension));
#else
    preset = preset.withFileExtension(String(vital::kPresetExtension));
#endif
  }

  File parent = preset.getParentDirectory();
  if (!parent.exists()) {
    if (!parent.createDirectory().wasOk() || !parent.hasWriteAccess())
      return false;
  }

  if (getPresetName().isEmpty())
    setPresetName(preset.getFileNameWithoutExtension());

  SynthGuiInterface* gui_interface = getGuiInterface();
  if (gui_interface)
    gui_interface->notifyFresh();

  json patch_json = saveToJson();
  patch_json.erase("track_name");
  patch_json.erase("track_color");

  if (preset.replaceWithText(patch_json.dump())) {
    active_file_ = preset;
    LoadSave::invalidateCachedPresetMeta(preset);
#if !HEADLESS
    if (std::getenv("NOVA_SKIP_BWPRESET_SYNC") == nullptr) {
      String clean_name = LoadSave::stripStarPrefix(getPresetName()).trim();
      String style_str = LoadSave::normalizeStyleName(getStyle(), clean_name);
#if NOVA_FX_PLUGIN
      bool is_fx = true;
#else
      bool is_fx = false;
#endif
      if (clean_name.isNotEmpty()) {
        auto sync_res = NovaBwpresetSync::syncPatchToBitwigLibrary(
            patch_json, clean_name, style_str, is_fx, true);
        triggerSaveToast(sync_res.ok ? "SAVED + BITWIG SYNCED" : "PRESET SAVED");
      }
      else {
        triggerSaveToast("PRESET SAVED");
      }
    }
    else {
      triggerSaveToast("PRESET SAVED");
    }
#endif
    return true;
  }
  return false;
}

bool SynthBase::saveToActiveFile() {
  if (!active_file_.exists() || !active_file_.hasWriteAccess())
    return false;

  return saveToFile(active_file_);
}

void SynthBase::setMpeEnabled(bool enabled) {
  midi_manager_->setMpeEnabled(enabled);
}

void SynthBase::processAudio(AudioSampleBuffer* buffer, int channels, int samples, int offset) {
  if (expired_)
    return;

  engine_->process(samples);
  writeAudio(buffer, channels, samples, offset);
}

void SynthBase::processAudioWithInput(AudioSampleBuffer* buffer, const vital::poly_float* input_buffer,
                                      int channels, int samples, int offset) {
  if (expired_)
    return;

  engine_->processWithInput(input_buffer, samples);
  writeAudio(buffer, channels, samples, offset);
}

void SynthBase::processAudioHybridWithInput(AudioSampleBuffer* buffer, const vital::poly_float* input_buffer,
                                            int channels, int samples, int offset) {
  if (expired_)
    return;

  engine_->processHybridWithInput(input_buffer, samples);
  writeAudio(buffer, channels, samples, offset);
}

void SynthBase::writeAudio(AudioSampleBuffer* buffer, int channels, int samples, int offset) {
  const vital::mono_float* engine_output = (const vital::mono_float*)engine_->output(0)->buffer;
  for (int channel = 0; channel < channels; ++channel) {
    float* channel_data = buffer->getWritePointer(channel, offset);

    for (int i = 0; i < samples; ++i) {
      channel_data[i] = engine_output[vital::poly_float::kSize * i + channel];
      VITAL_ASSERT(std::isfinite(channel_data[i]));
    }
  }

  updateMemoryOutput(samples, engine_->output(0)->buffer);
}

void SynthBase::processMidi(MidiBuffer& midi_messages, int start_sample, int end_sample) {
  bool process_all = end_sample == 0;
  for (const MidiMessageMetadata message : midi_messages) {
    int midi_sample = message.samplePosition;
    if (process_all || (midi_sample >= start_sample && midi_sample < end_sample))
      midi_manager_->processMidiMessage(message.getMessage(), midi_sample - start_sample);
  }
}

void SynthBase::processKeyboardEvents(MidiBuffer& buffer, int num_samples) {
  midi_manager_->replaceKeyboardMessages(buffer, num_samples);
}

void SynthBase::processModulationChanges() {
  vital::modulation_change change;
  while (getNextModulationChange(change)) {
    if (change.disconnecting)
      engine_->disconnectModulation(change);
    else
      engine_->connectModulation(change);
  }
}

void SynthBase::updateMemoryOutput(int samples, const vital::poly_float* audio) {
  for (int i = 0; i < samples; ++i)
    audio_memory_->push(audio[i]);

  vital::mono_float last_played = engine_->getLastActiveNote();
  last_played = vital::utils::clamp(last_played, kOutputWindowMinNote, kOutputWindowMaxNote);

  int num_pressed = engine_->getNumPressedNotes();
  int output_inc = std::max<int>(1, engine_->getSampleRate() / vital::kOscilloscopeMemorySampleRate);
  int oscilloscope_samples = 2 * vital::kOscilloscopeMemoryResolution;

  if (last_played && (last_played_note_ != last_played || num_pressed > last_num_pressed_)) {
    last_played_note_ = last_played;
    
    vital::mono_float frequency = vital::utils::midiNoteToFrequency(last_played_note_);
    vital::mono_float period = engine_->getSampleRate() / frequency;
    int window_length = output_inc * vital::kOscilloscopeMemoryResolution;

    memory_reset_period_ = period;
    while (memory_reset_period_ < window_length)
      memory_reset_period_ += memory_reset_period_;

    memory_reset_period_ = std::min(memory_reset_period_, 2.0f * window_length);
    memory_index_ = 0;
    vital::utils::copyBuffer(oscilloscope_memory_, oscilloscope_memory_write_, oscilloscope_samples);
  }
  last_num_pressed_ = num_pressed;

  for (; memory_input_offset_ < samples; memory_input_offset_ += output_inc) {
    int input_index = vital::utils::iclamp(memory_input_offset_, 0, samples);
    memory_index_ = vital::utils::iclamp(memory_index_, 0, oscilloscope_samples - 1);
    VITAL_ASSERT(input_index >= 0);
    VITAL_ASSERT(input_index < samples);
    VITAL_ASSERT(memory_index_ >= 0);
    VITAL_ASSERT(memory_index_ < oscilloscope_samples);
    oscilloscope_memory_write_[memory_index_++] = audio[input_index];

    if (memory_index_ * output_inc >= memory_reset_period_) {
      memory_input_offset_ += memory_reset_period_ - memory_index_ * output_inc;
      memory_index_ = 0;
      vital::utils::copyBuffer(oscilloscope_memory_, oscilloscope_memory_write_, oscilloscope_samples);
    }
  }

  memory_input_offset_ -= samples;
}

void SynthBase::armMidiLearn(const std::string& name) {
  midi_manager_->armMidiLearn(name);
}

void SynthBase::cancelMidiLearn() {
  midi_manager_->cancelMidiLearn();
}

void SynthBase::clearMidiLearn(const std::string& name) {
  midi_manager_->clearMidiLearn(name);
}

bool SynthBase::isMidiMapped(const std::string& name) {
  return midi_manager_->isMidiMapped(name);
}

void SynthBase::setAuthor(const String& author) {
  save_info_["author"] = author;
}

void SynthBase::setComments(const String& comments) {
  save_info_["comments"] = comments;
}

void SynthBase::setStyle(const String& style) {
  save_info_["style"] = style;
}

void SynthBase::setPresetName(const String& preset_name) {
  save_info_["preset_name"] = preset_name;
}

void SynthBase::setMacroName(int index, const String& macro_name) {
  save_info_["macro" + std::to_string(index + 1)] = macro_name;
}

String SynthBase::getAuthor() {
  return save_info_["author"];
}

String SynthBase::getComments() {
  return save_info_["comments"];
}

String SynthBase::getStyle() {
  return save_info_["style"];
}

String SynthBase::getPresetName() {
  return save_info_["preset_name"];
}

String SynthBase::getMacroName(int index) {
  String name = save_info_["macro" + std::to_string(index + 1)];
  if (name.trim().isEmpty())
    return "MACRO " + String(index + 1);
  return name;
}

const vital::StereoMemory* SynthBase::getEqualizerMemory() {
  if (engine_)
    return engine_->getEqualizerMemory();
  return nullptr;
}

vital::ModulationConnectionBank& SynthBase::getModulationBank() {
  return engine_->getModulationBank();
}

void SynthBase::notifyOversamplingChanged() {
  pauseProcessing(true);
  engine_->allSoundsOff();
  checkOversampling();
  pauseProcessing(false);
}

void SynthBase::checkOversampling() {
  return engine_->checkOversampling();
}

void SynthBase::ValueChangedCallback::messageCallback() {
  if (auto synth_base = listener.lock()) {
    SynthGuiInterface* gui_interface = (*synth_base)->getGuiInterface();
    if (gui_interface) {
      gui_interface->updateGuiControl(control_name, value);
      if (control_name != "pitch_wheel")
        gui_interface->notifyChange();
    }
  }
}
