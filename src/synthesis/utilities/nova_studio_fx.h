/* NOVA Synth v2.1 Flagship Studio FX Processor (GPLv3)
 *
 * Post-ReorderableEffectChain, Pre-NovaOutputBus zero-allocation DSP chain:
 *   1. Octave Shimmer Tank (nova_shimmer_mix: 0..1) — 4-line stereo Hadamard FDN
 *      with +12 st dual-Hann pitch loop, 220 Hz HPF + 8 kHz LPF damping, ducked by nova_fx_duck
 *   2. Tempo-Synced Granular Cloud (nova_granular_mix: 0..1) — 6-grain overlapping
 *      1/8..1/16 Hann cloud, 35% reverse grains, ±7 ct drift, ducked by nova_fx_duck
 *   3. Beat-Synced Stutter / Reverse / Tape-Stop / 16-Step Beat Flip / 1/8 Time-Warp
 *      (nova_stutter_mode: 0..7, nova_stutter_mix: 0..1)
 *      0=OFF (0-CPU), 1=1/16 WARP, 2=1/32 ROLL, 3=ACCEL ROLL 1/8->1/32, 4=REVERSE 1/2-BEAT,
 *      5=TAPE STOP 1/2-BAR, 6=BEAT FLIP (lazy 1/2/4-bar rolling ring, deterministic notch
 *      slice permutation, asymmetric pocket swing, step gate & dual-readhead 4ms crossfade),
 *      7=1/8 WARP (immutable hold-stack frozen-slice repeat with seamless 1/8<->1/16<->1/32
 *      speed switching, 4ms dual-readhead crossfade, and Dream Relic pop polish)
 *   4. Tape Drift & Warmth (nova_tape_warmth: 0..1) — gain-comp tanh + 0.55/5.8 Hz wow/flutter <=0.30ms
 *      (runs pre-NovaOutputBus so sub_mono keeps <120 Hz phase >= 0.995!)
 *   5. Sibilance-Safe Air Exciter (nova_air_exciter: 0..1) — >7.5 kHz exciter guarded vs 5.5-8.5 kHz sibilance
 *   6. 2x Oversampled -0.30 dBFS Soft Clipper (nova_soft_clip: 0..1) — ceiling locked at 0.96605f
 *
 * 100% zero-CPU & zero-heap bypass when all stages are off (backward-compatible with all existing patches!).
 */

#pragma once

