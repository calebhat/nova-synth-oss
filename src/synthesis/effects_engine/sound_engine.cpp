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

#include "sound_engine.h"

#include "compressor_module.h"
#include "flanger_module.h"
#include "phaser_module.h"
#include "decimator.h"
#include "modulation_connection_processor.h"
#include "synth_constants.h"
#include "effects_modulation_handler.h"
#include "peak_meter.h"
#include "nova_fx_telemetry.h"
#include "nova_output_bus.h"
#include "nova_pitch_processor.h"
#include "nova_neural_timbre.h"
#include "nova_spectral_morph.h"
#include "nova_studio_fx.h"
#include "operators.h"
#include "reorderable_effect_chain.h"
#include "value_switch.h"

namespace vital {

  SoundEngine::SoundEngine() : SynthModule(0, 1), modulation_handler_(nullptr), nova_pitch_(nullptr),
                               nova_neural_timbre_(nullptr), upsampler_(nullptr), effect_chain_(nullptr), nova_spectral_morph_(nullptr),
                               nova_studio_fx_(nullptr), nova_output_bus_(nullptr),
                               volume_control_(nullptr), stereo_routing_control_(nullptr),
                               stereo_mode_control_(nullptr), pitch_snap_control_(nullptr),
                               pitch_smooth_control_(nullptr), formant_shift_control_(nullptr),
                               vocal_double_control_(nullptr), harmony_mix_control_(nullptr),
                               vocoder_mix_control_(nullptr), stutter_mode_control_(nullptr),
                               soft_clip_control_(nullptr), fx_telemetry_(nullptr), status_updates_enabled_(true),
                               active_fx_oversample_(1), last_oversampling_amount_(-1),
                               last_sample_rate_(-1), peak_meter_(nullptr) {
    init();
    bps_ = data_->controls["beats_per_minute"];
    modulation_processors_.reserve(kMaxModulationConnections);
  }

  SoundEngine::~SoundEngine() {
    modulation_handler_->prepareDestroy();
  }

