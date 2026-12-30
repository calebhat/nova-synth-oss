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

#include "synth_module.h"
#include "synth_constants.h"

#include <vector>

namespace vital {

  struct NovaFxTelemetry;
  class StereoMemory;

  class ReorderableEffectChain : public SynthModule {
    public:
      enum {
        kAudio,
        kOrder,
        kNumInputs
      };

      ReorderableEffectChain(const Output* beats_per_second, const Output* keytrack);

      virtual void process(int num_samples) override;
      virtual void hardReset() override;
      virtual void processWithInput(const poly_float* audio_in, int num_samples) override;
      virtual Processor* clone() const override { return new ReorderableEffectChain(*this); }

      virtual void correctToTime(double seconds) override;

      SynthModule* getEffect(constants::Effect effect) { return effects_[effect]; }
      const StereoMemory* getEqualizerMemory() { return equalizer_memory_; }
      bool hasAnyEffectOn() const;
      bool hasTailEffectOn() const;
      bool isDistortionOn() const;
      float getLastGrDb() const noexcept;
      void setTelemetry(NovaFxTelemetry* telemetry) noexcept { telemetry_ = telemetry; }

    protected:
      struct DynBiquadState {
        double z1 = 0.0;
        double z2 = 0.0;
        void reset() { z1 = 0.0; z2 = 0.0; }
      };

      struct DynBiquadCoeffs {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0;
        double a1 = 0.0, a2 = 0.0;
        void setBandPass(double freq_hz, double sr, double q);
        void setHighPass(double freq_hz, double sr, double q);
        void setLowPass(double freq_hz, double sr, double q);
        void setPeakingEq(double freq_hz, double sr, double q, double gain_db);
        inline double process(double x, DynBiquadState& s) const {
          double y = b0 * x + s.z1;
          s.z1 = b1 * x - a1 * y + s.z2;
          s.z2 = b2 * x - a2 * y;
          return y;
        }
      };

      struct DynSvfState {
        double ic1 = 0.0;
        double ic2 = 0.0;
        void reset() { ic1 = 0.0; ic2 = 0.0; }
      };

      struct DynSvfCoeffs {
        double k = 1.0;
        double a1 = 0.0, a2 = 0.0, a3 = 0.0;
        void set(double freq_hz, double sr, double q);
        inline double tickBandPass(double x, DynSvfState& s) const {
          double v3 = x - s.ic2;
          double v1 = a1 * s.ic1 + a2 * v3;
          double v2 = s.ic2 + a2 * s.ic1 + a3 * v3;
          s.ic1 = 2.0 * v1 - s.ic1;
          s.ic2 = 2.0 * v2 - s.ic2;
          return k * v1;
        }
      };

      SynthModule* createEffectModule(int index);
      void processPreFxVocalDynamics(const poly_float* audio_in, poly_float* audio_out, int num_samples,
                                     double mud_db, double deess_db, double expander_thresh_db);

      const StereoMemory* equalizer_memory_;
      const Output* beats_per_second_;
      const Output* keytrack_;
      SynthModule* effects_[constants::kNumEffects];
      Value* effects_on_[constants::kNumEffects];
      Value* dyn_mud_db_;
      Value* dyn_deess_db_;
      Value* dyn_expander_thresh_db_;
      Value* fx_duck_;
      int effect_order_[constants::kNumEffects];
      float last_order_;

      // Pre-FX Soft Noise Expander (150-4000 Hz voice-band sidechain, 2.5:1 soft-knee, 3ms/110ms, max -18 dB)
      // + Dynamic Vocal Mud (240 Hz Q=1.0), De-Esser (6500 Hz Q=1.2) & Self-Ducking FX Tails
      double dyn_last_sr_;
      DynBiquadCoeffs exp_hp_coeffs_, exp_lp_coeffs_;
      DynBiquadState exp_hp_state_, exp_lp_state_;
      double exp_rms_sq_, exp_gr_db_, last_exp_gr_db_;
      DynBiquadCoeffs mud_det_coeffs_, sib_det_coeffs_, vowel_lp_coeffs_;
      DynBiquadState mud_det_state_, sib_det_state_, vowel_lp_state_;
      DynSvfCoeffs mud_svf_coeffs_, deess_svf_coeffs_;
      DynSvfState mud_svf_l_, mud_svf_r_, deess_svf_l_, deess_svf_r_;
      double mud_env_, broadband_env_, sib_env_, vowel_env_;
      double mud_gain_env_, deess_gain_env_;
      double last_mud_cut_db_, last_deess_cut_db_;

      double dry_vocal_env_;
      double fx_duck_gain_smooth_;
      std::vector<poly_float> dyn_scratch_;
      NovaFxTelemetry* telemetry_ = nullptr;

      JUCE_LEAK_DETECTOR(ReorderableEffectChain)
  };
} // namespace vital
