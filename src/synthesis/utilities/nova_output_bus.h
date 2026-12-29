/* NOVA Synth Producer Output Bus (GPLv3)
 *
 * Zero-latency built-in producer output bus embedded at the end of SoundEngine:
 *   1. 2-pole Butterworth Pocket HPF (nova_pocket_hpf_hz: 0..500 Hz)
 *   2. 4th-order M/S Sub-Mono Crossover (nova_sub_mono_hz: 0..300 Hz)
 *   3. Dynamic <150 Hz Low-Shelf Kick Sidechain (nova_sc_low_db: 0..12 dB,
 *      4ms atk / 110ms rel, driven by Bus 1 "Kick / Rhythm" or 128B SHM fallback,
 *      leaving bass growl/mids/air untouched!)
 *   4. 3-Band Dynamic Spectral Mid-Only Vocal Pocket (nova_vocal_pocket_db: 0..6 dB
 *      @ 420 Hz body, 1950 Hz presence, 6200 Hz consonant clarity, 8ms atk / 110ms rel,
 *      driven by Bus 2 "Vocal / Lead" or 128B SHM fallback; Side channel 100% untouched!)
 *   5. Click-free DAW-PPQ or Syncopated Kick-Triggered Sidechain Pump
 *      (nova_pump_depth: 0..1, nova_pump_rate: 0=1/4, 1=1/2, 2=1/1, 3=1/8, 4=KICK)
 *   6. Smooth Output Trim (nova_output_trim_db: -24..+12 dB)
 *   7. Lock-free 128B /dev/shm/nova-sidechain-bus Publisher/Receiver
 *      (nova_bus_role: 0=Auto/Receiver, 1=Vocal Pocket Source, 2=Kick Trigger Source)
 */

#pragma once

#include "processor.h"
#include <cstdint>

namespace vital {

  struct NovaFxTelemetry;

  class NovaOutputBus : public Processor {
    public:
      enum {
        kAudio,
        kSubMonoHz,
        kPocketHpfHz,
        kPumpDepth,
        kPumpRate,
        kOutputTrimDb,
        kBeatsPerSecond,
        kVocalPocketDb,
        kBusRole,
        kScLowDb,
        kNumInputs
      };

      NovaOutputBus();
      virtual ~NovaOutputBus() = default;

      virtual Processor* clone() const override { return new NovaOutputBus(*this); }
      void process(int num_samples) override;
      void processWithInput(const poly_float* audio_in, int num_samples);
      bool isActive() const;
      void hardReset() override;
      void setTimeSeconds(double seconds) { current_time_seconds_ = seconds; }
      void setAutoVocalSource(bool enabled) { auto_vocal_source_ = enabled; }
      void setTelemetry(NovaFxTelemetry* telemetry) noexcept { telemetry_ = telemetry; }

      // Direct sidechain feeders (used by VST3 Aux Bus 1/2 in live mode AND headless --kick-audio/--vocal-audio)
      void setOfflineSidechainMode(bool enabled);
      void feedDirectKickBlock(const float* mono_kick, int num_samples, double sample_rate);
      void feedDirectVocalBlock(const float* mono_vocal, int num_samples, double sample_rate);
      void clearDirectKickActive() { direct_kick_active_ = false; direct_kick_trigger_offset_ = -1; }
      void clearDirectVocalActive() { direct_vocal_active_ = false; }

      // Backwards-compatible aliases for offline headless CLI
      void feedOfflineKickBlock(const float* mono_kick, int num_samples, double sample_rate) {
        offline_sidechain_mode_ = true;
        feedDirectKickBlock(mono_kick, num_samples, sample_rate);
      }
      void feedOfflineVocalBlock(const float* mono_vocal, int num_samples, double sample_rate) {
        offline_sidechain_mode_ = true;
        feedDirectVocalBlock(mono_vocal, num_samples, sample_rate);
      }

    private:
      struct BiquadState {
        double z1 = 0.0;
        double z2 = 0.0;
        void reset() { z1 = 0.0; z2 = 0.0; }
      };