  void SoundEngine::init() {
    createBaseControl("bypass");
    oversampling_ = createBaseControl("oversampling");
    legato_ = createBaseControl("legato");

    Output* stereo_routing = createMonoModControl("stereo_routing");
    Value* stereo_mode = createBaseControl("stereo_mode");
    Output* beats_per_second = createMonoModControl("beats_per_minute");
    cr::LowerBound* beats_per_second_clamped = new cr::LowerBound(0.0f);
    beats_per_second_clamped->plug(beats_per_second);
    addProcessor(beats_per_second_clamped);

    Output* polyphony = createMonoModControl("polyphony");
    Value* voice_priority = createBaseControl("voice_priority");
    Value* voice_override = createBaseControl("voice_override");

    modulation_handler_ = new EffectsModulationHandler(beats_per_second_clamped->output());
    addSubmodule(modulation_handler_);
    modulation_handler_->setPolyphony(vital::kMaxPolyphony);
    modulation_handler_->plug(polyphony, VoiceHandler::kPolyphony);
    modulation_handler_->plug(voice_priority, VoiceHandler::kVoicePriority);
    modulation_handler_->plug(voice_override, VoiceHandler::kVoiceOverride);

    addProcessor(modulation_handler_);

    createBaseControl("pitch_wheel");
    createBaseControl("mod_wheel");

    Output* pitch_snap = createMonoModControl("nova_pitch_snap");
    Output* pitch_speed = createMonoModControl("nova_pitch_speed");
    Output* pitch_smooth = createMonoModControl("nova_pitch_smooth");
    Output* pitch_humanize = createMonoModControl("nova_pitch_humanize");
    Value* pitch_note_mask = createBaseControl("nova_pitch_note_mask");
    Output* formant_shift = createMonoModControl("nova_formant_shift");
    Output* vocal_double = createMonoModControl("nova_vocal_double");
    Value* key_root = createBaseControl("nova_key_root");
    Value* key_scale = createBaseControl("nova_key_scale");
    Output* harmony_mix = createMonoModControl("nova_harmony_mix");
    Value* harmony_mode = createBaseControl("nova_harmony_mode");
    Output* pitch_mix = createMonoModControl("nova_pitch_mix");
    Output* vocoder_mix = createMonoModControl("nova_vocoder_mix");
    Value* vocoder_mode = createBaseControl("nova_vocoder_mode");
    Output* midi_vocal_mix = createMonoModControl("nova_midi_vocal_mix");
    Output* midi_vocal_formant = createMonoModControl("nova_midi_vocal_formant");
    Output* neural_timbre_mix = createMonoModControl("nova_neural_timbre_mix");
    Output* neural_timbre_formant = createMonoModControl("nova_neural_timbre_formant");
    Output* neural_timbre_preserve = createMonoModControl("nova_neural_timbre_preserve");

    nova_pitch_ = new NovaPitchProcessor();
    nova_pitch_->plug(pitch_snap, NovaPitchProcessor::kPitchSnap);
    nova_pitch_->plug(pitch_speed, NovaPitchProcessor::kPitchSpeed);
    nova_pitch_->plug(pitch_smooth, NovaPitchProcessor::kPitchSmooth);
    nova_pitch_->plug(pitch_humanize, NovaPitchProcessor::kPitchHumanize);
    nova_pitch_->plug(pitch_note_mask, NovaPitchProcessor::kPitchNoteMask);
    nova_pitch_->plug(formant_shift, NovaPitchProcessor::kFormantShift);
    nova_pitch_->plug(vocal_double, NovaPitchProcessor::kVocalDouble);
    nova_pitch_->plug(key_root, NovaPitchProcessor::kKeyRoot);
    nova_pitch_->plug(key_scale, NovaPitchProcessor::kKeyScale);
    nova_pitch_->plug(harmony_mix, NovaPitchProcessor::kHarmonyMix);
    nova_pitch_->plug(harmony_mode, NovaPitchProcessor::kHarmonyMode);
    nova_pitch_->plug(pitch_mix, NovaPitchProcessor::kPitchMix);
    nova_pitch_->plug(vocoder_mix, NovaPitchProcessor::kVocoderMix);
    nova_pitch_->plug(vocoder_mode, NovaPitchProcessor::kVocoderMode);
    nova_pitch_->plug(midi_vocal_mix, NovaPitchProcessor::kMidiVocalMix);
    nova_pitch_->plug(midi_vocal_formant, NovaPitchProcessor::kMidiVocalFormant);
    addIdleProcessor(nova_pitch_);

    nova_neural_timbre_ = new NovaNeuralTimbreProcessor();
    nova_neural_timbre_->plug(neural_timbre_mix, NovaNeuralTimbreProcessor::kMix);
    nova_neural_timbre_->plug(neural_timbre_formant, NovaNeuralTimbreProcessor::kFormantShift);
    nova_neural_timbre_->plug(neural_timbre_preserve, NovaNeuralTimbreProcessor::kPreserve);
    addIdleProcessor(nova_neural_timbre_);

    upsampler_ = new Upsampler();
    addIdleProcessor(upsampler_);

    Value* effect_chain_order = createBaseControl("effect_chain_order");
    effect_chain_ = new ReorderableEffectChain(beats_per_second, modulation_handler_->midi_offset_output());
    addSubmodule(effect_chain_);
    addProcessor(effect_chain_);
    effect_chain_->plug(upsampler_, ReorderableEffectChain::kAudio);
    effect_chain_->plug(effect_chain_order, ReorderableEffectChain::kOrder);

    SynthModule* compressor = effect_chain_->getEffect(constants::kCompressor);
    createStatusOutput("compressor_low_input", compressor->output(CompressorModule::kLowInputMeanSquared));
    createStatusOutput("compressor_band_input", compressor->output(CompressorModule::kBandInputMeanSquared));
    createStatusOutput("compressor_high_input", compressor->output(CompressorModule::kHighInputMeanSquared));
    createStatusOutput("compressor_low_output", compressor->output(CompressorModule::kLowOutputMeanSquared));
    createStatusOutput("compressor_band_output", compressor->output(CompressorModule::kBandOutputMeanSquared));
    createStatusOutput("compressor_high_output", compressor->output(CompressorModule::kHighOutputMeanSquared));

    SynthModule* chorus = effect_chain_->getEffect(constants::kChorus);
    for (int i = 0; i < ChorusModule::kMaxDelayPairs; ++i)
      createStatusOutput("chorus_delays" + std::to_string(i + 1), chorus->output(i + 1));

    SynthModule* phaser = effect_chain_->getEffect(constants::kPhaser);
    createStatusOutput("phaser_cutoff", phaser->output(PhaserModule::kCutoffOutput));

    SynthModule* flanger = effect_chain_->getEffect(constants::kFlanger);
    createStatusOutput("flanger_delay_frequency", flanger->output(FlangerModule::kFrequencyOutput));

    Decimator* decimator = new Decimator(3);
    decimator->plug(effect_chain_);
    addProcessor(decimator);

    StereoEncoder* decoder = new StereoEncoder(true);
    decoder->plug(decimator, StereoEncoder::kAudio);
    decoder->plug(stereo_routing, StereoEncoder::kEncodingValue);
    decoder->plug(stereo_mode, StereoEncoder::kMode);
    addProcessor(decoder);

    Output* volume = createMonoModControl("volume");
    SmoothVolume* scaled_audio = new SmoothVolume();
    scaled_audio->plug(decoder, SmoothVolume::kAudioRate);
    scaled_audio->plug(volume, SmoothVolume::kDb);

    Output* nova_morph_amount = createMonoModControl("nova_morph_amount");
    Value* nova_morph_source = createBaseControl("nova_morph_source");
    Value* nova_morph_direction = createBaseControl("nova_morph_direction");
    Value* nova_morph_resolution = createBaseControl("nova_morph_resolution");
    Output* nova_morph_bandwidth = createMonoModControl("nova_morph_bandwidth");
    Output* nova_morph_transient = createMonoModControl("nova_morph_transient");
    Output* nova_morph_dynamics = createMonoModControl("nova_morph_dynamics");

    nova_spectral_morph_ = new NovaSpectralMorphProcessor();
    nova_spectral_morph_->plug(scaled_audio, NovaSpectralMorphProcessor::kAudio);
    nova_spectral_morph_->plug(nova_morph_amount, NovaSpectralMorphProcessor::kAmount);
    nova_spectral_morph_->plug(nova_morph_source, NovaSpectralMorphProcessor::kSource);
    nova_spectral_morph_->plug(nova_morph_direction, NovaSpectralMorphProcessor::kDirection);
    nova_spectral_morph_->plug(nova_morph_resolution, NovaSpectralMorphProcessor::kResolution);
    nova_spectral_morph_->plug(nova_morph_bandwidth, NovaSpectralMorphProcessor::kBandwidth);
    nova_spectral_morph_->plug(nova_morph_transient, NovaSpectralMorphProcessor::kTransientGuard);
    nova_spectral_morph_->plug(nova_morph_dynamics, NovaSpectralMorphProcessor::kDynamicsDepth);

    Value* nova_stutter_mode = createBaseControl("nova_stutter_mode");
    Output* nova_stutter_mix = createMonoModControl("nova_stutter_mix");
    Output* nova_shimmer_mix = createMonoModControl("nova_shimmer_mix");
    Output* nova_granular_mix = createMonoModControl("nova_granular_mix");
    Output* nova_tape_warmth = createMonoModControl("nova_tape_warmth");
    Output* nova_air_exciter = createMonoModControl("nova_air_exciter");
    Output* nova_soft_clip = createMonoModControl("nova_soft_clip");
    Value* nova_flip_bars = createBaseControl("nova_flip_bars");
    Output* nova_flip_random = createMonoModControl("nova_flip_random");
    Output* nova_flip_swing = createMonoModControl("nova_flip_swing");
    Output* nova_flip_choke = createMonoModControl("nova_flip_choke");
    Value* nova_flip_mask = createBaseControl("nova_flip_mask");
    Value* nova_stutter_clean = createBaseControl("nova_stutter_clean");

    nova_studio_fx_ = new NovaStudioFxProcessor();
    nova_studio_fx_->plug(nova_spectral_morph_, NovaStudioFxProcessor::kAudio);
    nova_studio_fx_->plug(beats_per_second_clamped, NovaStudioFxProcessor::kBeatsPerSecond);
    nova_studio_fx_->plug(nova_stutter_mode, NovaStudioFxProcessor::kStutterMode);
    nova_studio_fx_->plug(nova_stutter_mix, NovaStudioFxProcessor::kStutterMix);
    nova_studio_fx_->plug(nova_shimmer_mix, NovaStudioFxProcessor::kShimmerMix);
    nova_studio_fx_->plug(nova_granular_mix, NovaStudioFxProcessor::kGranularMix);
    nova_studio_fx_->plug(nova_tape_warmth, NovaStudioFxProcessor::kTapeWarmth);
    nova_studio_fx_->plug(nova_air_exciter, NovaStudioFxProcessor::kAirExciter);
    nova_studio_fx_->plug(nova_soft_clip, NovaStudioFxProcessor::kSoftClip);
    nova_studio_fx_->plug(nova_flip_bars, NovaStudioFxProcessor::kFlipBars);
    nova_studio_fx_->plug(nova_flip_random, NovaStudioFxProcessor::kFlipRandom);
    nova_studio_fx_->plug(nova_flip_swing, NovaStudioFxProcessor::kFlipSwing);
    nova_studio_fx_->plug(nova_flip_choke, NovaStudioFxProcessor::kFlipChoke);
    nova_studio_fx_->plug(nova_flip_mask, NovaStudioFxProcessor::kFlipMask);
    nova_studio_fx_->plug(nova_stutter_clean, NovaStudioFxProcessor::kStutterClean);

    Output* nova_sub_mono_hz = createMonoModControl("nova_sub_mono_hz");
    Output* nova_pocket_hpf_hz = createMonoModControl("nova_pocket_hpf_hz");
    Output* nova_pump_depth = createMonoModControl("nova_pump_depth");
    Output* nova_pump_rate = createMonoModControl("nova_pump_rate");
    Output* nova_output_trim_db = createMonoModControl("nova_output_trim_db");
    Output* nova_vocal_pocket_db = createMonoModControl("nova_vocal_pocket_db");
    Value* nova_bus_role = createBaseControl("nova_bus_role");
    Output* nova_sc_low_db = createMonoModControl("nova_sc_low_db");
    Output* nova_pump_shape = createMonoModControl("nova_pump_shape");

    nova_output_bus_ = new NovaOutputBus();
    nova_output_bus_->plug(nova_studio_fx_, NovaOutputBus::kAudio);
    nova_output_bus_->plug(nova_sub_mono_hz, NovaOutputBus::kSubMonoHz);
    nova_output_bus_->plug(nova_pocket_hpf_hz, NovaOutputBus::kPocketHpfHz);
    nova_output_bus_->plug(nova_pump_depth, NovaOutputBus::kPumpDepth);
    nova_output_bus_->plug(nova_pump_rate, NovaOutputBus::kPumpRate);
    nova_output_bus_->plug(nova_output_trim_db, NovaOutputBus::kOutputTrimDb);
    nova_output_bus_->plug(beats_per_second_clamped, NovaOutputBus::kBeatsPerSecond);
    nova_output_bus_->plug(nova_vocal_pocket_db, NovaOutputBus::kVocalPocketDb);
    nova_output_bus_->plug(nova_bus_role, NovaOutputBus::kBusRole);
    nova_output_bus_->plug(nova_sc_low_db, NovaOutputBus::kScLowDb);
    nova_output_bus_->plug(nova_pump_shape, NovaOutputBus::kPumpShape);

    peak_meter_ = new PeakMeter();
    peak_meter_->plug(nova_output_bus_, 0);
    createStatusOutput("peak_meter", peak_meter_->output(PeakMeter::kLevel));
    createStatusOutput("peak_meter_memory", peak_meter_->output(PeakMeter::kMemoryPeak));

    Clamp* clamp = new Clamp(-2.1f, 2.1f);
    clamp->plug(nova_output_bus_);
    
    addProcessor(scaled_audio);
    addProcessor(nova_spectral_morph_);
    addProcessor(nova_studio_fx_);
    addProcessor(nova_output_bus_);
    addProcessor(peak_meter_);

    addProcessor(clamp);
    clamp->useOutput(output());

    SynthModule::init();
    if (nova_studio_fx_ && data_->controls.count("nova_fx_duck"))
      nova_studio_fx_->plug(data_->controls["nova_fx_duck"], NovaStudioFxProcessor::kFxDuck);
    if (nova_studio_fx_ && data_->controls.count("beats_per_minute"))
      nova_studio_fx_->plug(data_->controls["beats_per_minute"], NovaStudioFxProcessor::kBeatsPerSecond);
    if (nova_output_bus_ && data_->controls.count("beats_per_minute"))
      nova_output_bus_->plug(data_->controls["beats_per_minute"], NovaOutputBus::kBeatsPerSecond);
    if (data_->controls.count("nova_pitch_snap"))
      pitch_snap_control_ = data_->controls["nova_pitch_snap"];
    if (data_->controls.count("nova_pitch_smooth"))
      pitch_smooth_control_ = data_->controls["nova_pitch_smooth"];
    if (data_->controls.count("nova_formant_shift"))
      formant_shift_control_ = data_->controls["nova_formant_shift"];
    if (data_->controls.count("nova_vocal_double"))
      vocal_double_control_ = data_->controls["nova_vocal_double"];
    if (data_->controls.count("nova_harmony_mix"))
      harmony_mix_control_ = data_->controls["nova_harmony_mix"];
    if (data_->controls.count("nova_vocoder_mix"))
      vocoder_mix_control_ = data_->controls["nova_vocoder_mix"];
    // Default FX rack to 0.0 dB unity (sqrt(6400) - 80 = 0 dB) & 1x native rate for bit-exact dry passthrough!
    if (data_->controls.count("volume")) {
      volume_control_ = data_->controls["volume"];
      volume_control_->set(6400.0f);
    }
    if (data_->controls.count("oversampling"))
      data_->controls["oversampling"]->set(0.0f);
    if (data_->controls.count("stereo_routing"))
      stereo_routing_control_ = data_->controls["stereo_routing"];
    if (data_->controls.count("stereo_mode"))
      stereo_mode_control_ = data_->controls["stereo_mode"];
    if (data_->controls.count("nova_stutter_mode"))
      stutter_mode_control_ = data_->controls["nova_stutter_mode"];
    if (data_->controls.count("nova_soft_clip"))
      soft_clip_control_ = data_->controls["nova_soft_clip"];
    static const char* kNovaTriggerNames[kNumNovaAudioTriggers] = {
      "nova_stutter_mode", "nova_stutter_clean", "nova_shimmer_mix", "nova_granular_mix",
      "nova_tape_warmth", "nova_air_exciter", "nova_soft_clip",
      "nova_sub_mono_hz", "nova_pocket_hpf_hz", "nova_pump_depth", "nova_pump_shape",
      "nova_output_trim_db", "nova_vocal_pocket_db", "nova_sc_low_db", "nova_bus_role",
      "nova_formant_shift", "nova_vocoder_mix", "nova_morph_amount",
      "nova_pitch_snap", "nova_pitch_smooth", "nova_vocal_double",
      "nova_harmony_mix", "nova_midi_vocal_mix", "nova_neural_timbre_mix"
    };
    for (int i = 0; i < kNumNovaAudioTriggers; ++i)
      nova_audio_triggers_[i] = data_->controls.count(kNovaTriggerNames[i]) ? data_->controls[kNovaTriggerNames[i]] : nullptr;
    syncTelemetryRouting();
    disableUnnecessaryModSources();
    setOversamplingAmount(kDefaultOversamplingAmount, kDefaultSampleRate);
  }

