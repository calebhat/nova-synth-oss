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

#pragma once

#include "circular_queue.h"
#include "synth_module.h"
#include "note_handler.h"
#include "tuning.h"

class LineGenerator;

namespace vital {
  class PeakMeter;
  struct NovaFxTelemetry;
  class NovaOutputBus;
  class NovaPitchProcessor;
  class NovaNeuralTimbreProcessor;
  class NovaSpectralMorphProcessor;
  class NovaStudioFxProcessor;
  class ReorderableEffectChain;
  class EffectsModulationHandler;
  class Sample;
  class StereoMemory;
  class SynthLfo;
  class Upsampler;
  class Value;
  class ValueSwitch;
  class Wavetable;

  class SoundEngine : public SynthModule, public NoteHandler {
    public:
      static constexpr int kDefaultOversamplingAmount = 1;
      static constexpr int kDefaultSampleRate = 44100;

      SoundEngine();
      virtual ~SoundEngine();

      void init() override;
      void processWithInput(const poly_float* audio_in, int num_samples) override;
      void processHybridWithInput(const poly_float* audio_in, int num_samples) { processWithInput(audio_in, num_samples); }
      void correctToTime(double seconds) override;
      void setStatusUpdatesEnabled(bool enabled);
      void setFxTelemetry(NovaFxTelemetry* telemetry) noexcept;
      bool hasTailEffectsActive() const;
      void notifyWakeFromIdle();
      void clearPeakMeter();

      int getNumPressedNotes();
      void connectModulation(const modulation_change& change);
      void disconnectModulation(const modulation_change& change);
      int getNumActiveVoices();
      ModulationConnectionBank& getModulationBank();
      mono_float getLastActiveNote() const;

      void setTuning(const Tuning* tuning);
      void setOversamplingAmount(int oversampling_amount, int sample_rate);

      void allSoundsOff() override;
      void allNotesOff(int sample) override;
      void allNotesOff(int sample, int channel) override;
      void allNotesOffRange(int sample, int from_channel, int to_channel);

      void noteOn(int note, mono_float velocity, int sample, int channel) override;
      void noteOff(int note, mono_float lift, int sample, int channel) override;
      void setModWheel(mono_float value, int channel);
      void setModWheelAllChannels(mono_float value);
      void setPitchWheel(mono_float value, int channel);
      void setZonedPitchWheel(mono_float value, int from_channel, int to_channel);
      void disableUnnecessaryModSources();
      void enableModSource(const std::string& source);
      void disableModSource(const std::string& source);
      bool isModSourceEnabled(const std::string& source);
      const StereoMemory* getEqualizerMemory();

      void setBpm(mono_float bpm);
      void setTransport(double ppq_position, bool is_playing) noexcept;
      void setAftertouch(mono_float note, mono_float value, int sample, int channel);
      void setChannelAftertouch(int channel, mono_float value, int sample);
      void setChannelRangeAftertouch(int from_channel, int to_channel, mono_float value, int sample);
      void setChannelSlide(int channel, mono_float value, int sample);
      void setChannelRangeSlide(int from_channel, int to_channel, mono_float value, int sample);
      Wavetable* getWavetable(int index);
      Sample* getSample();
      LineGenerator* getLfoSource(int index);

      void sustainOn(int channel);
      void sustainOff(int sample, int channel);
      void sostenutoOn(int channel);
      void sostenutoOff(int sample, int channel);

      void sustainOnRange(int from_channel, int to_channel);
      void sustainOffRange(int sample, int from_channel, int to_channel);
      void sostenutoOnRange(int from_channel, int to_channel);
      void sostenutoOffRange(int sample, int from_channel, int to_channel);
      force_inline int getOversamplingAmount() const { return last_oversampling_amount_; }
      force_inline NovaOutputBus* getNovaOutputBus() { return nova_output_bus_; }
      force_inline NovaPitchProcessor* getNovaPitchProcessor() { return nova_pitch_; }
      force_inline NovaNeuralTimbreProcessor* getNovaNeuralTimbre() { return nova_neural_timbre_; }
      force_inline NovaSpectralMorphProcessor* getNovaSpectralMorph() { return nova_spectral_morph_; }

      void checkOversampling();

    private:
      void syncTelemetryRouting() noexcept;
      void updateBlockTelemetry(const poly_float* audio_in, const poly_float* audio_out, int num_samples,
                                bool pitch_ran, bool fx_ran, bool studio_ran, bool bus_ran) noexcept;

      EffectsModulationHandler* modulation_handler_;
      NovaPitchProcessor* nova_pitch_;
      NovaNeuralTimbreProcessor* nova_neural_timbre_;
      Upsampler* upsampler_;
      ReorderableEffectChain* effect_chain_;
      NovaSpectralMorphProcessor* nova_spectral_morph_;
      NovaStudioFxProcessor* nova_studio_fx_;
      NovaOutputBus* nova_output_bus_;
      Value* volume_control_;
      Value* stereo_routing_control_;
      Value* stereo_mode_control_;
      Value* pitch_snap_control_;
      Value* pitch_smooth_control_;
      Value* formant_shift_control_;
      Value* vocal_double_control_;
      Value* harmony_mix_control_;
      Value* vocoder_mix_control_;
      Value* stutter_mode_control_;
      Value* soft_clip_control_;
      NovaFxTelemetry* fx_telemetry_;
      bool status_updates_enabled_;
      int active_fx_oversample_;
      bool had_nova_ctrl_active_ = false;
      static constexpr int kNumNovaAudioTriggers = 24;
      Value* nova_audio_triggers_[kNumNovaAudioTriggers] = {};

      int last_oversampling_amount_;
      int last_sample_rate_;
      Value* oversampling_;
      Value* bps_;
      Value* legato_;
      PeakMeter* peak_meter_;

      CircularQueue<Processor*> modulation_processors_;

      JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SoundEngine)
  };
} // namespace vital

