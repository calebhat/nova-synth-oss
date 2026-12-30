/* NOVA Synth v2.5 Flagship Studio FX Processor (GPLv3)
 *
 * Post-ReorderableEffectChain, Pre-NovaOutputBus zero-allocation DSP chain:
 *   1. Octave Shimmer Tank (nova_shimmer_mix: 0..1) — 4-line modulated stereo Hadamard FDN
 *      (kFdnMaxLen=16384 safe to 192 kHz) with quadrature +12 st dual-Hann pitch loop,
 *      2-stage allpass diffusion, 220 Hz HPF + 8 kHz LPF damping, ducked by nova_fx_duck
 *   2. Tempo-Synced Granular Halo (nova_granular_mix: 0..1) — 8-grain overlapping
 *      1/8..1/16 Hann cloud, 35% reverse grains, ~20% +12 st octave halo, independent stereo pan
 *   3. Beat-Synced Stutter / Reverse / Tape-Stop / 16-Step Beat Flip / 1/8 Time-Warp
 *      (nova_stutter_mode: 0..7, nova_stutter_mix: 0..1, nova_stutter_clean: 0..1)
 *      0=OFF (0-CPU), 1=1/16 WARP, 2=1/32 ROLL, 3=ACCEL ROLL 1/8->1/32, 4=REVERSE 1/2-BEAT,
 *      5=TAPE STOP 1/2-BAR, 6=BEAT FLIP (off-RT prepared 1/2/4-bar rolling ring, deterministic notch
 *      slice permutation, asymmetric pocket swing, step gate & dual-readhead 4ms crossfade),
 *      7=1/8 WARP (immutable hold-stack frozen-slice repeat with seamless 1/8<->1/16<->1/32
 *      speed switching, 4ms dual-readhead crossfade, and Dream Relic / Clean stereo blend)
 *   4. Tape Drift & Warmth (nova_tape_warmth: 0..1) — unity-RMS even+odd tape saturation,
 *      10 Hz DC block, 4-point Hermite cubic 0.55/5.8 Hz wow/flutter <=0.30ms
 *      (runs pre-NovaOutputBus so sub_mono keeps <120 Hz phase >= 0.995!)
 *   5. Sibilance-Safe In-Band Air Exciter (nova_air_exciter: 0..1) — 3.5-10 kHz 2nd-harmonic
 *      generator -> 7.5 kHz HPF + clean air sheen, zero Nyquist aliasing, guarded vs 5.5-8.5 kHz
 *   6. True 2x Polyphase Allpass Halfband IIR -0.30 dBFS Soft Clipper (nova_soft_clip: 0..1) —
 *      0.00 dB passband flatness to 21 kHz, >85 dB image rejection, exact 0.96605f ceiling + real GR
 *
 * 100% zero-CPU & zero-heap bypass when all stages are off (backward-compatible with all existing patches!).
 */

#pragma once