  void SoundEngine::connectModulation(const modulation_change& change) {
    change.modulation_processor->plug(change.source, ModulationConnectionProcessor::kModulationInput);
    change.modulation_processor->setDestinationScale(change.destination_scale);
    VITAL_ASSERT(vital::utils::isFinite(change.destination_scale));

    Processor* destination = change.mono_destination;
    bool polyphonic = change.source->owner->isPolyphonic() && change.poly_destination;
    change.modulation_processor->setPolyphonicModulation(polyphonic);
    if (polyphonic)
      destination = change.poly_destination;

    if (!destination->isControlRate() && !change.source->isControlRate()) {
      change.source->owner->setControlRate(false);
      change.modulation_processor->setControlRate(false);
    }

    change.source->owner->enable(true);
    change.modulation_processor->enable(true);
    destination->plugNext(change.modulation_processor);
    change.modulation_processor->process(1);
    destination->process(1);

    change.mono_modulation_switch->set(1);
    if (change.poly_modulation_switch)
      change.poly_modulation_switch->set(1);

    modulation_processors_.push_back(change.modulation_processor);
  }

  int SoundEngine::getNumPressedNotes() {
    return modulation_handler_->getNumPressedNotes();
  }

  void SoundEngine::disconnectModulation(const modulation_change& change) {
    Processor* destination = change.mono_destination;
    if (change.source->owner->isPolyphonic() && change.poly_destination)
      destination = change.poly_destination;

    destination->unplug(change.modulation_processor);

    if (change.mono_destination->connectedInputs() == 1 &&
        (change.poly_destination == nullptr || change.poly_destination->connectedInputs() == 0)) {
      change.mono_modulation_switch->set(0);

      if (change.poly_modulation_switch)
        change.poly_modulation_switch->set(0);
    }

    change.modulation_processor->enable(false);
    change.modulation_processor->setControlRate(true);
    if (change.num_audio_rate == 0)
      change.source->owner->setControlRate(true);
    modulation_processors_.remove(change.modulation_processor);
  }