      struct BiquadCoeffs {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0;
        double a1 = 0.0, a2 = 0.0;
        void setHighPass(double freq_hz, double sample_rate, double q = 0.7071067811865476);
        void setLowPass(double freq_hz, double sample_rate, double q = 0.7071067811865476);
        void setBandPass(double freq_hz, double sample_rate, double q = 0.85);
        void setPeakingEq(double freq_hz, double sample_rate, double q, double gain_db);
        void setLowShelf(double freq_hz, double sample_rate, double slope, double gain_db);
        inline double process(double x, BiquadState& s) const {
          double y = b0 * x + s.z1;
          s.z1 = b1 * x - a1 * y + s.z2;
          s.z2 = b2 * x - a2 * y;
          return y;
        }
      };

      struct KickDetector {
        BiquadCoeffs lp_coeffs;
        BiquadState lp_state;
        double fast_env = 0.0;
        double slow_env = 0.0;
        double prev_fast = 0.0;
        int refractory = 0;
        double last_sr = 0.0;

        void reset() {
          lp_state.reset();
          fast_env = slow_env = prev_fast = 0.0;
          refractory = 0;
        }
        void analyze(const float* mono_in, const poly_float* stereo_in, int num_samples,
                     double sample_rate, int& out_trigger_offset, float& out_sub_env);
      };

      struct Vocal3BandDetector {
        BiquadCoeffs bp_lowmid, bp_pres, bp_air;
        BiquadState st_lowmid, st_pres, st_air;
        double env_lowmid = 0.0;
        double env_pres = 0.0;
        double env_air = 0.0;
        double last_sr = 0.0;

        void reset() {
          st_lowmid.reset();
          st_pres.reset();
          st_air.reset();
          env_lowmid = env_pres = env_air = 0.0;
        }
        void analyze(const float* mono_in, const poly_float* stereo_in, int num_samples,
                     double sample_rate, float& out_lowmid, float& out_pres, float& out_air);
      };

      void updateFilters(double sample_rate, double pocket_hz, double sub_mono_hz);

      double current_time_seconds_;
      double last_sample_rate_;
      double last_pocket_hz_;
      double last_sub_mono_hz_;
      double last_sc_low_db_;
      double last_vox_cut_db_[3];

      BiquadCoeffs pocket_coeffs_;
      BiquadState pocket_state_l_;
      BiquadState pocket_state_r_;

      BiquadCoeffs sub_side_coeffs_;
      BiquadState sub_side_stage1_;
      BiquadState sub_side_stage2_;

      // Low-Band (<150 Hz) Dynamic Kick Sidechain Low-Shelf
      BiquadCoeffs sc_low_coeffs_;
      BiquadState sc_low_state_l_;
      BiquadState sc_low_state_r_;
      double sc_low_env_;
      bool sc_low_duck_active_;
      double sc_low_elapsed_sec_;
      double sc_low_start_env_;
      uint32_t last_sc_low_kick_seq_;

      // 3-Band Mid-Only Dynamic Spectral Vocal Pocket (420 Hz, 1950 Hz, 6200 Hz)
      BiquadCoeffs vox_pocket_coeffs_[3];
      BiquadState vox_pocket_mid_state_[3];
      double vox_pocket_env_[3];

      // Separate detectors for self-publishing (SHM) vs external sidechain (Bus 1/2 or headless)
      KickDetector pub_kick_det_;
      Vocal3BandDetector pub_vox_det_;
      KickDetector ext_kick_det_;
      Vocal3BandDetector ext_vox_det_;

      // Full-band KICK pump state
      uint32_t last_kick_seq_;
      bool kick_duck_active_;
      double kick_duck_elapsed_sec_;
      double kick_start_gain_;

      double pump_gain_smooth_;
      double trim_gain_smooth_;
      bool auto_vocal_source_;

      // Direct external sidechain state (Bus 1/2 in VST3 OR --kick-audio/--vocal-audio in headless)
      bool offline_sidechain_mode_;
      bool direct_kick_active_;
      int direct_kick_trigger_offset_;
      float direct_kick_sub_env_;
      bool direct_vocal_active_;
      float direct_vox_env_[3];
      NovaFxTelemetry* telemetry_ = nullptr;

      JUCE_LEAK_DETECTOR(NovaOutputBus)
  };

} // namespace vital