#include "processor.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace vital {

  class NovaStudioFxProcessor : public Processor {
    public:
      enum {
        kAudio,
        kBeatsPerSecond,
        kFxDuck,
        kStutterMode,
        kStutterMix,
        kShimmerMix,
        kGranularMix,
        kTapeWarmth,
        kAirExciter,
        kSoftClip,
        kFlipBars,
        kFlipRandom,
        kFlipSwing,
        kFlipChoke,
        kFlipMask,
        kNumInputs
      };

      static constexpr int kMaxStutterMode = 7;
      static constexpr int kModeBeatFlip = 6;
      static constexpr int kModeWarp8 = 7;
      static constexpr bool isFreezeWarpMode(int mode) noexcept {
        return mode == 1 || mode == 2 || mode == kModeWarp8;
      }

      // Deterministic 0-allocation slice permutation for 16-step Beat Flip (shared by DSP and UI).
      // active_mask bit i = step i engaged (0..15). random01 in [0,1] maps each integer notch 0..100
      // to a repeatable permutation over engaged steps (or -1 for muted steps).
      static std::array<int, 16> computeBeatFlipMap(uint16_t active_mask, float random01) noexcept;

      NovaStudioFxProcessor();
      NovaStudioFxProcessor(const NovaStudioFxProcessor& other);
      virtual ~NovaStudioFxProcessor() = default;

      virtual Processor* clone() const override { return new NovaStudioFxProcessor(*this); }
      void process(int num_samples) override;
      void processWithInput(const poly_float* audio_in, int num_samples);
      void feedStutterRing(const poly_float* audio_in, int num_samples);
      bool isActive() const;
      bool hasTailActive() const;
      void notifyNoteOn() { note_on_pending_.store(true, std::memory_order_release); }
      void notifyWakeFromIdle() { wake_reset_pending_.store(true, std::memory_order_release); }
      void hardReset() override;
      void setTimeSeconds(double seconds) { current_time_seconds_ = seconds; }
      void setTransport(double ppq_position, bool is_playing) noexcept {
        if (transport_valid_ && transport_playing_ && !is_playing)
          transport_stop_pending_ = true;
        transport_ppq_ = ppq_position;
        transport_playing_ = is_playing;
        transport_valid_ = true;
      }

      // Lock-free Beat Flip telemetry for FX Console playhead & slice display
      uint32_t getBeatFlipStep() const noexcept { return flip_active_step_.load(std::memory_order_relaxed); }
      uint32_t getBeatFlipSlice() const noexcept { return flip_active_slice_.load(std::memory_order_relaxed); }
      bool isFlipBufferAllocated() const noexcept { return !flip_ring_l_.empty(); }

    private:
      static constexpr int kRingSize = 131072; // ~2.73s @ 48kHz, power-of-2 mask
      static constexpr int kRingMask = kRingSize - 1;
      static constexpr int kFreezeSize = 48000; // 1.0s immutable stereo freeze buffer (1/8 beat down to 30 BPM)
      static constexpr int kFdnMaxLen = 8192;
      static constexpr int kFdnMask = kFdnMaxLen - 1;
      static constexpr int kShimShiftSize = 4096;
      static constexpr int kShimShiftMask = kShimShiftSize - 1;
      static constexpr int kTapeBufSize = 256;
      static constexpr int kTapeBufMask = kTapeBufSize - 1;
      static constexpr int kNumCloudGrains = 6;

      struct BiquadSt {
        double z1 = 0.0, z2 = 0.0;
        void reset() { z1 = z2 = 0.0; }
      };

      struct BiquadCf {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        void setHighPass(double freq_hz, double sr, double q = 0.7071067811865476);
        void setBandPass(double freq_hz, double sr, double q = 1.4);
        void setPeakingBell(double freq_hz, double sr, double gain_db, double q = 0.9);
        inline double process(double x, BiquadSt& s) const {
          double y = b0 * x + s.z1;
          s.z1 = b1 * x - a1 * y + s.z2;
          s.z2 = b2 * x - a2 * y;
          return y;
        }
      };

      struct CloudGrain {
        bool active = false;
        double read_pos = 0.0;
        double rate = 1.0;
        double age = 0.0;
        double inv_len = 1.0 / 2048.0;
        float pan_l = 0.707f;
        float pan_r = 0.707f;
      };

      struct FlipVoice {
        int64_t anchor = 0;
        int64_t elapsed = 0;
        int64_t length = 0;
        bool muted = true;
        bool dry_passthrough = true;
      };

      void updateSrCoeffs(double sr);
      void ensureFlipRing(double sr);
      uint32_t nextRand();

      double current_time_seconds_;
      double transport_ppq_ = 0.0;
      bool transport_playing_ = false;
      bool transport_valid_ = false;
      bool transport_stop_pending_ = false;
      bool stut_stop_suppressed_ = false;
      double last_sr_;

      // Shared dry-vocal tail ducking envelope (12ms atk / 220ms bloom rel)
      double dry_env_;
      double tail_duck_smooth_;

      // Engine 3a: 4-line Stereo Hadamard FDN + Dual-Hann +12 st Shimmer Pitch Loop
      std::array<std::array<float, kFdnMaxLen>, 4> fdn_buf_{};
      int fdn_write_[4] = {};
      int fdn_lens_[4] = { 1399, 1777, 2063, 2543 };
      double fdn_hp_z_[4] = {};
      double fdn_lp_z_[4] = {};
      std::array<float, kShimShiftSize> shim_ring_l_{};
      std::array<float, kShimShiftSize> shim_ring_r_{};
      int shim_write_ = 0;
      double shim_phase_ = 0.0;

      // Engine 3b: Tempo-Synced 6-Grain Overlapping Hann Granular Cloud
      std::array<float, kRingSize> gran_ring_l_{};
      std::array<float, kRingSize> gran_ring_r_{};
      int64_t gran_write_ = 0;
      double gran_spawn_accum_ = 0.0;
      std::array<CloudGrain, kNumCloudGrains> gran_grains_{};
      double gran_hp_l_ = 0.0, gran_hp_r_ = 0.0;
      double gran_lp_l_ = 0.0, gran_lp_r_ = 0.0;
      uint32_t rng_state_ = 0x5EED1234u;

      // Engine 2: Beat-Synced Stutter / Reverse / Tape-Stop
      std::array<float, kRingSize> stut_ring_l_{};
      std::array<float, kRingSize> stut_ring_r_{};
      int64_t stut_write_ = 0;
      int last_stut_mode_ = 0;
      int64_t stut_slice_start_ = 0;
      double stut_slice_len_ = 6000.0;
      double stut_pos_ = 0.0;
      double stut_cycle_pos_ = 0.0;
      double tape_stop_phase_ = 0.0;
      double tape_stop_lp_l_ = 0.0;
      double tape_stop_lp_r_ = 0.0;
      std::atomic<bool> note_on_pending_{false};
      std::atomic<bool> wake_reset_pending_{false};
      std::atomic<bool> stut_tail_active_{false};
      int64_t stut_quiet_samples_ = 48000;
      double stut_gate_gain_ = 1.0;
      int64_t stut_phrase_samples_ = 0;
      int64_t stut_ring_filled_ = 0;
      int stut_off_fade_rem_ = 0;
      int stut_off_fade_len_ = 120;
      double stut_last_l_ = 0.0;
      double stut_last_r_ = 0.0;
      int stut_swing_parity_ = 0;

      // Engine 2a: Immutable Hold-Stack Frozen-Slice Time-Warp Buffer (modes 1=1/16, 2=1/32, 7=1/8)
      std::array<float, kFreezeSize> stut_freeze_l_{};
      std::array<float, kFreezeSize> stut_freeze_r_{};
      int64_t stut_freeze_len_ = 0;
      int64_t stut_freeze_cap_pos_ = 0;
      bool stut_freeze_valid_ = false;
      bool stut_freeze_capturing_ = false;
      double stut_prev_pos_ = 0.0;
      double stut_prev_active_len_ = 6000.0;
      int stut_xfade_rem_ = 0;
      int stut_xfade_len_ = 192;
      BiquadCf stut_hpf_cf_;
      BiquadSt stut_hpf_l_, stut_hpf_r_;
      BiquadCf stut_pres_cf_;
      BiquadSt stut_pres_l_, stut_pres_r_;
      BiquadCf stut_air_hp_cf_;
      BiquadSt stut_air_hp_l_, stut_air_hp_r_;
      BiquadCf stut_sib_cf_;
      BiquadSt stut_sib_st_;
      double stut_sib_env_ = 0.0;

      // Engine 2b: 16-Step Rolling-Buffer Beat Flip (lazy-allocated only in mode 6!)
      std::vector<float> flip_ring_l_;
      std::vector<float> flip_ring_r_;
      int64_t flip_write_ = 0;
      int64_t flip_total_written_ = 0;
      double flip_ring_sr_ = 0.0;
      double flip_free_beat_ = 0.0;
      double flip_last_beat_ = -1.0;
      int flip_last_step_ = -1;
      FlipVoice flip_cur_{};
      FlipVoice flip_prev_{};
      int flip_xfade_rem_ = 0;
      uint16_t flip_cached_mask_ = 0xFFFFu;
      int flip_cached_notch_ = -1;
      std::array<int, 16> flip_map_cache_{{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }};
      std::atomic<uint32_t> flip_active_step_{0u};
      std::atomic<uint32_t> flip_active_slice_{0u};

      // Engine 4a: Tape Drift & Warmth
      std::array<float, kTapeBufSize> tape_buf_l_{};
      std::array<float, kTapeBufSize> tape_buf_r_{};
      int tape_write_ = 0;
      double wow_phase_ = 0.0;
      double flutter_phase_ = 0.37;
      double tape_lp_l_ = 0.0;
      double tape_lp_r_ = 0.0;

      // Engine 4b: Sibilance-Safe Air Exciter
      BiquadCf air_hp_cf_;
      BiquadSt air_hp_l_, air_hp_r_;
      BiquadCf air_sib_cf_;
      BiquadSt air_sib_st_;
      double air_sib_env_ = 0.0;

      // Engine 4c: 2x Oversampled Soft Clipper previous sample state
      float clip_prev_l_ = 0.0f;
      float clip_prev_r_ = 0.0f;

      JUCE_LEAK_DETECTOR(NovaStudioFxProcessor)
  };

} // namespace vital