  int SoundEngine::getNumActiveVoices() {
    return modulation_handler_->getNumActiveVoices();
  }

  ModulationConnectionBank& SoundEngine::getModulationBank() {
    return modulation_handler_->getModulationBank();
  }

  mono_float SoundEngine::getLastActiveNote() const {
    return modulation_handler_->getLastActiveNote();
  }

  void SoundEngine::setTuning(const Tuning* tuning) {
    modulation_handler_->setTuning(tuning);
  }

  void SoundEngine::checkOversampling() {
    int oversampling_amount = oversampling_->value();
    int sample_rate = getSampleRate();
    if (last_oversampling_amount_ != oversampling_amount || last_sample_rate_ != sample_rate) {
      setOversamplingAmount(1 << oversampling_amount, sample_rate);
      last_oversampling_amount_ = oversampling_amount;
      last_sample_rate_ = sample_rate;
    }
  }

  void SoundEngine::setOversamplingAmount(int oversampling_amount, int sample_rate) {
    static constexpr int kBaseSampleRate = 44100;
    int oversample = oversampling_amount;
    int sample_rate_mult = sample_rate / kBaseSampleRate;
    while (sample_rate_mult > 1 && oversample > 1) {
      sample_rate_mult >>= 1;
      oversample >>= 1;
    }

    if (nova_pitch_)
      nova_pitch_->setSampleRate(sample_rate);
    if (nova_neural_timbre_)
      nova_neural_timbre_->setSampleRate(sample_rate);
    upsampler_->setOversampleAmount(oversample);
    modulation_handler_->setOversampleAmount(oversample);
    effect_chain_->setOversampleAmount(oversample);
    active_fx_oversample_ = oversample;
  }