#include "nova_fx_telemetry.h"
#include "processor.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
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
        kStutterClean,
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
      void setSampleRate(int sample_rate) override;
      void ensureShimmerBuffers();
      void ensureGranularBuffers();
      void ensureStutterRing();
      void ensureFreezeBuffers();
      void ensureFlipRingPublic(double sr) { ensureFlipRing(sr); }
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
      void setTelemetry(NovaFxTelemetry* telemetry) noexcept { telemetry_ = telemetry; }

      // Lock-free telemetry getters for FX Console & SoundEngine
      uint32_t getBeatFlipStep() const noexcept { return flip_active_step_.load(std::memory_order_relaxed); }
      uint32_t getBeatFlipSlice() const noexcept { return flip_active_slice_.load(std::memory_order_relaxed); }
      float getLastSoftClipGrDb() const noexcept { return last_soft_clip_gr_db_.load(std::memory_order_relaxed); }
      bool isFlipBufferAllocated() const noexcept { return !flip_ring_l_.empty(); }

    private:
      static constexpr int kRingSize = 131072; // ~2.73s @ 48kHz, power-of-2 mask
      static constexpr int kRingMask = kRingSize - 1;
      static constexpr int kFreezeSize = 48000; // 1.0s immutable stereo freeze buffer (1/8 beat down to 30 BPM)
      static constexpr int kFdnMaxLen = 16384; // Distinct prime FDN lengths up to 192 kHz
      static constexpr int kFdnMask = kFdnMaxLen - 1;
      static constexpr int kDiffBufSize = 1024;
      static constexpr int kDiffMask = kDiffBufSize - 1;
      static constexpr int kShimShiftSize = 4096;
      static constexpr int kShimShiftMask = kShimShiftSize - 1;
      static constexpr int kTapeBufSize = 256;
      static constexpr int kTapeBufMask = kTapeBufSize - 1;
      static constexpr int kNumCloudGrains = 8;

      struct BiquadSt {
        double z1 = 0.0, z2 = 0.0;
        void reset() noexcept { z1 = z2 = 0.0; }
      };

      struct BiquadCf {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        void setHighPass(double freq_hz, double sr, double q = 0.7071067811865476);
        void setBandPass(double freq_hz, double sr, double q = 1.4);
        void setPeakingBell(double freq_hz, double sr, double gain_db, double q = 0.9);
        inline double process(double x, BiquadSt& s) const noexcept {
          double y = b0 * x + s.z1;
          s.z1 = b1 * x - a1 * y + s.z2;
          s.z2 = b2 * x - a2 * y;
          return y;
        }
      };

      struct AllpassDiffuser {
        std::array<float, kDiffBufSize> buf0{};
        std::array<float, kDiffBufSize> buf1{};
        int w0 = 0;
        int w1 = 0;
        int len0 = 149;
        int len1 = 227;
        void reset() noexcept {
          buf0.fill(0.0f);
          buf1.fill(0.0f);
          w0 = w1 = 0;
        }
        inline double process(double x) noexcept {
          int r0 = (w0 - len0) & kDiffMask;
          double d0 = static_cast<double>(buf0[static_cast<size_t>(r0)]);
          double v0 = x + 0.55 * d0;
          buf0[static_cast<size_t>(w0)] = static_cast<float>(v0);
          w0 = (w0 + 1) & kDiffMask;
          double y0 = d0 - 0.55 * v0;

          int r1 = (w1 - len1) & kDiffMask;
          double d1 = static_cast<double>(buf1[static_cast<size_t>(r1)]);
          double v1 = y0 + 0.50 * d1;
          buf1[static_cast<size_t>(w1)] = static_cast<float>(v1);
          w1 = (w1 + 1) & kDiffMask;
          return d1 - 0.50 * v1;
        }
      };

      // 13th-order elliptic 2x polyphase allpass halfband IIR (<0.001 dB ripple to 21.1 kHz, 85.3 dB rejection)
      struct Halfband2x {
        double up_a[3] = {};
        double up_b[3] = {};
        double dn_a[3] = {};
        double dn_b[3] = {};
        void reset() noexcept {
          for (int i = 0; i < 3; ++i)
            up_a[i] = up_b[i] = dn_a[i] = dn_b[i] = 0.0;
        }
        static inline double runChain(double x, const double* c, double* s) noexcept {
          double v = x;
          for (int i = 0; i < 3; ++i) {
            double a = c[i];
            double y = a * v + s[i];
            s[i] = v - a * y;
            v = y;
          }
          return v;
        }
        inline void upsample(double x, double& s0, double& s1) noexcept {
          static constexpr double kA[3] = { 0.0542175257, 0.3830873272, 0.7487209443 };
          static constexpr double kB[3] = { 0.1967979697, 0.5731364110, 0.9142937096 };
          s0 = runChain(x, kA, up_a);
          s1 = runChain(x, kB, up_b);
        }
        inline double downsample(double s0, double s1) noexcept {
          static constexpr double kA[3] = { 0.0542175257, 0.3830873272, 0.7487209443 };
          static constexpr double kB[3] = { 0.1967979697, 0.5731364110, 0.9142937096 };
          return 0.5 * (runChain(s1, kA, dn_a) + runChain(s0, kB, dn_b));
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
      void flushShimmer() noexcept;
      void flushGranular() noexcept;
      void flushTape() noexcept;
      void flushAir() noexcept;
      void flushClip() noexcept;
      uint32_t nextRand();

      NovaFxTelemetry* telemetry_ = nullptr;
      std::atomic<float> last_soft_clip_gr_db_{0.0f};

      double current_time_seconds_;
      double transport_ppq_ = 0.0;
      bool transport_playing_ = false;
      bool transport_valid_ = false;
      bool transport_stop_pending_ = false;
      bool stut_stop_suppressed_ = false;
      double last_sr_;

      // Per-stage parameter smoothers & active state tracking (click-free engage + silent buffer flush)
      double shim_mix_smooth_ = 0.0;
      bool shim_was_active_ = false;
      double gran_mix_smooth_ = 0.0;
      bool gran_was_active_ = false;
      double stut_mix_smooth_ = 1.0;
      double tape_smooth_ = 0.0;
      bool tape_was_active_ = false;
      int tape_engage_fade_rem_ = 0;
      int tape_engage_fade_len_ = 120;
      double air_smooth_ = 0.0;
      bool air_was_active_ = false;
      double clip_smooth_ = 0.0;
      bool clip_was_active_ = false;

      // Shared dry-vocal tail ducking envelope (12ms atk / 220ms bloom rel)
      double dry_env_;
      double tail_duck_smooth_;

      // Engine 3a: 4-line Modulated Stereo Hadamard FDN + Quadrature Dual-Hann +12 st Shimmer + Diffuser
      // Lazy-allocated on first shimmer engage (saves ~304 KB/instance when shimmer == 0!).
      struct ShimmerBuffers {
        std::array<std::array<float, kFdnMaxLen>, 4> fdn_buf{};
        std::array<float, kShimShiftSize> shim_ring_l{};
        std::array<float, kShimShiftSize> shim_ring_r{};
        AllpassDiffuser shim_diff_l{};
        AllpassDiffuser shim_diff_r{};
      };
      std::unique_ptr<ShimmerBuffers> shim_bufs_;
      int fdn_write_[4] = {};
      int fdn_lens_[4] = { 2927, 3793, 4657, 5431 };
      int shim_diff_len_l0_ = 149, shim_diff_len_l1_ = 227;
      int shim_diff_len_r0_ = 173, shim_diff_len_r1_ = 263;
      double fdn_hp_z_[4] = {};
      double fdn_lp_z_[4] = {};
      double fdn_lfo_phase_[4] = { 0.0, 1.5707963267948966, 3.1415926535897932, 4.7123889803846899 };
      int shim_write_ = 0;
      double shim_phase_ = 0.0;

      // Engine 3b: Tempo-Synced 8-Grain Overlapping Hann Granular Halo (lazy: saves 1 MB/instance!)
      struct GranularBuffers {
        std::array<float, kRingSize> gran_ring_l{};
        std::array<float, kRingSize> gran_ring_r{};
      };
      std::unique_ptr<GranularBuffers> gran_bufs_;
      int64_t gran_write_ = 0;
      int64_t gran_filled_ = 0;
      double gran_spawn_accum_ = 0.0;
      std::array<CloudGrain, kNumCloudGrains> gran_grains_{};
      double gran_hp_l_ = 0.0, gran_hp_r_ = 0.0;
      double gran_lp_l_ = 0.0, gran_lp_r_ = 0.0;
      uint32_t rng_state_ = 0x5EED1234u;

      // Engine 2: Beat-Synced Stutter / Reverse / Tape-Stop (lazy in Synth/headless; pre-warmed on live FX)
      struct StutterRingBuffers {
        std::array<float, kRingSize> stut_ring_l{};
        std::array<float, kRingSize> stut_ring_r{};
      };
      std::unique_ptr<StutterRingBuffers> stut_ring_bufs_;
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
      int stut_off_src_mode_ = 0;
      double stut_last_l_ = 0.0;
      double stut_last_r_ = 0.0;
      int stut_swing_parity_ = 0;

      // Legacy Mode 3/4 4ms dual-readhead crossfade state
      int64_t leg_prev_start_ = 0;
      double leg_prev_pos_ = 0.0;
      double leg_prev_len_ = 6000.0;
      bool leg_prev_rev_ = false;
      bool leg_prev_live_ = false;
      int leg_xfade_rem_ = 0;
      double stut_roll_last_len_ = 0.0;
      bool stut_rev_in_seed_ = true;

      // Engine 2a: Immutable Hold-Stack Frozen-Slice Time-Warp Buffer (lazy: saves 384 KB/instance!)
      struct FreezeBuffers {
        std::array<float, kFreezeSize> stut_freeze_l{};
        std::array<float, kFreezeSize> stut_freeze_r{};
      };
      std::unique_ptr<FreezeBuffers> freeze_bufs_;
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

      // Engine 2b: 16-Step Rolling-Buffer Beat Flip (pre-allocated off-RT in setSampleRate!)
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

      // Engine 4a: Tape Drift & Warmth (4-point Hermite cubic + DC blocker)
      std::array<float, kTapeBufSize> tape_buf_l_{};
      std::array<float, kTapeBufSize> tape_buf_r_{};
      int tape_write_ = 0;
      double wow_phase_ = 0.0;
      double flutter_phase_ = 0.37;
      double tape_lp_l_ = 0.0;
      double tape_lp_r_ = 0.0;
      double tape_dc_x_l_ = 0.0, tape_dc_y_l_ = 0.0;
      double tape_dc_x_r_ = 0.0, tape_dc_y_r_ = 0.0;

      // Engine 4b: Sibilance-Safe In-Band 2nd-Harmonic Air Exciter
      BiquadCf air_hp_cf_;
      BiquadSt air_hp_l_, air_hp_r_;
      BiquadCf air_ex_bp_cf_;
      BiquadSt air_ex_bp_l_, air_ex_bp_r_;
      BiquadSt air_h2_hp_l_, air_h2_hp_r_;
      BiquadCf air_sib_cf_;
      BiquadSt air_sib_st_;
      double air_sib_env_ = 0.0;

      // Engine 4c: True 2x Polyphase Allpass Halfband IIR Soft Clipper
      Halfband2x clip_hb_l_{};
      Halfband2x clip_hb_r_{};

      JUCE_LEAK_DETECTOR(NovaStudioFxProcessor)
  };

} // namespace vital