  bool SoundEngine::hasTailEffectsActive() const {
    return (effect_chain_ && effect_chain_->hasTailEffectOn()) ||
           (nova_spectral_morph_ && nova_spectral_morph_->isActive()) ||
           (nova_studio_fx_ && nova_studio_fx_->hasTailActive());
  }

  void SoundEngine::notifyWakeFromIdle() {
    if (nova_neural_timbre_)
      nova_neural_timbre_->notifyWakeFromIdle();
    if (nova_spectral_morph_)
      nova_spectral_morph_->notifyWakeFromIdle();
    if (nova_studio_fx_)
      nova_studio_fx_->notifyWakeFromIdle();
  }

  void SoundEngine::setStatusUpdatesEnabled(bool enabled) {
    status_updates_enabled_ = enabled;
    syncTelemetryRouting();
  }

  void SoundEngine::setFxTelemetry(NovaFxTelemetry* telemetry) noexcept {
    fx_telemetry_ = telemetry;
    syncTelemetryRouting();
  }

  void SoundEngine::syncTelemetryRouting() noexcept {
    NovaFxTelemetry* active = status_updates_enabled_ ? fx_telemetry_ : nullptr;
    if (nova_pitch_)
      nova_pitch_->setTelemetry(active);
    if (effect_chain_)
      effect_chain_->setTelemetry(active);
    if (nova_studio_fx_)
      nova_studio_fx_->setTelemetry(active);
    if (nova_output_bus_)
      nova_output_bus_->setTelemetry(active);
  }

  void SoundEngine::updateBlockTelemetry(const poly_float* audio_in, const poly_float* audio_out, int num_samples,
                                         bool pitch_ran, bool fx_ran, bool studio_ran, bool bus_ran) noexcept {
    if (!status_updates_enabled_ || !fx_telemetry_ || num_samples <= 0)
      return;

    if (!pitch_ran) {
      fx_telemetry_->pitch_detected_midi.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->pitch_error_cents.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->pitch_target_midi.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->pitch_raw_error_cents.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->harmony_active_voices.store(0u, std::memory_order_relaxed);
    }
    if (!fx_ran) {
      fx_telemetry_->mud_gr_db.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->deess_gr_db.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->expander_gr_db.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->fx_duck_gr_db.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->comp_gr_db.store(0.0f, std::memory_order_relaxed);
    }
    if (!bus_ran) {
      fx_telemetry_->pump_gain_db.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->sc_low_gr_db.store(0.0f, std::memory_order_relaxed);
      fx_telemetry_->vox_pocket_gr_db.store(0.0f, std::memory_order_relaxed);
    }

    auto to_db = [](float lin) -> float {
      return (lin <= 1.584893e-5f) ? -96.0f : std::clamp(20.0f * std::log10(lin), -96.0f, 12.0f);
    };

    if (audio_in) {
      float in_pk = 0.0f;
      float in_sq = 0.0f;
      for (int i = 0; i < num_samples; ++i) {
        float l = std::abs(audio_in[i][0]);
        float r = std::abs(audio_in[i][1]);
        in_pk = std::max(in_pk, std::max(l, r));
        in_sq += 0.5f * (l * l + r * r);
      }
      fx_telemetry_->in_peak_db.store(to_db(in_pk), std::memory_order_relaxed);
      fx_telemetry_->in_rms_db.store(to_db(std::sqrt(in_sq / static_cast<float>(num_samples))),
                                     std::memory_order_relaxed);
    }

    float out_pk = 0.0f;
    if (audio_out) {
      float out_sq = 0.0f;
      for (int i = 0; i < num_samples; ++i) {
        float l = std::abs(audio_out[i][0]);
        float r = std::abs(audio_out[i][1]);
        out_pk = std::max(out_pk, std::max(l, r));
        out_sq += 0.5f * (l * l + r * r);
      }
      fx_telemetry_->out_peak_db.store(to_db(out_pk), std::memory_order_relaxed);
      fx_telemetry_->out_rms_db.store(to_db(std::sqrt(out_sq / static_cast<float>(num_samples))),
                                      std::memory_order_relaxed);
    }

    uint32_t stut_step = 0u;
    if (stutter_mode_control_) {
      int m = static_cast<int>(std::lround(stutter_mode_control_->value()));
      if ((m >= 1 && m <= 5) || m == NovaStudioFxProcessor::kModeWarp8)
        stut_step = static_cast<uint32_t>(m);
      else if (m == NovaStudioFxProcessor::kModeBeatFlip) {
        stut_step = static_cast<uint32_t>(NovaStudioFxProcessor::kModeBeatFlip);
        if (nova_studio_fx_) {
          stut_step |= ((nova_studio_fx_->getBeatFlipStep() & 0x0Fu) << 8);
          stut_step |= ((nova_studio_fx_->getBeatFlipSlice() & 0x1Fu) << 12);
        }
      }
    }
    fx_telemetry_->active_stutter_step.store(stut_step, std::memory_order_relaxed);

    float clip_gr = (studio_ran && nova_studio_fx_) ? nova_studio_fx_->getLastSoftClipGrDb() : 0.0f;
    fx_telemetry_->soft_clip_gr_db.store(clip_gr, std::memory_order_relaxed);
  }

  void SoundEngine::clearPeakMeter() {
    if (peak_meter_)
      peak_meter_->hardReset();
    if (fx_telemetry_)
      fx_telemetry_->reset();
    if (data_->status_outputs.count("peak_meter"))
      data_->status_outputs["peak_meter"]->update();
    if (data_->status_outputs.count("peak_meter_memory"))
      data_->status_outputs["peak_meter_memory"]->update();
  }

  void SoundEngine::processWithInput(const poly_float* audio_in, int num_samples) {
    VITAL_ASSERT(num_samples <= output()->buffer_size);

    FloatVectorOperations::disableDenormalisedNumberSupport();
    // Step SoundEngine control-rate MonoModControls whenever any NOVA FX/Bus stage is active OR just released
    // (1-block release flush guarantees momentary hold release never leaves a MonoModControl stuck ON!).
    bool any_nova_ctrl_active = (modulation_processors_.size() > 0);
    if (!any_nova_ctrl_active) {
      for (int i = 0; i < kNumNovaAudioTriggers; ++i) {
        if (nova_audio_triggers_[i] && std::abs(nova_audio_triggers_[i]->value()) > 1e-4f) {
          any_nova_ctrl_active = true;
          break;
        }
      }
    }
    if (any_nova_ctrl_active || had_nova_ctrl_active_) {
      if (shouldUpdate())
        updateAllProcessors();
      for (Processor* processor : local_order_) {
        if (processor->enabled() && processor->isControlRate())
          processor->process(num_samples);
      }
    }
    had_nova_ctrl_active_ = any_nova_ctrl_active;

    // Auto-publish vocal_mid_env from NOVASynthFX whenever any vocal processing stage is active (O(1) cached ptrs!)
    if (nova_output_bus_) {
      bool vox_auto = (pitch_snap_control_ && pitch_snap_control_->value() > 0.05f) ||
                      (pitch_smooth_control_ && pitch_smooth_control_->value() > 0.05f) ||
                      (formant_shift_control_ && std::abs(formant_shift_control_->value()) > 0.25f) ||
                      (vocal_double_control_ && vocal_double_control_->value() > 0.05f) ||
                      (harmony_mix_control_ && harmony_mix_control_->value() > 0.05f) ||
                      (vocoder_mix_control_ && vocoder_mix_control_->value() > 0.05f);
      nova_output_bus_->setAutoVocalSource(vox_auto);
    }
    bool has_mods = (modulation_processors_.size() > 0);
    bool pitch_on = nova_pitch_ && nova_pitch_->isActive();
    bool neural_on = nova_neural_timbre_ && nova_neural_timbre_->isActive();
    bool fx_on = effect_chain_ && effect_chain_->hasAnyEffectOn();
    bool morph_on = nova_spectral_morph_ && nova_spectral_morph_->isActive();
    bool studio_on = nova_studio_fx_ && nova_studio_fx_->isActive();
    bool bus_on = nova_output_bus_ && nova_output_bus_->isActive();

    // Compute volume in dB (Vital volume scale: db = sqrt(val) - 80, unity = 6400.0 -> 0.0 dB)
    float vol_val = volume_control_ ? volume_control_->value() : 6400.0f;
    bool vol_unity = (std::abs(vol_val - 6400.0f) < 1.6f);
    float vol_db = vol_unity ? 0.0f : (std::sqrt(std::max(0.0f, vol_val)) - 80.0f);
    bool stereo_default = (!stereo_routing_control_ || std::abs(stereo_routing_control_->value() - 1.0f) < 1e-4f) &&
                          (!stereo_mode_control_ || stereo_mode_control_->value() < 0.5f);

    // Opt 5 — Zero-Copy Bit-Exact Dry Bypass (in live VST3 keep stutter ring pre-buffer warm for 0.0ms instant hold!)
    if (!has_mods && !pitch_on && !neural_on && !fx_on && !morph_on && !studio_on && !bus_on && stereo_default) {
      if (nova_spectral_morph_)
        nova_spectral_morph_->notifyBypassed();
#if !HEADLESS
      if (nova_studio_fx_)
        nova_studio_fx_->feedStutterRing(audio_in, num_samples);
#endif
      poly_float* out = output()->buffer;
      if (vol_unity) {
        if (out != audio_in)
          utils::copyBuffer(out, audio_in, num_samples);
      }
      else {
        float gain = (vol_db <= -79.9f) ? 0.0f : std::pow(10.0f, vol_db / 20.0f);
        poly_float g(gain);
        for (int i = 0; i < num_samples; ++i)
          out[i] = audio_in[i] * g;
      }
      if (status_updates_enabled_) {
        updateBlockTelemetry(audio_in, out, num_samples, false, false, false, false);
        if (peak_meter_)
          peak_meter_->process(num_samples);
        for (auto& status_source : data_->status_outputs)
          status_source.second->update();
      }
      return;
    }

    // Opt 2 — Native 1x Effect Passthrough unless Distortion + Oversampling > 0
    bool need_oversample = fx_on && effect_chain_->isDistortionOn() && (oversampling_->value() > 0.5f);
    if (!need_oversample && !has_mods && stereo_default) {
      if (active_fx_oversample_ != 1) {
        effect_chain_->setOversampleAmount(1);
        active_fx_oversample_ = 1;
      }
      const poly_float* cur = audio_in;
      if (pitch_on) {
        nova_pitch_->processWithInput(cur, num_samples);
        cur = nova_pitch_->output()->buffer;
      }
      if (neural_on) {
        nova_neural_timbre_->processWithInput(cur, num_samples);
        cur = nova_neural_timbre_->output()->buffer;
      }
      if (fx_on) {
        effect_chain_->processWithInput(cur, num_samples);
        cur = effect_chain_->output()->buffer;
      }
      poly_float* out = output()->buffer;
      if (!vol_unity) {
        float gain = (vol_db <= -79.9f) ? 0.0f : std::pow(10.0f, vol_db / 20.0f);
        poly_float g(gain);
        for (int i = 0; i < num_samples; ++i)
          out[i] = cur[i] * g;
        cur = out;
      }
      if (morph_on) {
        nova_spectral_morph_->processWithInput(cur, num_samples);
        cur = nova_spectral_morph_->output()->buffer;
      }
      else if (nova_spectral_morph_) {
        nova_spectral_morph_->notifyBypassed();
      }
      if (studio_on) {
        nova_studio_fx_->processWithInput(cur, num_samples);
        cur = nova_studio_fx_->output()->buffer;
      }
      else if (nova_studio_fx_) {
        nova_studio_fx_->feedStutterRing(cur, num_samples);
      }
      if (bus_on) {
        nova_output_bus_->processWithInput(cur, num_samples);
        cur = nova_output_bus_->output()->buffer;
      }
      poly_float lo(-2.1f);
      poly_float hi(2.1f);
      for (int i = 0; i < num_samples; ++i)
        out[i] = utils::clamp(cur[i], lo, hi);

      if (status_updates_enabled_) {
        updateBlockTelemetry(audio_in, out, num_samples, pitch_on, fx_on, studio_on, bus_on);
        if (peak_meter_) {
          peak_meter_->plug(output(), 0);
          peak_meter_->process(num_samples);
        }
        for (auto& status_source : data_->status_outputs)
          status_source.second->update();
      }
      return;
    }

    // Full modulated / oversampled FX graph path
    int desired_os = need_oversample ? (1 << static_cast<int>(oversampling_->value())) : 1;
    if (active_fx_oversample_ != desired_os)
      setOversamplingAmount(desired_os, getSampleRate());

    modulation_handler_->setLegato(legato_->value());
    nova_pitch_->processWithInput(audio_in, num_samples);
    const poly_float* post_pitch = nova_pitch_->output()->buffer;
    if (nova_neural_timbre_ && nova_neural_timbre_->isActive()) {
      nova_neural_timbre_->processWithInput(post_pitch, num_samples);
      post_pitch = nova_neural_timbre_->output()->buffer;
    }
    upsampler_->processWithInput(post_pitch, num_samples);
    ProcessorRouter::process(num_samples);

    if (status_updates_enabled_) {
      updateBlockTelemetry(audio_in, output()->buffer, num_samples, true, true, true, true);
      for (auto& status_source : data_->status_outputs)
        status_source.second->update();
    }
  }

  void SoundEngine::correctToTime(double seconds) {
    if (modulation_processors_.size() > 0)
      modulation_handler_->correctToTime(seconds);
    if (effect_chain_ && effect_chain_->hasAnyEffectOn())
      effect_chain_->correctToTime(seconds);
    if (nova_studio_fx_)
      nova_studio_fx_->setTimeSeconds(seconds);
    if (nova_output_bus_)
      nova_output_bus_->setTimeSeconds(seconds);
  }

  void SoundEngine::setTransport(double ppq_position, bool is_playing) noexcept {
    if (nova_studio_fx_)
      nova_studio_fx_->setTransport(ppq_position, is_playing);
    if (nova_output_bus_)
      nova_output_bus_->setTransport(ppq_position, is_playing);
  }

  void SoundEngine::allSoundsOff() {
    if (nova_pitch_)
      nova_pitch_->hardReset();
    if (nova_neural_timbre_)
      nova_neural_timbre_->hardReset();
    if (nova_spectral_morph_)
      nova_spectral_morph_->hardReset();
    if (nova_studio_fx_)
      nova_studio_fx_->hardReset();
    if (nova_output_bus_)
      nova_output_bus_->hardReset();
    effect_chain_->hardReset();
  }

  void SoundEngine::allNotesOff(int sample) {
    modulation_handler_->allNotesOff(sample);
  }

  void SoundEngine::allNotesOff(int sample, int channel) {
    modulation_handler_->allNotesOff(sample, channel);
  }

  void SoundEngine::allNotesOffRange(int sample, int from_channel, int to_channel) {
    modulation_handler_->allNotesOffRange(sample, from_channel, to_channel);
  }

  void SoundEngine::noteOn(int note, mono_float velocity, int sample, int channel) {
    modulation_handler_->noteOn(note, velocity, sample, channel);
  }

  void SoundEngine::noteOff(int note, mono_float lift, int sample, int channel) {
    modulation_handler_->noteOff(note, lift, sample, channel);
  }

  void SoundEngine::setModWheel(mono_float value, int channel) {
    modulation_handler_->setModWheel(value, channel);
  }

  void SoundEngine::setModWheelAllChannels(mono_float value) {
    modulation_handler_->setModWheelAllChannels(value);
  }
  
  void SoundEngine::setPitchWheel(mono_float value, int channel) {
    modulation_handler_->setPitchWheel(value, channel);
  }

  void SoundEngine::setZonedPitchWheel(mono_float value, int from_channel, int to_channel) {
    modulation_handler_->setZonedPitchWheel(value, from_channel, to_channel);
  }

  void SoundEngine::disableUnnecessaryModSources() {
    modulation_handler_->disableUnnecessaryModSources();
  }

  void SoundEngine::enableModSource(const std::string& source) {
    getModulationSource(source)->owner->enable(true);
  }

  void SoundEngine::disableModSource(const std::string& source) {
    modulation_handler_->disableModSource(source);
  }

  bool SoundEngine::isModSourceEnabled(const std::string& source) {
    return getModulationSource(source)->owner->enabled();
  }

  const StereoMemory* SoundEngine::getEqualizerMemory() {
    return effect_chain_->getEqualizerMemory();
  }

  void SoundEngine::setAftertouch(mono_float note, mono_float value, int sample, int channel) {
    modulation_handler_->setAftertouch(note, value, sample, channel);
  }

  void SoundEngine::setChannelAftertouch(int channel, mono_float value, int sample) {
    modulation_handler_->setChannelAftertouch(channel, value, sample);
  }

  void SoundEngine::setChannelRangeAftertouch(int from_channel, int to_channel, mono_float value, int sample) {
    modulation_handler_->setChannelRangeAftertouch(from_channel, to_channel, value, sample);
  }

  void SoundEngine::setChannelSlide(int channel, mono_float value, int sample) {
    modulation_handler_->setChannelSlide(channel, value, sample);
  }

  void SoundEngine::setChannelRangeSlide(int from_channel, int to_channel, mono_float value, int sample) {
    modulation_handler_->setChannelRangeSlide(from_channel, to_channel, value, sample);
  }

  void SoundEngine::setBpm(mono_float bpm) {
    mono_float bps = bpm / 60.0f;
    if (bps_->value() != bps)
      bps_->set(bps);
  }

  Wavetable* SoundEngine::getWavetable(int index) {
    return nullptr;
  }

  Sample* SoundEngine::getSample() {
    return nullptr;
  }

  LineGenerator* SoundEngine::getLfoSource(int index) {
    return modulation_handler_->getLfoSource(index);
  }

  void SoundEngine::sustainOn(int channel) {
    modulation_handler_->sustainOn(channel);
  }

  void SoundEngine::sustainOff(int sample, int channel) {
    modulation_handler_->sustainOff(sample, channel);
  }

  void SoundEngine::sostenutoOn(int channel) {
    modulation_handler_->sostenutoOn(channel);
  }

  void SoundEngine::sostenutoOff(int sample, int channel) {
    modulation_handler_->sostenutoOff(sample, channel);
  }

  void SoundEngine::sustainOnRange(int from_channel, int to_channel) {
    modulation_handler_->sustainOnRange(from_channel, to_channel);
  }

  void SoundEngine::sustainOffRange(int sample, int from_channel, int to_channel) {
    modulation_handler_->sustainOffRange(sample, from_channel, to_channel);
  }

  void SoundEngine::sostenutoOnRange(int from_channel, int to_channel) {
    modulation_handler_->sostenutoOnRange(from_channel, to_channel);
  }

  void SoundEngine::sostenutoOffRange(int sample, int from_channel, int to_channel) {
    modulation_handler_->sostenutoOffRange(sample, from_channel, to_channel);
  }
} // namespace vital
