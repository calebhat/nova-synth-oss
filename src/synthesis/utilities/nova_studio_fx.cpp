/* NOVA Synth v2.5 Flagship Studio FX Processor (GPLv3) */

#include "nova_studio_fx.h"

#include <algorithm>
#include <cmath>

namespace vital {

  namespace {
    constexpr double kStudioTwoPi = 6.28318530717958647692;
    constexpr double kStudioPi = 3.14159265358979323846;
    constexpr double kStudioEps = 1e-24;
    constexpr float kSoftClipCeiling = 0.96605088f;     // Exact -0.300 dBFS
    constexpr double kSoftClipInternalCeil = 0.955;     // -0.40 dBFS internal 2x target (avoids Gibbs re-clip!)
    constexpr double kSoftClipKnee = kSoftClipInternalCeil * 0.72;
    constexpr int kStudioHannSize = 256;

    const std::array<float, kStudioHannSize + 1>& getStudioHannLut() {
      static const std::array<float, kStudioHannSize + 1> lut = []() {
        std::array<float, kStudioHannSize + 1> t{};
        for (int i = 0; i <= kStudioHannSize; ++i) {
          double u = static_cast<double>(i) / static_cast<double>(kStudioHannSize);
          t[static_cast<size_t>(i)] = static_cast<float>(0.5 * (1.0 - std::cos(kStudioTwoPi * u)));
        }
        return t;
      }();
      return lut;
    }

    inline float studioHann(double u) noexcept {
      if (u <= 0.0 || u >= 1.0)
        return 0.0f;
      const auto& lut = getStudioHannLut();
      double f = u * static_cast<double>(kStudioHannSize);
      int idx = static_cast<int>(f);
      float frac = static_cast<float>(f - static_cast<double>(idx));
      return lut[static_cast<size_t>(idx)] + frac * (lut[static_cast<size_t>(idx + 1)] - lut[static_cast<size_t>(idx)]);
    }

    template<size_t N>
    inline float readRingLin(const std::array<float, N>& ring, double pos) noexcept {
      constexpr int64_t kMask = static_cast<int64_t>(N - 1);
      int64_t i0 = static_cast<int64_t>(std::floor(pos));
      float frac = static_cast<float>(pos - static_cast<double>(i0));
      size_t idx0 = static_cast<size_t>(i0 & kMask);
      size_t idx1 = static_cast<size_t>((i0 + 1) & kMask);
      return ring[idx0] + frac * (ring[idx1] - ring[idx0]);
    }

    template<size_t N>
    inline double readRingCubic(const std::array<float, N>& ring, double pos) noexcept {
      constexpr int64_t kMask = static_cast<int64_t>(N - 1);
      int64_t i0 = static_cast<int64_t>(std::floor(pos));
      double t = pos - static_cast<double>(i0);
      double ym1 = static_cast<double>(ring[static_cast<size_t>((i0 - 1) & kMask)]);
      double y0  = static_cast<double>(ring[static_cast<size_t>(i0 & kMask)]);
      double y1  = static_cast<double>(ring[static_cast<size_t>((i0 + 1) & kMask)]);
      double y2  = static_cast<double>(ring[static_cast<size_t>((i0 + 2) & kMask)]);
      double c0 = y0;
      double c1 = 0.5 * (y1 - ym1);
      double c2 = ym1 - 2.5 * y0 + 2.0 * y1 - 0.5 * y2;
      double c3 = 0.5 * (y2 - ym1) + 1.5 * (y0 - y1);
      return ((c3 * t + c2) * t + c1) * t + c0;
    }

    inline double softClip2xSample(double x, double drive) noexcept {
      constexpr double kCeil = kSoftClipInternalCeil;
      constexpr double kKnee = kSoftClipKnee;
      constexpr double kSpan = kCeil - kKnee;
      double d = x * drive;
      double ad = std::abs(d);
      if (ad <= kKnee)
        return d;
      double excess = (ad - kKnee) / kSpan;
      double shaped = kKnee + kSpan * std::tanh(excess);
      return std::copysign(std::min(shaped, kCeil), d);
    }

    // Smooth post-downsample Gibbs safety ceiling (linear <= 0.955, asymptotic to exact -0.300 dBFS)
    inline float softSafetyCeiling(double x) noexcept {
      constexpr double kStart = kSoftClipInternalCeil;
      constexpr double kMax = static_cast<double>(kSoftClipCeiling);
      constexpr double kSpan = kMax - kStart;
      double ax = std::abs(x);
      if (ax <= kStart)
        return static_cast<float>(x);
      double over = (ax - kStart) / kSpan;
      double y = kStart + kSpan * std::tanh(over);
      return static_cast<float>(std::copysign(std::min(y, kMax), x));
    }
  } // namespace

  void NovaStudioFxProcessor::BiquadCf::setHighPass(double freq_hz, double sr, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double w0 = kStudioTwoPi * fc / s;
    double c = std::cos(w0), sn = std::sin(w0);
    double alpha = sn / (2.0 * q);
    double inv_a0 = 1.0 / (1.0 + alpha);
    b0 = ((1.0 + c) * 0.5) * inv_a0;
    b1 = -(1.0 + c) * inv_a0;
    b2 = b0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void NovaStudioFxProcessor::BiquadCf::setBandPass(double freq_hz, double sr, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double w0 = kStudioTwoPi * fc / s;
    double c = std::cos(w0), sn = std::sin(w0);
    double alpha = sn / (2.0 * q);
    double inv_a0 = 1.0 / (1.0 + alpha);
    b0 = alpha * inv_a0;
    b1 = 0.0;
    b2 = -alpha * inv_a0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void NovaStudioFxProcessor::BiquadCf::setPeakingBell(double freq_hz, double sr, double gain_db, double q) {
    double s = std::max(8000.0, sr);
    double fc = std::clamp(freq_hz, 40.0, s * 0.45);
    double a_lin = std::pow(10.0, gain_db / 40.0);
    double w0 = kStudioTwoPi * fc / s;
    double c = std::cos(w0), sn = std::sin(w0);
    double alpha = sn / (2.0 * std::max(0.15, q));
    double a0 = 1.0 + alpha / a_lin;
    double inv_a0 = 1.0 / a0;
    b0 = (1.0 + alpha * a_lin) * inv_a0;
    b1 = (-2.0 * c) * inv_a0;
    b2 = (1.0 - alpha * a_lin) * inv_a0;
    a1 = (-2.0 * c) * inv_a0;
    a2 = (1.0 - alpha / a_lin) * inv_a0;
  }

  std::array<int, 16> NovaStudioFxProcessor::computeBeatFlipMap(uint16_t active_mask, float random01) noexcept {
    std::array<int, 16> mapping{};
    std::array<int, 16> active_steps{};
    int active_count = 0;
    for (int i = 0; i < 16; ++i) {
      if ((active_mask & static_cast<uint16_t>(1u << i)) != 0u) {
        mapping[static_cast<size_t>(i)] = i;
        active_steps[static_cast<size_t>(active_count++)] = i;
      }
      else {
        mapping[static_cast<size_t>(i)] = -1;
      }
    }

    int notch = std::clamp(static_cast<int>(std::lround(std::clamp(random01, 0.0f, 1.0f) * 100.0f)), 0, 100);
    if (notch == 0 || active_count <= 1)
      return mapping;

    // Deterministic SplitMix32-seeded xorshift PRNG per integer notch (0 heap allocations)
    uint32_t seed = static_cast<uint32_t>(notch) * 0x9E3779B9u ^ 0xA511E9B3u;
    seed ^= seed >> 16;
    seed *= 0x85EBCA6Bu;
    seed ^= seed >> 13;
    seed *= 0xC2B2AE35u;
    seed ^= seed >> 16;
    if (seed == 0u)
      seed = 0x5EED1600u;

    auto nextU32 = [&seed]() noexcept -> uint32_t {
      seed ^= seed << 13;
      seed ^= seed >> 17;
      seed ^= seed << 5;
      return seed;
    };

    std::array<int, 16> perm = active_steps;
    for (int i = active_count - 1; i > 0; --i) {
      int j = static_cast<int>(nextU32() % static_cast<uint32_t>(i + 1));
      std::swap(perm[static_cast<size_t>(i)], perm[static_cast<size_t>(j)]);
    }

    // Above 60%, introduce occasional intentional slice repeats for rhythmic stutter feel
    if (notch >= 60 && active_count >= 3) {
      uint32_t repeat_pct = static_cast<uint32_t>((notch - 55) / 2);
      for (int i = 0; i < active_count; ++i) {
        if ((nextU32() % 100u) < repeat_pct)
          perm[static_cast<size_t>(i)] = active_steps[static_cast<size_t>(nextU32() % static_cast<uint32_t>(active_count))];
      }
    }

    int num_swap = std::clamp(
        static_cast<int>(std::lround(static_cast<double>(active_count) * static_cast<double>(notch) / 100.0)),
        1, active_count);

    std::array<int, 16> slot_order{};
    for (int i = 0; i < active_count; ++i)
      slot_order[static_cast<size_t>(i)] = i;
    for (int i = active_count - 1; i > 0; --i) {
      int j = static_cast<int>(nextU32() % static_cast<uint32_t>(i + 1));
      std::swap(slot_order[static_cast<size_t>(i)], slot_order[static_cast<size_t>(j)]);
    }

    for (int k = 0; k < num_swap; ++k) {
      int pool_idx = slot_order[static_cast<size_t>(k)];
      int step_idx = active_steps[static_cast<size_t>(pool_idx)];
      int target = perm[static_cast<size_t>(pool_idx)];
      if (target == step_idx && active_count > 1) {
        int alt = (pool_idx + 1 + static_cast<int>(nextU32() % static_cast<uint32_t>(active_count - 1))) % active_count;
        target = active_steps[static_cast<size_t>(alt)];
      }
      mapping[static_cast<size_t>(step_idx)] = target;
    }

    return mapping;
  }

  void NovaStudioFxProcessor::ensureFlipRing(double sr) {
    // 24 seconds stereo ring buffer (~9.2 MB @ 48 kHz) covers 4 bars down to 40 BPM.
    // Pre-allocated off-RT in setSampleRate() so engaging Beat Flip live never allocates on the audio thread!
    if (!flip_ring_l_.empty() && std::abs(sr - flip_ring_sr_) <= 0.5)
      return;
    int64_t target_sz = std::clamp(static_cast<int64_t>(std::ceil(sr * 24.0)),
                                   static_cast<int64_t>(65536),
                                   static_cast<int64_t>(2400000));
    flip_ring_l_.assign(static_cast<size_t>(target_sz), 0.0f);
    flip_ring_r_.assign(static_cast<size_t>(target_sz), 0.0f);
    flip_ring_sr_ = sr;
    flip_write_ = 0;
    flip_total_written_ = 0;
    flip_last_step_ = -1;
    flip_xfade_rem_ = 0;
    flip_cur_ = FlipVoice{};
    flip_prev_ = FlipVoice{};
  }

  void NovaStudioFxProcessor::ensureShimmerBuffers() {
    if (!shim_bufs_) {
      shim_bufs_ = std::make_unique<ShimmerBuffers>();
      shim_bufs_->shim_diff_l.len0 = shim_diff_len_l0_;
      shim_bufs_->shim_diff_l.len1 = shim_diff_len_l1_;
      shim_bufs_->shim_diff_r.len0 = shim_diff_len_r0_;
      shim_bufs_->shim_diff_r.len1 = shim_diff_len_r1_;
    }
  }

  void NovaStudioFxProcessor::ensureGranularBuffers() {
    if (!gran_bufs_)
      gran_bufs_ = std::make_unique<GranularBuffers>();
  }

  void NovaStudioFxProcessor::ensureStutterRing() {
    if (!stut_ring_bufs_)
      stut_ring_bufs_ = std::make_unique<StutterRingBuffers>();
  }

  void NovaStudioFxProcessor::ensureFreezeBuffers() {
    if (!freeze_bufs_)
      freeze_bufs_ = std::make_unique<FreezeBuffers>();
  }

  void NovaStudioFxProcessor::setSampleRate(int sample_rate) {
    Processor::setSampleRate(sample_rate);
    double sr = std::max(8000.0, static_cast<double>(sample_rate));
    updateSrCoeffs(sr);
    // Lazy-allocate flip_ring (9.2 MB @ 48 kHz!) only when Beat Flip (mode 6) is engaged.
#if !HEADLESS && NOVA_FX_PLUGIN
    // Keep 1 MB rolling stutter pre-buffer warm on live FX for 0.0ms Akai MPK225 P1-P3 hold capture.
    ensureStutterRing();
#endif
  }

  NovaStudioFxProcessor::NovaStudioFxProcessor()
      : Processor(kNumInputs, 1),
        current_time_seconds_(0.0),
        transport_ppq_(0.0),
        transport_playing_(false),
        transport_valid_(false),
        last_sr_(0.0),
        dry_env_(0.0),
        tail_duck_smooth_(1.0) {
    (void)getStudioHannLut();
    hardReset();
  }

  NovaStudioFxProcessor::NovaStudioFxProcessor(const NovaStudioFxProcessor& other)
      : Processor(other),
        telemetry_(other.telemetry_),
        last_soft_clip_gr_db_(other.last_soft_clip_gr_db_.load(std::memory_order_relaxed)),
        current_time_seconds_(other.current_time_seconds_),
        transport_ppq_(other.transport_ppq_),
        transport_playing_(other.transport_playing_),
        transport_valid_(other.transport_valid_),
        transport_stop_pending_(other.transport_stop_pending_),
        stut_stop_suppressed_(other.stut_stop_suppressed_),
        last_sr_(other.last_sr_),
        shim_mix_smooth_(other.shim_mix_smooth_),
        shim_was_active_(other.shim_was_active_),
        gran_mix_smooth_(other.gran_mix_smooth_),
        gran_was_active_(other.gran_was_active_),
        stut_mix_smooth_(other.stut_mix_smooth_),
        tape_smooth_(other.tape_smooth_),
        tape_was_active_(other.tape_was_active_),
        tape_engage_fade_rem_(other.tape_engage_fade_rem_),
        tape_engage_fade_len_(other.tape_engage_fade_len_),
        air_smooth_(other.air_smooth_),
        air_was_active_(other.air_was_active_),
        clip_smooth_(other.clip_smooth_),
        clip_was_active_(other.clip_was_active_),
        dry_env_(other.dry_env_),
        tail_duck_smooth_(other.tail_duck_smooth_),
        shim_bufs_(other.shim_bufs_ ? std::make_unique<ShimmerBuffers>(*other.shim_bufs_) : nullptr),
        shim_diff_len_l0_(other.shim_diff_len_l0_),
        shim_diff_len_l1_(other.shim_diff_len_l1_),
        shim_diff_len_r0_(other.shim_diff_len_r0_),
        shim_diff_len_r1_(other.shim_diff_len_r1_),
        shim_write_(other.shim_write_),
        shim_phase_(other.shim_phase_),
        gran_bufs_(other.gran_bufs_ ? std::make_unique<GranularBuffers>(*other.gran_bufs_) : nullptr),
        gran_write_(other.gran_write_),
        gran_filled_(other.gran_filled_),
        gran_spawn_accum_(other.gran_spawn_accum_),
        gran_grains_(other.gran_grains_),
        gran_hp_l_(other.gran_hp_l_),
        gran_hp_r_(other.gran_hp_r_),
        gran_lp_l_(other.gran_lp_l_),
        gran_lp_r_(other.gran_lp_r_),
        rng_state_(other.rng_state_),
        stut_ring_bufs_(other.stut_ring_bufs_ ? std::make_unique<StutterRingBuffers>(*other.stut_ring_bufs_) : nullptr),
        stut_write_(other.stut_write_),
        last_stut_mode_(other.last_stut_mode_),
        stut_slice_start_(other.stut_slice_start_),
        stut_slice_len_(other.stut_slice_len_),
        stut_pos_(other.stut_pos_),
        stut_cycle_pos_(other.stut_cycle_pos_),
        tape_stop_phase_(other.tape_stop_phase_),
        tape_stop_lp_l_(other.tape_stop_lp_l_),
        tape_stop_lp_r_(other.tape_stop_lp_r_),
        note_on_pending_(other.note_on_pending_.load(std::memory_order_relaxed)),
        wake_reset_pending_(other.wake_reset_pending_.load(std::memory_order_relaxed)),
        stut_tail_active_(other.stut_tail_active_.load(std::memory_order_relaxed)),
        stut_quiet_samples_(other.stut_quiet_samples_),
        stut_gate_gain_(other.stut_gate_gain_),
        stut_phrase_samples_(other.stut_phrase_samples_),
        stut_ring_filled_(other.stut_ring_filled_),
        stut_off_fade_rem_(other.stut_off_fade_rem_),
        stut_off_fade_len_(other.stut_off_fade_len_),
        stut_off_src_mode_(other.stut_off_src_mode_),
        stut_last_l_(other.stut_last_l_),
        stut_last_r_(other.stut_last_r_),
        stut_swing_parity_(other.stut_swing_parity_),
        leg_prev_start_(other.leg_prev_start_),
        leg_prev_pos_(other.leg_prev_pos_),
        leg_prev_len_(other.leg_prev_len_),
        leg_prev_rev_(other.leg_prev_rev_),
        leg_prev_live_(other.leg_prev_live_),
        leg_xfade_rem_(other.leg_xfade_rem_),
        stut_roll_last_len_(other.stut_roll_last_len_),
        stut_rev_in_seed_(other.stut_rev_in_seed_),
        freeze_bufs_(other.freeze_bufs_ ? std::make_unique<FreezeBuffers>(*other.freeze_bufs_) : nullptr),
        stut_freeze_len_(other.stut_freeze_len_),
        stut_freeze_cap_pos_(other.stut_freeze_cap_pos_),
        stut_freeze_valid_(other.stut_freeze_valid_),
        stut_freeze_capturing_(other.stut_freeze_capturing_),
        stut_prev_pos_(other.stut_prev_pos_),
        stut_prev_active_len_(other.stut_prev_active_len_),
        stut_xfade_rem_(other.stut_xfade_rem_),
        stut_xfade_len_(other.stut_xfade_len_),
        stut_hpf_cf_(other.stut_hpf_cf_),
        stut_hpf_l_(other.stut_hpf_l_),
        stut_hpf_r_(other.stut_hpf_r_),
        stut_pres_cf_(other.stut_pres_cf_),
        stut_pres_l_(other.stut_pres_l_),
        stut_pres_r_(other.stut_pres_r_),
        stut_air_hp_cf_(other.stut_air_hp_cf_),
        stut_air_hp_l_(other.stut_air_hp_l_),
        stut_air_hp_r_(other.stut_air_hp_r_),
        stut_sib_cf_(other.stut_sib_cf_),
        stut_sib_st_(other.stut_sib_st_),
        stut_sib_env_(other.stut_sib_env_),
        flip_ring_l_(other.flip_ring_l_),
        flip_ring_r_(other.flip_ring_r_),
        flip_write_(other.flip_write_),
        flip_total_written_(other.flip_total_written_),
        flip_ring_sr_(other.flip_ring_sr_),
        flip_free_beat_(other.flip_free_beat_),
        flip_last_beat_(other.flip_last_beat_),
        flip_last_step_(other.flip_last_step_),
        flip_cur_(other.flip_cur_),
        flip_prev_(other.flip_prev_),
        flip_xfade_rem_(other.flip_xfade_rem_),
        flip_cached_mask_(other.flip_cached_mask_),
        flip_cached_notch_(other.flip_cached_notch_),
        flip_map_cache_(other.flip_map_cache_),
        flip_active_step_(other.flip_active_step_.load(std::memory_order_relaxed)),
        flip_active_slice_(other.flip_active_slice_.load(std::memory_order_relaxed)),
        tape_buf_l_(other.tape_buf_l_),
        tape_buf_r_(other.tape_buf_r_),
        tape_write_(other.tape_write_),
        wow_phase_(other.wow_phase_),
        flutter_phase_(other.flutter_phase_),
        tape_lp_l_(other.tape_lp_l_),
        tape_lp_r_(other.tape_lp_r_),
        tape_dc_x_l_(other.tape_dc_x_l_),
        tape_dc_y_l_(other.tape_dc_y_l_),
        tape_dc_x_r_(other.tape_dc_x_r_),
        tape_dc_y_r_(other.tape_dc_y_r_),
        air_hp_cf_(other.air_hp_cf_),
        air_hp_l_(other.air_hp_l_),
        air_hp_r_(other.air_hp_r_),
        air_ex_bp_cf_(other.air_ex_bp_cf_),
        air_ex_bp_l_(other.air_ex_bp_l_),
        air_ex_bp_r_(other.air_ex_bp_r_),
        air_h2_hp_l_(other.air_h2_hp_l_),
        air_h2_hp_r_(other.air_h2_hp_r_),
        air_sib_cf_(other.air_sib_cf_),
        air_sib_st_(other.air_sib_st_),
        air_sib_env_(other.air_sib_env_),
        clip_hb_l_(other.clip_hb_l_),
        clip_hb_r_(other.clip_hb_r_) {
    for (int i = 0; i < 4; ++i) {
      fdn_write_[i] = other.fdn_write_[i];
      fdn_lens_[i] = other.fdn_lens_[i];
      fdn_hp_z_[i] = other.fdn_hp_z_[i];
      fdn_lp_z_[i] = other.fdn_lp_z_[i];
      fdn_lfo_phase_[i] = other.fdn_lfo_phase_[i];
    }
  }

  void NovaStudioFxProcessor::flushShimmer() noexcept {
    if (shim_bufs_) {
      for (int i = 0; i < 4; ++i)
        shim_bufs_->fdn_buf[static_cast<size_t>(i)].fill(0.0f);
      shim_bufs_->shim_ring_l.fill(0.0f);
      shim_bufs_->shim_ring_r.fill(0.0f);
      shim_bufs_->shim_diff_l.reset();
      shim_bufs_->shim_diff_r.reset();
    }
    for (int i = 0; i < 4; ++i) {
      fdn_write_[i] = 0;
      fdn_hp_z_[i] = 0.0;
      fdn_lp_z_[i] = 0.0;
    }
    shim_write_ = 0;
    shim_phase_ = 0.0;
    shim_mix_smooth_ = 0.0;
    shim_was_active_ = false;
  }

  void NovaStudioFxProcessor::flushGranular() noexcept {
    if (gran_bufs_) {
      gran_bufs_->gran_ring_l.fill(0.0f);
      gran_bufs_->gran_ring_r.fill(0.0f);
    }
    gran_write_ = 0;
    gran_filled_ = 0;
    gran_spawn_accum_ = 0.0;
    for (auto& g : gran_grains_)
      g.active = false;
    gran_hp_l_ = gran_hp_r_ = 0.0;
    gran_lp_l_ = gran_lp_r_ = 0.0;
    gran_mix_smooth_ = 0.0;
    gran_was_active_ = false;
  }

  void NovaStudioFxProcessor::flushTape() noexcept {
    tape_buf_l_.fill(0.0f);
    tape_buf_r_.fill(0.0f);
    tape_write_ = 0;
    tape_lp_l_ = tape_lp_r_ = 0.0;
    tape_dc_x_l_ = tape_dc_y_l_ = 0.0;
    tape_dc_x_r_ = tape_dc_y_r_ = 0.0;
    tape_smooth_ = 0.0;
    tape_engage_fade_rem_ = 0;
    tape_was_active_ = false;
  }

  void NovaStudioFxProcessor::flushAir() noexcept {
    air_hp_l_.reset();
    air_hp_r_.reset();
    air_ex_bp_l_.reset();
    air_ex_bp_r_.reset();
    air_h2_hp_l_.reset();
    air_h2_hp_r_.reset();
    air_sib_st_.reset();
    air_sib_env_ = 0.0;
    air_smooth_ = 0.0;
    air_was_active_ = false;
  }

  void NovaStudioFxProcessor::flushClip() noexcept {
    clip_hb_l_.reset();
    clip_hb_r_.reset();
    clip_smooth_ = 0.0;
    clip_was_active_ = false;
    last_soft_clip_gr_db_.store(0.0f, std::memory_order_relaxed);
    if (telemetry_)
      telemetry_->soft_clip_gr_db.store(0.0f, std::memory_order_relaxed);
  }

  void NovaStudioFxProcessor::hardReset() {
    dry_env_ = 0.0;
    tail_duck_smooth_ = 1.0;

    fdn_lfo_phase_[0] = 0.0;
    fdn_lfo_phase_[1] = 1.5707963267948966;
    fdn_lfo_phase_[2] = 3.1415926535897932;
    fdn_lfo_phase_[3] = 4.7123889803846899;
    flushShimmer();
    flushGranular();

    if (stut_ring_bufs_) {
      stut_ring_bufs_->stut_ring_l.fill(0.0f);
      stut_ring_bufs_->stut_ring_r.fill(0.0f);
    }
    stut_write_ = 0;
    last_stut_mode_ = 0;
    stut_slice_start_ = 0;
    stut_slice_len_ = 6000.0;
    stut_pos_ = 0.0;
    stut_cycle_pos_ = 0.0;
    stut_mix_smooth_ = 1.0;
    tape_stop_phase_ = 0.0;
    tape_stop_lp_l_ = tape_stop_lp_r_ = 0.0;
    note_on_pending_.store(false, std::memory_order_release);
    wake_reset_pending_.store(false, std::memory_order_release);
    stut_tail_active_.store(false, std::memory_order_release);
    stut_quiet_samples_ = 48000;
    stut_gate_gain_ = 0.0;
    stut_phrase_samples_ = 0;
    stut_ring_filled_ = 0;
    stut_off_fade_rem_ = 0;
    stut_off_fade_len_ = 120;
    stut_off_src_mode_ = 0;
    stut_last_l_ = 0.0;
    stut_last_r_ = 0.0;
    stut_swing_parity_ = 0;
    leg_prev_start_ = 0;
    leg_prev_pos_ = 0.0;
    leg_prev_len_ = 6000.0;
    leg_prev_rev_ = false;
    leg_prev_live_ = false;
    leg_xfade_rem_ = 0;
    stut_roll_last_len_ = 0.0;
    stut_rev_in_seed_ = true;

    if (freeze_bufs_) {
      freeze_bufs_->stut_freeze_l.fill(0.0f);
      freeze_bufs_->stut_freeze_r.fill(0.0f);
    }
    stut_freeze_len_ = 0;
    stut_freeze_cap_pos_ = 0;
    stut_freeze_valid_ = false;
    stut_freeze_capturing_ = false;
    transport_stop_pending_ = false;
    stut_stop_suppressed_ = false;
    stut_prev_pos_ = 0.0;
    stut_prev_active_len_ = 6000.0;
    stut_xfade_rem_ = 0;
    stut_xfade_len_ = 192;
    stut_hpf_l_.reset();
    stut_hpf_r_.reset();
    stut_pres_l_.reset();
    stut_pres_r_.reset();
    stut_air_hp_l_.reset();
    stut_air_hp_r_.reset();
    stut_sib_st_.reset();
    stut_sib_env_ = 0.0;

    if (!flip_ring_l_.empty()) {
      std::fill(flip_ring_l_.begin(), flip_ring_l_.end(), 0.0f);
      std::fill(flip_ring_r_.begin(), flip_ring_r_.end(), 0.0f);
    }
    flip_write_ = 0;
    flip_total_written_ = 0;
    flip_free_beat_ = 0.0;
    flip_last_beat_ = -1.0;
    flip_last_step_ = -1;
    flip_cur_ = FlipVoice{};
    flip_prev_ = FlipVoice{};
    flip_xfade_rem_ = 0;
    flip_cached_notch_ = -1;
    flip_active_step_.store(0u, std::memory_order_relaxed);
    flip_active_slice_.store(0u, std::memory_order_relaxed);

    wow_phase_ = 0.0;
    flutter_phase_ = 0.37;
    flushTape();
    flushAir();
    flushClip();
  }

  void NovaStudioFxProcessor::updateSrCoeffs(double sr) {
    if (std::abs(sr - last_sr_) <= 0.5)
      return;
    // Cap FDN scale at 2.95 so all 4 prime lengths remain strictly distinct through 192 kHz!
    double scale = sr / 48000.0;
    double fdn_scale = std::min(scale, 2.95);
    fdn_lens_[0] = std::clamp(static_cast<int>(std::lround(2927.0 * fdn_scale)), 256, kFdnMaxLen - 64);
    fdn_lens_[1] = std::clamp(static_cast<int>(std::lround(3793.0 * fdn_scale)), 256, kFdnMaxLen - 64);
    fdn_lens_[2] = std::clamp(static_cast<int>(std::lround(4657.0 * fdn_scale)), 256, kFdnMaxLen - 64);
    fdn_lens_[3] = std::clamp(static_cast<int>(std::lround(5431.0 * fdn_scale)), 256, kFdnMaxLen - 64);

    double diff_scale = std::min(scale, 3.5);
    shim_diff_len_l0_ = std::clamp(static_cast<int>(std::lround(149.0 * diff_scale)), 32, kDiffBufSize - 8);
    shim_diff_len_l1_ = std::clamp(static_cast<int>(std::lround(227.0 * diff_scale)), 48, kDiffBufSize - 8);
    shim_diff_len_r0_ = std::clamp(static_cast<int>(std::lround(173.0 * diff_scale)), 32, kDiffBufSize - 8);
    shim_diff_len_r1_ = std::clamp(static_cast<int>(std::lround(263.0 * diff_scale)), 48, kDiffBufSize - 8);
    if (shim_bufs_) {
      shim_bufs_->shim_diff_l.len0 = shim_diff_len_l0_;
      shim_bufs_->shim_diff_l.len1 = shim_diff_len_l1_;
      shim_bufs_->shim_diff_r.len0 = shim_diff_len_r0_;
      shim_bufs_->shim_diff_r.len1 = shim_diff_len_r1_;
    }

    air_hp_cf_.setHighPass(7500.0, sr, 0.7071067811865476);
    air_ex_bp_cf_.setBandPass(5800.0, sr, 0.95); // 3.4..9.8 kHz -> 2*f in 6.8..19.6 kHz (0% Nyquist aliasing!)
    air_sib_cf_.setBandPass(7000.0, sr, 1.4);
    stut_hpf_cf_.setHighPass(250.0, sr, 0.7071067811865476);
    stut_pres_cf_.setPeakingBell(1600.0, sr, 2.5, 0.90);
    stut_air_hp_cf_.setHighPass(8000.0, sr, 0.7071067811865476);
    stut_sib_cf_.setBandPass(6500.0, sr, 1.4);
    stut_xfade_len_ = std::clamp(static_cast<int>(std::lround(0.004 * sr)), 32, 512);
    tape_engage_fade_len_ = std::clamp(static_cast<int>(std::lround(0.0025 * sr)), 16, 256);
    last_sr_ = sr;
  }

  uint32_t NovaStudioFxProcessor::nextRand() {
    uint32_t x = rng_state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state_ = x;
    return x;
  }

  bool NovaStudioFxProcessor::isActive() const {
    if (stut_off_fade_rem_ > 0) return true;
    if (shim_was_active_ || gran_was_active_ || tape_was_active_ || air_was_active_ || clip_was_active_) return true;
    if (!stut_stop_suppressed_ && input(kStutterMode)->source && input(kStutterMode)->at(0)[0] >= 0.5f) return true;
    if (input(kShimmerMix)->source && input(kShimmerMix)->at(0)[0] > 1e-4f) return true;
    if (input(kGranularMix)->source && input(kGranularMix)->at(0)[0] > 1e-4f) return true;
    if (input(kTapeWarmth)->source && input(kTapeWarmth)->at(0)[0] > 1e-4f) return true;
    if (input(kAirExciter)->source && input(kAirExciter)->at(0)[0] > 1e-4f) return true;
    if (input(kSoftClip)->source && input(kSoftClip)->at(0)[0] > 0.01f) return true;
    return false;
  }

  void NovaStudioFxProcessor::feedStutterRing(const poly_float* audio_in, int num_samples) {
    if (!audio_in || num_samples <= 0 || !stut_ring_bufs_)
      return;
    size_t wp = static_cast<size_t>(stut_write_ & kRingMask);
    size_t n = static_cast<size_t>(num_samples);
    size_t first = std::min(n, static_cast<size_t>(kRingSize) - wp);
    float* __restrict rl = stut_ring_bufs_->stut_ring_l.data() + wp;
    float* __restrict rr = stut_ring_bufs_->stut_ring_r.data() + wp;
    for (size_t i = 0; i < first; ++i) {
      rl[i] = audio_in[i][0];
      rr[i] = audio_in[i][1];
    }
    if (first < n) {
      size_t rem = n - first;
      float* __restrict rl2 = stut_ring_bufs_->stut_ring_l.data();
      float* __restrict rr2 = stut_ring_bufs_->stut_ring_r.data();
      const poly_float* src2 = audio_in + first;
      for (size_t i = 0; i < rem; ++i) {
        rl2[i] = src2[i][0];
        rr2[i] = src2[i][1];
      }
    }
    stut_write_ += num_samples;
    stut_ring_filled_ = std::min<int64_t>(kRingSize, stut_ring_filled_ + num_samples);
  }

  bool NovaStudioFxProcessor::hasTailActive() const {
    if (shim_was_active_ || (input(kShimmerMix)->source && input(kShimmerMix)->at(0)[0] > 1e-4f)) return true;
    if (gran_was_active_ || (input(kGranularMix)->source && input(kGranularMix)->at(0)[0] > 1e-4f)) return true;
    if (!stut_stop_suppressed_ && input(kStutterMode)->source && input(kStutterMode)->at(0)[0] >= 0.5f &&
        input(kStutterMix)->source && input(kStutterMix)->at(0)[0] > 1e-4f &&
        stut_tail_active_.load(std::memory_order_relaxed)) {
      return true;
    }
    return false;
  }

  void NovaStudioFxProcessor::process(int num_samples) {
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }

  void NovaStudioFxProcessor::processWithInput(const poly_float* audio_in, int num_samples) {
    poly_float* audio_out = output()->buffer;

    double bps = input(kBeatsPerSecond)->source ? std::clamp(static_cast<double>(input(kBeatsPerSecond)->at(0)[0]), 0.25, 10.0) : 2.1333;
    double fx_duck = input(kFxDuck)->source ? std::clamp(static_cast<double>(input(kFxDuck)->at(0)[0]), 0.0, 1.0) : 0.0;
    int stut_mode = input(kStutterMode)->source ? std::clamp(static_cast<int>(std::lround(input(kStutterMode)->at(0)[0])), 0, kMaxStutterMode) : 0;
    double stut_mix_target = input(kStutterMix)->source ? std::clamp(static_cast<double>(input(kStutterMix)->at(0)[0]), 0.0, 1.0) : 1.0;
    double shimmer_target = input(kShimmerMix)->source ? std::clamp(static_cast<double>(input(kShimmerMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    double granular_target = input(kGranularMix)->source ? std::clamp(static_cast<double>(input(kGranularMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    double tape_target = input(kTapeWarmth)->source ? std::clamp(static_cast<double>(input(kTapeWarmth)->at(0)[0]), 0.0, 1.0) : 0.0;
    double air_target = input(kAirExciter)->source ? std::clamp(static_cast<double>(input(kAirExciter)->at(0)[0]), 0.0, 1.0) : 0.0;
    double clip_target = input(kSoftClip)->source ? std::clamp(static_cast<double>(input(kSoftClip)->at(0)[0]), 0.0, 1.0) : 0.0;
    int flip_bars_idx = input(kFlipBars)->source ? std::clamp(static_cast<int>(std::lround(input(kFlipBars)->at(0)[0])), 0, 2) : 0;
    float flip_random = input(kFlipRandom)->source ? std::clamp(static_cast<float>(input(kFlipRandom)->at(0)[0]), 0.0f, 1.0f) : 0.45f;
    double flip_swing = input(kFlipSwing)->source ? std::clamp(static_cast<double>(input(kFlipSwing)->at(0)[0]), 0.0, 1.0) : 0.0;
    double flip_choke = input(kFlipChoke)->source ? std::clamp(static_cast<double>(input(kFlipChoke)->at(0)[0]), 0.0, 1.0) : 0.0;
    uint16_t flip_mask = input(kFlipMask)->source
        ? static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(input(kFlipMask)->at(0)[0])), 0, 65535))
        : static_cast<uint16_t>(0xFFFFu);
    double stut_clean = input(kStutterClean)->source
        ? std::clamp(static_cast<double>(input(kStutterClean)->at(0)[0]), 0.0, 1.0)
        : 0.0;

    // Release transport-stop suppression on explicit pad release (stut_mode == 0)
    // OR when DAW transport starts playing again (still allows fresh live mic-jamming while stopped!).
    if (stut_mode == 0 || (transport_valid_ && transport_playing_))
      stut_stop_suppressed_ = false;

    // On DAW transport Stop edge (playing: true -> false), cleanly fade out & clear any active frozen slice
    // so an abandoned stutter can NEVER drone forever after stopping playback!
    if (transport_stop_pending_) {
      transport_stop_pending_ = false;
      bool had_stutter_active = (last_stut_mode_ > 0 || stut_freeze_valid_ || stut_freeze_capturing_);
      if (had_stutter_active) {
        double sr_stop = std::max(8000.0, static_cast<double>(getSampleRate()));
        stut_off_fade_len_ = std::max(16, static_cast<int>(std::lround(0.0025 * sr_stop)));
        stut_off_fade_rem_ = stut_off_fade_len_;
        stut_off_src_mode_ = 0; // On transport stop, damp-fade straight to dry without continuing frozen audio
      }
      last_stut_mode_ = 0;
      stut_freeze_valid_ = false;
      stut_freeze_capturing_ = false;
      stut_freeze_len_ = 0;
      stut_freeze_cap_pos_ = 0;
      stut_xfade_rem_ = 0;
      leg_xfade_rem_ = 0;
      stut_ring_filled_ = 0;
      stut_gate_gain_ = 0.0;
      tape_stop_phase_ = 0.0;
      flip_last_step_ = -1;
      flip_xfade_rem_ = 0;
      flip_total_written_ = 0;
      flip_cur_ = FlipVoice{};
      flip_prev_ = FlipVoice{};
      flip_active_step_.store(0u, std::memory_order_relaxed);
      flip_active_slice_.store(16u, std::memory_order_relaxed);
      stut_tail_active_.store(false, std::memory_order_relaxed);
      if (stut_mode > 0)
        stut_stop_suppressed_ = true;
    }

    bool do_stut = (!stut_stop_suppressed_ && stut_mode > 0 && stut_mix_target > 1e-4);
    bool do_beat_flip = (!stut_stop_suppressed_ && stut_mode == kModeBeatFlip && stut_mix_target > 1e-4);
    bool do_shim = (shimmer_target > 1e-4 || shim_was_active_);
    bool do_gran = (granular_target > 1e-4 || gran_was_active_);
    bool do_tape = (tape_target > 1e-4 || tape_was_active_);
    bool do_air = (air_target > 1e-4 || air_was_active_);
    bool do_clip = (clip_target > 0.01 || clip_was_active_);

    // Trigger crisp 2.5ms click-free fade straight back to live audio on exact release (`stut_mode -> 0`)
    if (!do_stut && last_stut_mode_ > 0) {
      double sr_rel = std::max(8000.0, static_cast<double>(getSampleRate()));
      stut_off_fade_len_ = std::max(16, static_cast<int>(std::lround(0.0025 * sr_rel)));
      stut_off_fade_rem_ = stut_off_fade_len_;
      stut_off_src_mode_ = last_stut_mode_;
      last_stut_mode_ = 0;
      stut_freeze_capturing_ = false;
      stut_xfade_rem_ = 0;
      leg_xfade_rem_ = 0;
      stut_tail_active_.store(false, std::memory_order_relaxed);
    }

    // Zero-CPU transparent bypass when all studio stages are off (keep rolling stutter pre-buffer warm!)
    if (!do_stut && stut_off_fade_rem_ <= 0 && !do_shim && !do_gran && !do_tape && !do_air && !do_clip) {
      feedStutterRing(audio_in, num_samples);
      if (audio_out != audio_in)
        utils::copyBuffer(audio_out, audio_in, num_samples);
      last_stut_mode_ = 0;
      flip_last_step_ = -1;
      flip_xfade_rem_ = 0;
      stut_tail_active_.store(false, std::memory_order_relaxed);
      note_on_pending_.store(false, std::memory_order_relaxed);
      wake_reset_pending_.store(false, std::memory_order_relaxed);
      last_soft_clip_gr_db_.store(0.0f, std::memory_order_relaxed);
      if (telemetry_)
        telemetry_->soft_clip_gr_db.store(0.0f, std::memory_order_relaxed);
      return;
    }

    double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    updateSrCoeffs(sr);
    if (do_shim && !shim_bufs_)
      ensureShimmerBuffers();
    if (do_gran && !gran_bufs_)
      ensureGranularBuffers();
    if ((do_stut || stut_off_fade_rem_ > 0) && !stut_ring_bufs_)
      ensureStutterRing();
    if ((do_stut && isFreezeWarpMode(stut_mode)) && !freeze_bufs_)
      ensureFreezeBuffers();
    if (do_beat_flip && flip_ring_l_.empty())
      ensureFlipRing(sr);

    if (wake_reset_pending_.exchange(false, std::memory_order_acq_rel)) {
      stut_write_ = 0;
      stut_ring_filled_ = 0;
      stut_slice_start_ = 0;
      stut_pos_ = 0.0;
      stut_cycle_pos_ = 0.0;
      tape_stop_phase_ = 0.0;
      tape_stop_lp_l_ = tape_stop_lp_r_ = 0.0;
      stut_phrase_samples_ = 0;
      stut_swing_parity_ = 0;
      stut_quiet_samples_ = static_cast<int64_t>(sr);
      stut_gate_gain_ = 0.0;
      stut_off_fade_rem_ = 0;
      stut_off_src_mode_ = 0;
      stut_freeze_valid_ = false;
      stut_freeze_capturing_ = false;
      stut_freeze_len_ = 0;
      stut_freeze_cap_pos_ = 0;
      stut_xfade_rem_ = 0;
      leg_xfade_rem_ = 0;
      stut_roll_last_len_ = 0.0;
      stut_rev_in_seed_ = true;
      stut_hpf_l_.reset();
      stut_hpf_r_.reset();
      stut_pres_l_.reset();
      stut_pres_r_.reset();
      stut_air_hp_l_.reset();
      stut_air_hp_r_.reset();
      stut_sib_st_.reset();
      stut_sib_env_ = 0.0;
      stut_tail_active_.store(false, std::memory_order_relaxed);
      flip_total_written_ = 0;
      flip_last_step_ = -1;
      flip_xfade_rem_ = 0;
      flip_cur_ = FlipVoice{};
      flip_prev_ = FlipVoice{};
    }
    bool note_trig = note_on_pending_.exchange(false, std::memory_order_acq_rel);
    if (!do_stut) {
      last_stut_mode_ = 0;
      if (stut_off_fade_rem_ <= 0) {
        flip_last_step_ = -1;
        flip_xfade_rem_ = 0;
        stut_freeze_valid_ = false;
        stut_off_src_mode_ = 0;
      }
      stut_tail_active_.store(false, std::memory_order_relaxed);
    }

    // Recompute 16-step Beat Flip permutation once per block only if mask or notch changed
    int flip_loop_bars = (flip_bars_idx == 0) ? 1 : ((flip_bars_idx == 1) ? 2 : 4);
    double flip_loop_beats = static_cast<double>(flip_loop_bars) * 4.0;
    double flip_slice_spacing = flip_loop_beats / 16.0;
    double flip_swing_offset = flip_swing * 0.14; // up to ~24 ms @ 87 BPM, ~16 ms @ 128 BPM
    double flip_gate_frac = 1.0 - 0.70 * flip_choke;
    int flip_xfade_len = std::clamp(static_cast<int>(std::lround(0.004 * sr)), 32, 512);
    int64_t flip_rel_samples = std::max<int64_t>(32, static_cast<int64_t>(std::lround(0.006 * sr)));
    if (do_beat_flip) {
      int notch = std::clamp(static_cast<int>(std::lround(flip_random * 100.0f)), 0, 100);
      if (notch != flip_cached_notch_ || flip_mask != flip_cached_mask_) {
        flip_map_cache_ = computeBeatFlipMap(flip_mask, flip_random);
        flip_cached_notch_ = notch;
        flip_cached_mask_ = flip_mask;
      }
    }

    // Dry vocal tail ducking for Shimmer + Granular clouds
    double tail_duck_gain = 1.0;
    if ((do_shim || do_gran) && fx_duck > 1e-4) {
      double att = 1.0 - std::exp(-1.0 / (0.012 * sr));
      double rel = 1.0 - std::exp(-1.0 / (0.220 * sr));
      for (int i = 0; i < num_samples; ++i) {
        double a = 0.5 * (std::abs(static_cast<double>(audio_in[i][0])) +
                          std::abs(static_cast<double>(audio_in[i][1])));
        dry_env_ += (a > dry_env_ ? att : rel) * (a - dry_env_);
      }
      if (dry_env_ < 1e-6) dry_env_ = 0.0;
      double norm = std::clamp(dry_env_ / 0.055, 0.0, 1.0);
      double target_g = std::pow(10.0, (-7.0 * fx_duck * norm) / 20.0);
      double blk_s = static_cast<double>(num_samples) / sr;
      double sc = (target_g < tail_duck_smooth_)
          ? (1.0 - std::exp(-blk_s / 0.012))
          : (1.0 - std::exp(-blk_s / 0.220));
      tail_duck_smooth_ += sc * (target_g - tail_duck_smooth_);
      tail_duck_gain = tail_duck_smooth_;
    }
    else {
      tail_duck_smooth_ = 1.0;
    }

    // Hoist per-block DSP coefficients
    double param_smooth_a = 1.0 - std::exp(-1.0 / (0.004 * sr)); // ~4ms zipper-free smoother
    double fdn_hp_a = 1.0 - std::exp(-kStudioTwoPi * 220.0 / sr);
    double fdn_lp_a = 1.0 - std::exp(-kStudioTwoPi * 8000.0 / sr);
    double fdn_lfo_inc[4] = {
      kStudioTwoPi * 0.31 / sr,
      kStudioTwoPi * 0.43 / sr,
      kStudioTwoPi * 0.57 / sr,
      kStudioTwoPi * 0.67 / sr
    };
    double fdn_lfo_depth = std::min(12.0 * (sr / 48000.0), 32.0); // +/-0.25ms lush chorus shimmer
    double shim_win = std::clamp(sr * 0.036, 512.0, 2048.0);
    double shim_inc = 1.0 / shim_win; // +12 st => ratio=2.0 => delay decreases at 1.0 sample/sample!

    double gran_period = std::clamp((0.25 / bps) * sr, sr * 0.06, sr * 0.25); // 1/16..1/8 note
    double gran_hp_a = 1.0 - std::exp(-kStudioTwoPi * 240.0 / sr);
    double gran_lp_a = 1.0 - std::exp(-kStudioTwoPi * 9500.0 / sr);

    double beat_samples = sr / bps;
    double beats_per_sample = bps / sr;
    double declick_samples = std::max(16.0, 0.0025 * sr); // 2.5ms cosine de-click

    double wow_inc = kStudioTwoPi * 0.55 / sr;
    double flut_inc = kStudioTwoPi * 5.80 / sr;
    double tape_dc_r = std::clamp(1.0 - (kStudioTwoPi * 10.0 / sr), 0.985, 0.9999);

    double air_sib_att = 1.0 - std::exp(-1.0 / (0.003 * sr));
    double air_sib_rel = 1.0 - std::exp(-1.0 / (0.055 * sr));

    double clip_driven_peak = 0.0;
    double clip_post_peak = 0.0;

    // Reset HIIR states cleanly on clip engage so stale samples never leak
    if (clip_target > 0.01 && !clip_was_active_) {
      clip_hb_l_.reset();
      clip_hb_r_.reset();
      clip_was_active_ = true;
    }
    if (shimmer_target > 1e-4)
      shim_was_active_ = true;
    if (granular_target > 1e-4)
      gran_was_active_ = true;
    if (air_target > 1e-4)
      air_was_active_ = true;

    const int64_t flip_ring_sz = static_cast<int64_t>(flip_ring_l_.size());
    auto sampleFlipVoice = [&](FlipVoice& v, double dry_l, double dry_r, double& out_l, double& out_r) {
      if (v.dry_passthrough) {
        out_l = dry_l;
        out_r = dry_r;
        v.elapsed++;
        return;
      }
      if (v.muted || v.elapsed >= v.length || flip_ring_sz <= 0) {
        out_l = 0.0;
        out_r = 0.0;
        v.elapsed++;
        return;
      }
      int64_t rpos = v.anchor + v.elapsed;
      if (rpos >= flip_ring_sz) rpos -= flip_ring_sz;
      double sl = static_cast<double>(flip_ring_l_[static_cast<size_t>(rpos)]);
      double sr_s = static_cast<double>(flip_ring_r_[static_cast<size_t>(rpos)]);
      int64_t rem = v.length - v.elapsed;
      if (rem < flip_rel_samples && flip_rel_samples > 0) {
        double u = static_cast<double>(rem) / static_cast<double>(flip_rel_samples);
        double env = 0.5 * (1.0 - std::cos(kStudioPi * u));
        sl *= env;
        sr_s *= env;
      }
      out_l = sl;
      out_r = sr_s;
      v.elapsed++;
    };

    auto readFreezeLin = [&](const std::array<float, kFreezeSize>& buf, double pos, int64_t cap_len) -> double {
      if (cap_len <= 1)
        return 0.0;
      double p = pos;
      double cl = static_cast<double>(cap_len);
      if (p < 0.0) p = 0.0;
      if (p >= cl) p = std::fmod(p, cl);
      int64_t i0 = std::clamp<int64_t>(static_cast<int64_t>(std::floor(p)), 0, cap_len - 1);
      int64_t i1 = (i0 + 1 < cap_len) ? (i0 + 1) : 0;
      double frac = p - std::floor(p);
      return static_cast<double>(buf[static_cast<size_t>(i0)]) +
             frac * (static_cast<double>(buf[static_cast<size_t>(i1)]) - static_cast<double>(buf[static_cast<size_t>(i0)]));
    };

    auto dreamRelicPocketContour = [&](double pos, double len) -> double {
      double safe_len = std::max(64.0, len);
      double u = std::clamp(pos / safe_len, 0.0, 1.0);
      double atk_samp = std::min(0.0045 * sr, 0.12 * safe_len);
      double atk = (pos < atk_samp && atk_samp > 1.0)
          ? (0.5 * (1.0 - std::cos(kStudioPi * (pos / atk_samp))))
          : 1.0;

      // Active breath-pocket cutoff: 0.80 default (~20% pocket), tightened down to 0.35 by flip_choke
      double cut_u = std::clamp(0.80 - 0.45 * flip_choke, 0.35, 0.82);
      double dec_start = std::max(0.18, cut_u - 0.16);
      double tail = 1.0;
      if (u >= cut_u) {
        double rem_u = (1.0 - u) / std::max(1e-4, 1.0 - cut_u);
        tail = 0.025 * std::min(1.0, rem_u * 4.0);
      }
      else if (u > dec_start) {
        double g = (u - dec_start) / std::max(1e-4, cut_u - dec_start);
        tail = 0.025 + 0.975 * 0.5 * (1.0 + std::cos(kStudioPi * g));
      }
      return atk * tail;
    };

    for (int i = 0; i < num_samples; ++i) {
      double l = static_cast<double>(audio_in[i][0]);
      double r = static_cast<double>(audio_in[i][1]);
      if (!std::isfinite(l)) l = 0.0;
      if (!std::isfinite(r)) r = 0.0;

      // Smooth per-sample controls
      shim_mix_smooth_ += param_smooth_a * (shimmer_target - shim_mix_smooth_);
      gran_mix_smooth_ += param_smooth_a * (granular_target - gran_mix_smooth_);
      stut_mix_smooth_ += param_smooth_a * (stut_mix_target - stut_mix_smooth_);
      tape_smooth_ += param_smooth_a * (tape_target - tape_smooth_);
      air_smooth_ += param_smooth_a * (air_target - air_smooth_);
      clip_smooth_ += param_smooth_a * ((clip_target > 0.01 ? clip_target : 0.0) - clip_smooth_);

      // --- Engine 3a: Modulated 4-line Hadamard FDN + Quadrature +12 st Shimmer + Allpass Diffuser ---
      double shim_l = 0.0, shim_r = 0.0;
      if (do_shim) {
        auto& sb = *shim_bufs_;
        double d[4];
        for (int k = 0; k < 4; ++k) {
          fdn_lfo_phase_[k] += fdn_lfo_inc[k];
          if (fdn_lfo_phase_[k] >= kStudioTwoPi) fdn_lfo_phase_[k] -= kStudioTwoPi;
          double mod_del = static_cast<double>(fdn_lens_[k]) + fdn_lfo_depth * std::sin(fdn_lfo_phase_[k]);
          double x = readRingCubic(sb.fdn_buf[static_cast<size_t>(k)],
                                   static_cast<double>(fdn_write_[k]) - mod_del);
          // 220 Hz HPF + 8 kHz LPF damping inside tank
          fdn_hp_z_[k] += fdn_hp_a * (x - fdn_hp_z_[k]);
          double hp = x - fdn_hp_z_[k];
          fdn_lp_z_[k] += fdn_lp_a * (hp - fdn_lp_z_[k]);
          d[k] = fdn_lp_z_[k];
        }

        // Feed input + gentle tank recycle into quadrature +12 st dual-Hann pitch shifter
        double tank_l = 0.5 * (d[0] + d[2]);
        double tank_r = 0.5 * (d[1] + d[3]);
        sb.shim_ring_l[static_cast<size_t>(shim_write_ & kShimShiftMask)] = static_cast<float>(0.80 * l + 0.25 * tank_l);
        sb.shim_ring_r[static_cast<size_t>(shim_write_ & kShimShiftMask)] = static_cast<float>(0.80 * r + 0.25 * tank_r);

        shim_phase_ += shim_inc;
        if (shim_phase_ >= 1.0) shim_phase_ -= 1.0;

        // L phases (0, 0.5); R phases offset by +0.25 (quadrature) to kill mono Hann AM flutter!
        double pl1 = shim_phase_;
        double pl2 = (pl1 >= 0.5) ? (pl1 - 0.5) : (pl1 + 0.5);
        double pr1 = pl1 + 0.25;
        if (pr1 >= 1.0) pr1 -= 1.0;
        double pr2 = (pr1 >= 0.5) ? (pr1 - 0.5) : (pr1 + 0.5);

        float wl1 = studioHann(pl1), wl2 = studioHann(pl2);
        float wr1 = studioHann(pr1), wr2 = studioHann(pr2);
        double del_l1 = 8.0 + (1.0 - pl1) * shim_win;
        double del_l2 = 8.0 + (1.0 - pl2) * shim_win;
        double del_r1 = 8.0 + (1.0 - pr1) * shim_win;
        double del_r2 = 8.0 + (1.0 - pr2) * shim_win;

        double oct_l = wl1 * readRingLin(sb.shim_ring_l, static_cast<double>(shim_write_) - del_l1)
                     + wl2 * readRingLin(sb.shim_ring_l, static_cast<double>(shim_write_) - del_l2);
        double oct_r = wr1 * readRingLin(sb.shim_ring_r, static_cast<double>(shim_write_) - del_r1)
                     + wr2 * readRingLin(sb.shim_ring_r, static_cast<double>(shim_write_) - del_r2);
        shim_write_ = (shim_write_ + 1) & kShimShiftMask;

        // 4x4 normalized Hadamard matrix (0.5 * H4) with strictly bounded feedback (0.83) + soft tanh safety
        double fb = 0.83;
        double h0 = 0.5 * (d[0] + d[1] + d[2] + d[3]);
        double h1 = 0.5 * (d[0] - d[1] + d[2] - d[3]);
        double h2 = 0.5 * (d[0] + d[1] - d[2] - d[3]);
        double h3 = 0.5 * (d[0] - d[1] - d[2] + d[3]);

        double in_shim_l = 0.25 * l + 0.60 * oct_l;
        double in_shim_r = 0.25 * r + 0.60 * oct_r;
        double w_in[4] = {
          std::tanh(fb * h0 + in_shim_l),
          std::tanh(fb * h1 + in_shim_r),
          std::tanh(fb * h2 + in_shim_l * 0.90),
          std::tanh(fb * h3 + in_shim_r * 0.90)
        };
        for (int k = 0; k < 4; ++k) {
          sb.fdn_buf[static_cast<size_t>(k)][static_cast<size_t>(fdn_write_[k])] = static_cast<float>(w_in[k]);
          fdn_write_[k] = (fdn_write_[k] + 1) & kFdnMask;
        }

        // 2-stage allpass diffusion smears raw octave shifter grains into velvet stereo cloud
        shim_l = sb.shim_diff_l.process(0.60 * tank_l + 0.35 * oct_l);
        shim_r = sb.shim_diff_r.process(0.60 * tank_r + 0.35 * oct_r);
      }

      // --- Engine 3b: Tempo-Synced 8-Grain Overlapping Hann Granular Halo ---
      double gran_l = 0.0, gran_r = 0.0;
      if (do_gran) {
        gran_bufs_->gran_ring_l[static_cast<size_t>(gran_write_ & kRingMask)] = static_cast<float>(l);
        gran_bufs_->gran_ring_r[static_cast<size_t>(gran_write_ & kRingMask)] = static_cast<float>(r);
        if (gran_filled_ < kRingSize - 64)
          gran_filled_++;

        gran_spawn_accum_ += 1.0;
        double spawn_interval = gran_period * 0.42; // 8-grain dense overlapping cloud
        if (gran_spawn_accum_ >= spawn_interval && gran_filled_ >= 512) {
          gran_spawn_accum_ -= spawn_interval;
          int slot = -1;
          for (int g = 0; g < kNumCloudGrains; ++g) {
            if (!gran_grains_[static_cast<size_t>(g)].active) {
              slot = g;
              break;
            }
          }
          if (slot >= 0) {
            auto& gr = gran_grains_[static_cast<size_t>(slot)];
            // Independent PRNG draws for reverse, +12st halo, drift, length, lookback, and stereo pan!
            double r_rev   = static_cast<double>(nextRand() & 0xFFFFu) / 65535.0;
            double r_halo  = static_cast<double>(nextRand() & 0xFFFFu) / 65535.0;
            double r_drift = static_cast<double>(nextRand() & 0xFFFFu) / 65535.0;
            double r_len   = static_cast<double>(nextRand() & 0xFFFFu) / 65535.0;
            double r_look  = static_cast<double>(nextRand() & 0xFFFFu) / 65535.0;
            double r_pan   = static_cast<double>(nextRand() & 0xFFFFu) / 65535.0;

            bool is_rev = (r_rev < 0.35);   // 35% reverse grains
            bool is_oct = (r_halo < 0.20);  // ~20% +12 st ethereal octave halo grains
            double cents = (r_drift * 2.0 - 1.0) * 7.0;
            double pitch_rate = std::exp2(cents / 1200.0) * (is_oct ? 2.0 : 1.0);
            double max_glen = is_oct ? 14000.0 : 24000.0;
            double glen = std::clamp(gran_period * (1.35 + 0.65 * r_len), 512.0, max_glen);

            // Clamp lookback & grain span strictly inside live captured samples (never reads zeros/stale audio!)
            double avail = static_cast<double>(gran_filled_ - 32);
            if (is_rev) {
              double max_rev_glen = std::max(256.0, (avail - 64.0) / (pitch_rate + 0.15));
              if (glen > max_rev_glen) glen = max_rev_glen;
              if (glen < 256.0) is_rev = false;
            }
            double min_look = is_rev
                ? (64.0 + glen * 0.10)
                : (glen * std::max(1.15, pitch_rate + 0.10) + 64.0);
            if (!is_rev && min_look > avail) {
              // Early warm-up: reduce grain length & fall back to 1x pitch so first grains read live audio cleanly
              is_oct = false;
              pitch_rate = std::exp2(cents / 1200.0);
              glen = std::clamp((avail - 64.0) / 1.15, 256.0, max_glen);
              min_look = glen * 1.15 + 64.0;
            }
            double max_look = is_rev
                ? std::max(min_look, avail - glen * pitch_rate - 32.0)
                : std::max(min_look, std::min(avail, min_look + gran_period * 0.85));
            double lookback = min_look + r_look * std::max(0.0, max_look - min_look);
            if (lookback <= avail && glen >= 256.0) {
              gr.active = true;
              gr.read_pos = static_cast<double>(gran_write_) - lookback;
              gr.rate = is_rev ? -pitch_rate : pitch_rate;
              gr.age = 0.0;
              gr.inv_len = 1.0 / glen;
              double pan = 0.10 + 0.80 * r_pan;
              gr.pan_l = static_cast<float>(std::cos(pan * 0.5 * kStudioPi));
              gr.pan_r = static_cast<float>(std::sin(pan * 0.5 * kStudioPi));
            }
          }
        }

        double sum_gl = 0.0, sum_gr = 0.0, sum_w = 0.0;
        for (int g = 0; g < kNumCloudGrains; ++g) {
          auto& gr = gran_grains_[static_cast<size_t>(g)];
          if (!gr.active)
            continue;
          double u = gr.age * gr.inv_len;
          if (u >= 1.0) {
            gr.active = false;
            continue;
          }
          float w = studioHann(u);
          float sl = readRingLin(gran_bufs_->gran_ring_l, gr.read_pos);
          float sr_s = readRingLin(gran_bufs_->gran_ring_r, gr.read_pos);
          float mono_g = 0.5f * (sl + sr_s);
          sum_gl += w * (0.55 * sl + 0.45 * mono_g * gr.pan_l);
          sum_gr += w * (0.55 * sr_s + 0.45 * mono_g * gr.pan_r);
          sum_w += w;
          gr.read_pos += gr.rate;
          gr.age += 1.0;
        }
        // Always decay HP/LP naturally even when sum_w == 0 (zero filter-state freeze clicks!)
        double raw_gl = (sum_w > 1e-4) ? (sum_gl * (0.75 / std::max(0.85, sum_w))) : 0.0;
        double raw_gr = (sum_w > 1e-4) ? (sum_gr * (0.75 / std::max(0.85, sum_w))) : 0.0;
        gran_hp_l_ += gran_hp_a * (raw_gl - gran_hp_l_);
        gran_hp_r_ += gran_hp_a * (raw_gr - gran_hp_r_);
        gran_lp_l_ += gran_lp_a * ((raw_gl - gran_hp_l_) - gran_lp_l_);
        gran_lp_r_ += gran_lp_a * ((raw_gr - gran_hp_r_) - gran_lp_r_);
        gran_l = gran_lp_l_;
        gran_r = gran_lp_r_;
        gran_write_ += 1;
      }

      // Blend ducked Shimmer + Granular clouds using smoothed mix
      if (do_shim) {
        double g = shim_mix_smooth_ * tail_duck_gain;
        l += g * shim_l;
        r += g * shim_r;
      }
      if (do_gran) {
        double g = gran_mix_smooth_ * tail_duck_gain;
        l += g * gran_l;
        r += g * gran_r;
      }

      // --- Engine 2: Beat-Synced Stutter / Reverse / Tape-Stop / 16-Step Beat Flip ---
      if (do_beat_flip) {
        if (last_stut_mode_ != kModeBeatFlip) {
          last_stut_mode_ = kModeBeatFlip;
          flip_last_step_ = -1;
          flip_xfade_rem_ = 0;
          flip_cur_ = FlipVoice{};
          flip_prev_ = FlipVoice{};
          stut_gate_gain_ = 1.0;
        }

        // Write live post-shimmer/cloud stereo audio into rolling lookback ring
        if (flip_ring_sz > 0) {
          flip_ring_l_[static_cast<size_t>(flip_write_)] = static_cast<float>(l);
          flip_ring_r_[static_cast<size_t>(flip_write_)] = static_cast<float>(r);
        }

        double cur_beat = (transport_valid_ && transport_playing_)
            ? (transport_ppq_ + static_cast<double>(i) * beats_per_sample)
            : (flip_free_beat_ + static_cast<double>(i) * beats_per_sample);
        if (cur_beat < 0.0)
          cur_beat = 0.0;

        // Detect DAW loop-wrap or transport seek so step 0 retriggers cleanly
        if (flip_last_beat_ >= 0.0 && std::abs(cur_beat - flip_last_beat_) > 0.25)
          flip_last_step_ = -1;
        flip_last_beat_ = cur_beat;

        // 1-bar 16th-note grid (0..15) with asymmetric pocket swing on odd steps
        double beat_in_bar = std::fmod(cur_beat, 4.0);
        if (beat_in_bar < 0.0) beat_in_bar += 4.0;
        int pair_idx = std::clamp(static_cast<int>(beat_in_bar * 2.0), 0, 7);
        double pos_in_pair = beat_in_bar - static_cast<double>(pair_idx) * 0.5;
        double split_pt = 0.25 + flip_swing_offset * 0.5;
        int step16 = (pair_idx * 2 + (pos_in_pair >= split_pt ? 1 : 0)) & 15;

        if (step16 != flip_last_step_) {
          flip_last_step_ = step16;
          flip_prev_ = flip_cur_;
          flip_xfade_rem_ = flip_xfade_len;

          int target_slice = flip_map_cache_[static_cast<size_t>(step16)];
          flip_active_step_.store(static_cast<uint32_t>(step16), std::memory_order_relaxed);
          flip_active_slice_.store(target_slice >= 0 ? static_cast<uint32_t>(target_slice) : 16u,
                                   std::memory_order_relaxed);

          if (target_slice < 0) {
            flip_cur_.anchor = 0;
            flip_cur_.elapsed = 0;
            flip_cur_.length = 0;
            flip_cur_.muted = true;
            flip_cur_.dry_passthrough = false;
          }
          else {
            double nom_step_beats = ((step16 & 1) == 0)
                ? (0.25 + flip_swing_offset * 0.5)
                : std::max(0.08, 0.25 - flip_swing_offset * 0.5);
            int64_t step_len = std::max<int64_t>(
                96, static_cast<int64_t>(std::llround(nom_step_beats * beat_samples * flip_gate_frac)));

            double cur_beat_in_loop = std::fmod(cur_beat, flip_loop_beats);
            if (cur_beat_in_loop < 0.0) cur_beat_in_loop += flip_loop_beats;
            double target_beat_in_loop = static_cast<double>(target_slice) * flip_slice_spacing;
            double lookback_beats = cur_beat_in_loop - target_beat_in_loop;
            if (lookback_beats < -1e-4)
              lookback_beats += flip_loop_beats;

            int64_t delay_samples = std::max<int64_t>(0, static_cast<int64_t>(std::llround(lookback_beats * beat_samples)));
            // Clean Bar-1 warm-up: pass dry live audio until the rolling ring has actually captured this slice
            if (delay_samples > flip_total_written_ || delay_samples >= flip_ring_sz - 64) {
              flip_cur_.anchor = 0;
              flip_cur_.elapsed = 0;
              flip_cur_.length = step_len;
              flip_cur_.muted = false;
              flip_cur_.dry_passthrough = true;
            }
            else {
              int64_t anchor = flip_write_ - delay_samples;
              if (anchor < 0) anchor += flip_ring_sz;
              flip_cur_.anchor = anchor;
              flip_cur_.elapsed = 0;
              flip_cur_.length = step_len;
              flip_cur_.muted = false;
              flip_cur_.dry_passthrough = false;
            }
          }
        }

        double st_l = 0.0, st_r = 0.0;
        sampleFlipVoice(flip_cur_, l, r, st_l, st_r);
        if (flip_xfade_rem_ > 0) {
          double pl = 0.0, pr = 0.0;
          sampleFlipVoice(flip_prev_, l, r, pl, pr);
          double u = static_cast<double>(flip_xfade_rem_) / static_cast<double>(flip_xfade_len);
          double w_prev = 0.5 * (1.0 - std::cos(kStudioPi * u));
          st_l = st_l * (1.0 - w_prev) + pl * w_prev;
          st_r = st_r * (1.0 - w_prev) + pr * w_prev;
          flip_xfade_rem_--;
        }

        double in_abs = std::max(std::abs(l), std::abs(r));
        stut_quiet_samples_ = (in_abs < 2.5e-4) ? (stut_quiet_samples_ + 1) : 0;
        double tail_limit = std::max(beat_samples, flip_loop_beats * beat_samples);
        stut_gate_gain_ = (stut_quiet_samples_ <= static_cast<int64_t>(std::lround(tail_limit))) ? 1.0 : 0.0;

        l = l + stut_mix_smooth_ * (st_l - l);
        r = r + stut_mix_smooth_ * (st_r - r);
        stut_last_l_ = l;
        stut_last_r_ = r;

        if (flip_ring_sz > 0) {
          flip_write_++;
          if (flip_write_ >= flip_ring_sz)
            flip_write_ = 0;
          if (flip_total_written_ < flip_ring_sz)
            flip_total_written_++;
        }
      }
      else if (do_stut) {
        // Keep rolling pre-buffer warm with post-shimmer/cloud audio for instant 0.0ms freeze-capture!
        auto& srb = *stut_ring_bufs_;
        srb.stut_ring_l[static_cast<size_t>(stut_write_ & kRingMask)] = static_cast<float>(l);
        srb.stut_ring_r[static_cast<size_t>(stut_write_ & kRingMask)] = static_cast<float>(r);

        double in_abs = std::max(std::abs(l), std::abs(r));
        auto freezeLenForMode = [&](int m) -> double {
          if (m == kModeWarp8) return std::clamp(0.50 * beat_samples, 256.0, static_cast<double>(kFreezeSize));
          if (m == 1)          return std::clamp(0.25 * beat_samples, 256.0, static_cast<double>(kFreezeSize));
          return                      std::clamp(0.125 * beat_samples, 128.0, static_cast<double>(kFreezeSize));
        };

        double st_l = l, st_r = r;

        if (isFreezeWarpMode(stut_mode)) {
          // === HOLD-STACK IMMUTABLE FROZEN-SLICE TIME-WARP ENGINE (1/8 [7], 1/16 [1], 1/32 [2]) ===
          bool was_freeze = isFreezeWarpMode(last_stut_mode_);
          double new_active_len = freezeLenForMode(stut_mode);
          int64_t want_cap = std::clamp<int64_t>(
              static_cast<int64_t>(std::llround(0.50 * beat_samples)), 256, kFreezeSize);

          if (!was_freeze) {
            last_stut_mode_ = stut_mode;
            stut_slice_len_ = new_active_len;
            stut_pos_ = 0.0;
            stut_phrase_samples_ = 0;
            stut_off_fade_rem_ = 0;
            stut_off_src_mode_ = 0;
            stut_swing_parity_ = 0;
            stut_xfade_rem_ = 0;
            leg_xfade_rem_ = 0;
            stut_gate_gain_ = 1.0;
            stut_quiet_samples_ = 0;
            stut_hpf_l_.reset();
            stut_hpf_r_.reset();
            stut_pres_l_.reset();
            stut_pres_r_.reset();
            stut_air_hp_l_.reset();
            stut_air_hp_r_.reset();
            stut_sib_st_.reset();
            stut_sib_env_ = 0.0;

            int64_t avail = std::min<int64_t>(stut_ring_filled_, kRingSize - 64);
            int64_t best_start = -1;
            float best_pk = 0.0f;

            if (avail >= std::max<int64_t>(256, static_cast<int64_t>(std::llround(new_active_len)))) {
              int64_t cap_now = std::min<int64_t>(want_cap, avail);
              int64_t step = std::max<int64_t>(1, cap_now / 64);
              for (int pass = 0; pass < 2; ++pass) {
                int64_t back = (pass == 0) ? cap_now : std::min<int64_t>(avail, cap_now + cap_now / 2);
                int64_t cand_start = stut_write_ - back;
                float pk = 0.0f;
                for (int64_t k = 0; k < cap_now; k += step) {
                  size_t ri = static_cast<size_t>((cand_start + k) & kRingMask);
                  pk = std::max(pk, std::max(std::abs(srb.stut_ring_l[ri]), std::abs(srb.stut_ring_r[ri])));
                }
                if (pk > 1.5e-3f) {
                  best_start = cand_start;
                  best_pk = pk;
                  break;
                }
                if (avail <= cap_now)
                  break;
              }
            }

            if (best_start >= 0 && best_pk > 1.5e-3f) {
              int64_t cap_now = std::min<int64_t>(want_cap, stut_write_ - best_start);
              int64_t max_shift = std::min<int64_t>((cap_now * 3) / 10, std::max<int64_t>(0, (stut_write_ - best_start) - cap_now));
              if (max_shift > 0) {
                float onset_th = best_pk * 0.22f;
                for (int64_t sh = 0; sh <= max_shift; sh += 4) {
                  size_t ri = static_cast<size_t>((best_start + sh) & kRingMask);
                  if (std::max(std::abs(srb.stut_ring_l[ri]), std::abs(srb.stut_ring_r[ri])) >= onset_th) {
                    best_start += sh;
                    break;
                  }
                }
              }
              for (int64_t k = 0; k < cap_now; ++k) {
                size_t ri = static_cast<size_t>((best_start + k) & kRingMask);
                freeze_bufs_->stut_freeze_l[static_cast<size_t>(k)] = srb.stut_ring_l[ri];
                freeze_bufs_->stut_freeze_r[static_cast<size_t>(k)] = srb.stut_ring_r[ri];
              }
              stut_freeze_len_ = cap_now;
              stut_freeze_cap_pos_ = cap_now;
              stut_freeze_valid_ = true;
              stut_freeze_capturing_ = (cap_now < want_cap);
            }
            else {
              stut_freeze_len_ = want_cap;
              stut_freeze_cap_pos_ = 0;
              stut_freeze_valid_ = false;
              stut_freeze_capturing_ = true;
            }
          }
          else if (stut_mode != last_stut_mode_) {
            // === MID-HOLD SPEED SWITCH (1/8 <-> 1/16 <-> 1/32): ZERO RECAPTURE! ===
            double old_len = std::max(128.0, stut_slice_len_);
            stut_prev_pos_ = stut_pos_;
            stut_prev_active_len_ = old_len;
            stut_xfade_rem_ = stut_xfade_len_;
            stut_slice_len_ = new_active_len;
            last_stut_mode_ = stut_mode;
            stut_swing_parity_ = 0;
            if (stut_pos_ >= new_active_len)
              stut_pos_ = std::fmod(stut_pos_, new_active_len);
          }

          if (stut_freeze_capturing_) {
            if (stut_freeze_cap_pos_ > 0 || in_abs > 1.5e-3) {
              if (stut_freeze_cap_pos_ < want_cap && stut_freeze_cap_pos_ < kFreezeSize) {
                freeze_bufs_->stut_freeze_l[static_cast<size_t>(stut_freeze_cap_pos_)] = static_cast<float>(l);
                freeze_bufs_->stut_freeze_r[static_cast<size_t>(stut_freeze_cap_pos_)] = static_cast<float>(r);
                stut_freeze_cap_pos_++;
                if (stut_freeze_valid_)
                  stut_freeze_len_ = stut_freeze_cap_pos_;
              }
              int64_t ready_i = std::max<int64_t>(128, static_cast<int64_t>(std::llround(new_active_len)));
              if (!stut_freeze_valid_ && stut_freeze_cap_pos_ >= ready_i) {
                stut_freeze_len_ = stut_freeze_cap_pos_;
                stut_freeze_valid_ = true;
                stut_pos_ = 0.0;
              }
              if (stut_freeze_cap_pos_ >= want_cap) {
                stut_freeze_len_ = want_cap;
                stut_freeze_capturing_ = false;
              }
            }
          }

          double active_len = new_active_len;
          if (stut_mode == 1 && flip_swing > 1e-4) {
            double sw = 0.28 * flip_swing;
            active_len = std::max(128.0, new_active_len * ((stut_swing_parity_ == 0) ? (1.0 + sw) : (1.0 - sw)));
          }
          if (stut_freeze_valid_ && stut_freeze_len_ >= 64) {
            double eff_len = std::min(active_len, static_cast<double>(stut_freeze_len_));
            if (stut_pos_ >= eff_len) {
              stut_pos_ -= eff_len * std::floor(stut_pos_ / eff_len);
              stut_swing_parity_ ^= 1;
            }
            double cur_env = dreamRelicPocketContour(stut_pos_, eff_len);
            double cur_l = readFreezeLin(freeze_bufs_->stut_freeze_l, stut_pos_, stut_freeze_len_) * cur_env;
            double cur_r = readFreezeLin(freeze_bufs_->stut_freeze_r, stut_pos_, stut_freeze_len_) * cur_env;
            stut_pos_ += 1.0;

            if (stut_xfade_rem_ > 0) {
              double prev_eff = std::min(stut_prev_active_len_, static_cast<double>(stut_freeze_len_));
              if (stut_prev_pos_ >= prev_eff)
                stut_prev_pos_ -= prev_eff * std::floor(stut_prev_pos_ / prev_eff);
              double prev_env = dreamRelicPocketContour(stut_prev_pos_, prev_eff);
              double pl = readFreezeLin(freeze_bufs_->stut_freeze_l, stut_prev_pos_, stut_freeze_len_) * prev_env;
              double pr = readFreezeLin(freeze_bufs_->stut_freeze_r, stut_prev_pos_, stut_freeze_len_) * prev_env;
              stut_prev_pos_ += 1.0;

              double u = static_cast<double>(stut_xfade_rem_) / static_cast<double>(std::max(1, stut_xfade_len_));
              double w_prev = 0.5 * (1.0 - std::cos(kStudioPi * u));
              cur_l = cur_l * (1.0 - w_prev) + pl * w_prev;
              cur_r = cur_r * (1.0 - w_prev) + pr * w_prev;
              stut_xfade_rem_--;
            }

            if (stut_clean >= 0.999) {
              // Full-range wide stereo clean stutter (bypasses 250 Hz HPF & -10 dB side collapse)
              st_l = cur_l;
              st_r = cur_r;
            }
            else {
              // === Dream Relic "Addictively Popping" Wet Stutter Polish (default stut_clean == 0) ===
              double wl = stut_hpf_cf_.process(cur_l, stut_hpf_l_);
              double wr = stut_hpf_cf_.process(cur_r, stut_hpf_r_);
              wl = stut_pres_cf_.process(wl, stut_pres_l_);
              wr = stut_pres_cf_.process(wr, stut_pres_r_);
              double wm = 0.5 * (wl + wr);
              double wsib = std::abs(stut_sib_cf_.process(wm, stut_sib_st_));
              stut_sib_env_ += (wsib > stut_sib_env_ ? air_sib_att : air_sib_rel) * (wsib - stut_sib_env_);
              double wsib_guard = 1.0 / (1.0 + 8.5 * stut_sib_env_);
              double wair_l = stut_air_hp_cf_.process(wl, stut_air_hp_l_);
              double wair_r = stut_air_hp_cf_.process(wr, stut_air_hp_r_);
              wl += 0.34 * wsib_guard * wair_l;
              wr += 0.34 * wsib_guard * wair_r;
              constexpr double kGlueDrive = 1.30;
              const double kGlueInv = 1.0 / std::tanh(kGlueDrive);
              wl = std::tanh(wl * kGlueDrive) * kGlueInv;
              wr = std::tanh(wr * kGlueDrive) * kGlueInv;
              double mid_f = 0.5 * (wl + wr);
              double side_f = 0.5 * (wl - wr) * 0.32;
              double pol_l = mid_f + side_f;
              double pol_r = mid_f - side_f;
              st_l = pol_l + stut_clean * (cur_l - pol_l);
              st_r = pol_r + stut_clean * (cur_r - pol_r);
            }
          }
          else {
            double g = dreamRelicPocketContour(static_cast<double>(stut_freeze_cap_pos_), active_len);
            st_l = l * g;
            st_r = r * g;
          }
        }
        else {
          // === ROLL / REVERSE / TAPE-STOP ENGINE (modes 3, 4, 5) WITH 4ms DUAL-READHEAD XFADES ===
          bool audio_onset = (in_abs > 1.5e-3 && stut_quiet_samples_ > static_cast<int64_t>(0.035 * sr));
          if (i == 0 && note_trig)
            stut_quiet_samples_ = 0;
          else
            stut_quiet_samples_ = (in_abs < 2.5e-4) ? (stut_quiet_samples_ + 1) : 0;

          int64_t phrase_len = static_cast<int64_t>(std::lround(
              (stut_mode == 4 ? 0.50 : 2.0) * beat_samples));
          phrase_len = std::max<int64_t>(256, phrase_len);

          bool relatch = (stut_mode != last_stut_mode_) ||
                         (i == 0 && note_trig) ||
                         audio_onset ||
                         (stut_phrase_samples_ >= phrase_len);

          if (relatch) {
            bool same_mode_wrap = (last_stut_mode_ == stut_mode) && (stut_mode == 3 || stut_mode == 4);
            if (same_mode_wrap) {
              // Snapshot outgoing readhead for click-free 4ms dual-readhead relatch crossfade!
              leg_prev_start_ = stut_slice_start_;
              leg_prev_pos_ = stut_pos_;
              leg_prev_len_ = (stut_mode == 3 && stut_roll_last_len_ > 64.0)
                  ? stut_roll_last_len_
                  : std::max(128.0, stut_slice_len_);
              leg_prev_rev_ = (stut_mode == 4);
              leg_prev_live_ = (stut_mode == 4 && stut_rev_in_seed_);
              leg_xfade_rem_ = stut_xfade_len_;
            }
            else {
              leg_xfade_rem_ = 0;
            }

            bool fresh_engage = (last_stut_mode_ == 0 && stut_mode > 0);
            last_stut_mode_ = stut_mode;
            stut_freeze_valid_ = false;
            stut_freeze_capturing_ = false;
            stut_xfade_rem_ = 0;
            stut_pos_ = 0.0;
            stut_cycle_pos_ = 0.0;
            tape_stop_phase_ = 0.0;
            tape_stop_lp_l_ = l;
            tape_stop_lp_r_ = r;
            stut_phrase_samples_ = 0;
            stut_off_fade_rem_ = 0;
            stut_off_src_mode_ = 0;
            stut_swing_parity_ = 0;
            stut_roll_last_len_ = 0.0;
            stut_rev_in_seed_ = true;
            if (stut_mode == 3)      stut_slice_len_ = std::clamp(0.50 * beat_samples, 256.0, 48000.0);
            else if (stut_mode == 4) stut_slice_len_ = std::clamp(0.50 * beat_samples, 256.0, 48000.0);
            else                     stut_slice_len_ = std::clamp(2.0 * beat_samples, 1024.0, 96000.0);

            int64_t lookback_i = std::max<int64_t>(64, static_cast<int64_t>(std::lround(stut_slice_len_)));
            bool latched_prebuf = false;
            if (fresh_engage && (stut_mode == 3 || stut_mode == 4) && !(i == 0 && note_trig) &&
                stut_ring_filled_ >= lookback_i) {
              float pre_pk = 0.0f;
              int64_t step = std::max<int64_t>(1, lookback_i / 64);
              for (int64_t k = 1; k <= lookback_i; k += step) {
                size_t ri = static_cast<size_t>((stut_write_ - k) & kRingMask);
                pre_pk = std::max(pre_pk, std::max(std::abs(srb.stut_ring_l[ri]), std::abs(srb.stut_ring_r[ri])));
              }
              if (pre_pk > 1.5e-3f) {
                stut_slice_start_ = stut_write_ - lookback_i;
                stut_gate_gain_ = 1.0;
                stut_quiet_samples_ = 0;
                stut_rev_in_seed_ = false;
                latched_prebuf = true;
              }
            }
            if (!latched_prebuf) {
              stut_slice_start_ = stut_write_;
              if ((i == 0 && note_trig) || audio_onset || in_abs >= 2.5e-4)
                stut_gate_gain_ = 1.0;
            }
          }

          auto gateContour = [&](double pos, double len) -> double {
            double u = pos / std::max(1.0, len);
            double gate = 1.0;
            if (u > 0.76 && u < 0.95) {
              double g = (u - 0.76) / 0.19;
              gate = 0.12 + 0.88 * 0.5 * (1.0 + std::cos(kStudioPi * g));
            }
            else if (u >= 0.95) {
              double g = std::clamp((u - 0.95) / 0.05, 0.0, 1.0);
              gate = 0.12 + 0.88 * g;
            }
            return gate;
          };

          double gate_att = 1.0 - std::exp(-1.0 / (0.002 * sr));
          double gate_rel = 1.0 - std::exp(-1.0 / (0.025 * sr));
          double active_len_for_gate = std::max(128.0, stut_slice_len_);
          double gate_target = (stut_quiet_samples_ <= static_cast<int64_t>(std::lround(active_len_for_gate))) ? 1.0 : 0.0;
          stut_gate_gain_ += (gate_target > stut_gate_gain_ ? gate_att : gate_rel) * (gate_target - stut_gate_gain_);
          if (stut_gate_gain_ < 1e-4 && gate_target == 0.0)
            stut_gate_gain_ = 0.0;

          int64_t live_pos = stut_write_ - stut_slice_start_;
          if (stut_mode == 3) {
            // 3 = ACCEL ROLL (1/8 -> 1/16 -> 1/32 over 2 beats) with 4ms speed-step crossfade
            double cycle_len = std::max(1024.0, 2.0 * beat_samples);
            double frac = std::fmod(stut_cycle_pos_, cycle_len) / cycle_len;
            double active_len = std::clamp(0.50 * beat_samples, 256.0, 48000.0);
            if (frac >= 0.70)      active_len = std::clamp(0.125 * beat_samples, 128.0, 24000.0);
            else if (frac >= 0.35) active_len = std::clamp(0.25 * beat_samples, 192.0, 32000.0);
            stut_cycle_pos_ += 1.0;

            int64_t active_i = std::max<int64_t>(64, static_cast<int64_t>(std::lround(active_len)));
            if (live_pos < active_i) {
              double g = gateContour(static_cast<double>(live_pos), active_len);
              st_l = l * g;
              st_r = r * g;
              stut_pos_ = 0.0;
              stut_roll_last_len_ = active_len;
            }
            else {
              if (stut_roll_last_len_ > 64.0 && std::abs(active_len - stut_roll_last_len_) > 1.0) {
                // Click-free 4ms crossfade on 1/8->1/16 and 1/16->1/32 acceleration boundaries!
                leg_prev_start_ = stut_slice_start_;
                leg_prev_pos_ = stut_pos_;
                leg_prev_len_ = stut_roll_last_len_;
                leg_prev_rev_ = false;
                leg_prev_live_ = false;
                leg_xfade_rem_ = stut_xfade_len_;
              }
              stut_roll_last_len_ = active_len;

              if (stut_pos_ >= active_len)
                stut_pos_ -= active_len * std::floor(stut_pos_ / active_len);
              double rp = static_cast<double>(stut_slice_start_) + stut_pos_;
              st_l = readRingLin(srb.stut_ring_l, rp);
              st_r = readRingLin(srb.stut_ring_r, rp);

              double fade = gateContour(stut_pos_, active_len);
              if (stut_pos_ < declick_samples)
                fade *= 0.5 * (1.0 - std::cos(kStudioPi * (stut_pos_ / declick_samples)));
              else if (stut_pos_ > active_len - declick_samples)
                fade *= 0.5 * (1.0 - std::cos(kStudioPi * ((active_len - stut_pos_) / declick_samples)));
              st_l *= fade * stut_gate_gain_;
              st_r *= fade * stut_gate_gain_;
              stut_pos_ += 1.0;
            }
          }
          else if (stut_mode == 4) {
            // 4 = REVERSE 1/2-BEAT with 4ms dual-readhead crossfade at seed->reverse & relatch
            double active_len = std::clamp(0.50 * beat_samples, 256.0, 48000.0);
            double seed_len = std::clamp(0.25 * beat_samples, 256.0, 24000.0);
            int64_t seed_i = std::max<int64_t>(64, static_cast<int64_t>(std::lround(seed_len)));
            if (live_pos < seed_i) {
              stut_rev_in_seed_ = true;
              double u = static_cast<double>(live_pos) / seed_len;
              double swell = 0.25 + 0.75 * u;
              st_l = l * swell;
              st_r = r * swell;
              stut_pos_ = 0.0;
            }
            else {
              if (stut_rev_in_seed_) {
                stut_rev_in_seed_ = false;
                leg_prev_live_ = true;
                leg_prev_rev_ = false;
                leg_xfade_rem_ = stut_xfade_len_;
              }
              double rev_span = std::min(active_len, static_cast<double>(live_pos));
              if (stut_pos_ >= rev_span)
                stut_pos_ = 0.0;
              double rp = static_cast<double>(stut_slice_start_) + std::max(0.0, rev_span - 1.0 - stut_pos_);
              st_l = readRingLin(srb.stut_ring_l, rp);
              st_r = readRingLin(srb.stut_ring_r, rp);

              double fade = 1.0;
              if (stut_pos_ < declick_samples)
                fade = 0.5 * (1.0 - std::cos(kStudioPi * (stut_pos_ / declick_samples)));
              else if (stut_pos_ > rev_span - declick_samples)
                fade = 0.5 * (1.0 - std::cos(kStudioPi * ((rev_span - stut_pos_) / declick_samples)));
              st_l *= fade * stut_gate_gain_;
              st_r *= fade * stut_gate_gain_;
              stut_pos_ += 1.0;
            }
          }
          else if (stut_mode == 5) {
            // 5 = TAPE STOP 1/2-BAR (0.0 ms start on noteOn/relatch + quadratic pitch dive + 12kHz->300Hz LPF)
            double cycle_len = std::clamp(2.0 * beat_samples, 2048.0, 96000.0);
            double stop_len = cycle_len * 0.80;
            if (stut_cycle_pos_ < stop_len) {
              double u = stut_cycle_pos_ / stop_len;
              double speed = (1.0 - u) * (1.0 - u);
              double rp = std::min(static_cast<double>(stut_write_),
                                   static_cast<double>(stut_slice_start_) + tape_stop_phase_);
              double raw_l = readRingLin(srb.stut_ring_l, rp);
              double raw_r = readRingLin(srb.stut_ring_r, rp);
              tape_stop_phase_ += speed;

              double fc = 300.0 + 11700.0 * speed;
              double lp_a = std::clamp(1.0 - std::exp(-kStudioTwoPi * fc / sr), 0.02, 0.98);
              tape_stop_lp_l_ += lp_a * (raw_l - tape_stop_lp_l_);
              tape_stop_lp_r_ += lp_a * (raw_r - tape_stop_lp_r_);

              double fade = 1.0;
              double tail_fade = std::max(32.0, 0.008 * sr);
              if (stut_cycle_pos_ > stop_len - tail_fade)
                fade = std::clamp((stop_len - stut_cycle_pos_) / tail_fade, 0.0, 1.0);
              st_l = tape_stop_lp_l_ * fade * stut_gate_gain_;
              st_r = tape_stop_lp_r_ * fade * stut_gate_gain_;
            }
            else {
              double rec_u = (stut_cycle_pos_ - stop_len) / std::max(1.0, cycle_len - stop_len);
              double rec_fade = (rec_u < 0.15) ? (rec_u / 0.15) : 1.0;
              st_l = l * rec_fade * stut_gate_gain_;
              st_r = r * rec_fade * stut_gate_gain_;
            }
            stut_cycle_pos_ += 1.0;
          }

          // Blend outgoing Mode 3/4 readhead during 4ms dual-readhead crossfade
          if (leg_xfade_rem_ > 0 && (stut_mode == 3 || stut_mode == 4)) {
            double pl = l, pr = r;
            if (!leg_prev_live_) {
              double plen = std::max(128.0, leg_prev_len_);
              if (leg_prev_pos_ >= plen)
                leg_prev_pos_ -= plen * std::floor(leg_prev_pos_ / plen);
              double rp = leg_prev_rev_
                  ? (static_cast<double>(leg_prev_start_) + std::max(0.0, plen - 1.0 - leg_prev_pos_))
                  : (static_cast<double>(leg_prev_start_) + leg_prev_pos_);
              pl = readRingLin(srb.stut_ring_l, rp) * stut_gate_gain_;
              pr = readRingLin(srb.stut_ring_r, rp) * stut_gate_gain_;
              leg_prev_pos_ += 1.0;
            }
            double u = static_cast<double>(leg_xfade_rem_) / static_cast<double>(std::max(1, stut_xfade_len_));
            double w_prev = 0.5 * (1.0 - std::cos(kStudioPi * u));
            st_l = st_l * (1.0 - w_prev) + pl * w_prev;
            st_r = st_r * (1.0 - w_prev) + pr * w_prev;
            leg_xfade_rem_--;
          }
        }

        l = l + stut_mix_smooth_ * (st_l - l);
        r = r + stut_mix_smooth_ * (st_r - r);
        stut_last_l_ = l;
        stut_last_r_ = r;
        stut_phrase_samples_ += 1;
        stut_write_ += 1;
        stut_ring_filled_ = std::min<int64_t>(kRingSize, stut_ring_filled_ + 1);
      }
      else {
        // Keep rolling pre-buffer warm even while stutter is OFF so pressing pad starts at 0.0ms!
        if (stut_ring_bufs_) {
          stut_ring_bufs_->stut_ring_l[static_cast<size_t>(stut_write_ & kRingMask)] = static_cast<float>(l);
          stut_ring_bufs_->stut_ring_r[static_cast<size_t>(stut_write_ & kRingMask)] = static_cast<float>(r);
          stut_write_ += 1;
          stut_ring_filled_ = std::min<int64_t>(kRingSize, stut_ring_filled_ + 1);
        }
        if (stut_off_fade_rem_ > 0) {
          // Live continuing wet-to-dry cosine release fade (zero DC-frozen step click across all modes!)
          double wet_l = stut_last_l_;
          double wet_r = stut_last_r_;
          if (freeze_bufs_ && isFreezeWarpMode(stut_off_src_mode_) && stut_freeze_valid_ && stut_freeze_len_ >= 64) {
            double eff_len = std::min(std::max(128.0, stut_slice_len_), static_cast<double>(stut_freeze_len_));
            if (stut_pos_ >= eff_len)
              stut_pos_ -= eff_len * std::floor(stut_pos_ / eff_len);
            double env = dreamRelicPocketContour(stut_pos_, eff_len);
            wet_l = readFreezeLin(freeze_bufs_->stut_freeze_l, stut_pos_, stut_freeze_len_) * env;
            wet_r = readFreezeLin(freeze_bufs_->stut_freeze_r, stut_pos_, stut_freeze_len_) * env;
            stut_pos_ += 1.0;
          }
          else if (stut_off_src_mode_ == kModeBeatFlip && flip_ring_sz > 0) {
            sampleFlipVoice(flip_cur_, l, r, wet_l, wet_r);
          }
          else {
            stut_last_l_ *= 0.94;
            stut_last_r_ *= 0.94;
            wet_l = stut_last_l_;
            wet_r = stut_last_r_;
          }
          double u = static_cast<double>(stut_off_fade_rem_) / static_cast<double>(std::max(1, stut_off_fade_len_));
          double w = 0.5 * (1.0 - std::cos(kStudioPi * u));
          l = l + w * (wet_l - l);
          r = r + w * (wet_r - r);
          stut_off_fade_rem_ -= 1;
          if (stut_off_fade_rem_ <= 0) {
            stut_freeze_valid_ = false;
            stut_off_src_mode_ = 0;
          }
        }
      }

      // --- Engine 4a: Unity-RMS 4-Point Hermite Cubic Tape Drift & Warmth (Pre-NovaOutputBus!) ---
      if (do_tape) {
        if (!tape_was_active_) {
          // Pre-seed delay history with live sample & ramp engage fade for 100% click-free engage
          tape_buf_l_.fill(static_cast<float>(l));
          tape_buf_r_.fill(static_cast<float>(r));
          tape_lp_l_ = l;
          tape_lp_r_ = r;
          tape_dc_x_l_ = tape_dc_y_l_ = 0.0;
          tape_dc_x_r_ = tape_dc_y_r_ = 0.0;
          tape_engage_fade_rem_ = tape_engage_fade_len_;
          tape_was_active_ = true;
        }
        tape_buf_l_[static_cast<size_t>(tape_write_ & kTapeBufMask)] = static_cast<float>(l);
        tape_buf_r_[static_cast<size_t>(tape_write_ & kTapeBufMask)] = static_cast<float>(r);

        wow_phase_ += wow_inc;
        if (wow_phase_ >= kStudioTwoPi) wow_phase_ -= kStudioTwoPi;
        flutter_phase_ += flut_inc;
        if (flutter_phase_ >= kStudioTwoPi) flutter_phase_ -= kStudioTwoPi;

        double tw = tape_smooth_;
        double tape_max_delay = 0.00030 * sr * tw; // <= 0.30 ms
        double mod_l = 0.5 + 0.35 * std::sin(wow_phase_) + 0.15 * std::sin(flutter_phase_);
        double mod_r = 0.5 + 0.35 * std::sin(wow_phase_ + 0.25) + 0.15 * std::sin(flutter_phase_ + 0.40);
        // Min delay 3.0 samples guarantees 4-point Hermite cubic (i0-1..i0+2) never reads unwritten future sample!
        double del_l = 3.0 + mod_l * tape_max_delay;
        double del_r = 3.0 + mod_r * tape_max_delay;

        double tl = readRingCubic(tape_buf_l_, static_cast<double>(tape_write_) - del_l);
        double tr = readRingCubic(tape_buf_r_, static_cast<double>(tape_write_) - del_r);
        tape_write_ = (tape_write_ + 1) & kTapeBufMask;

        // Unity-RMS calibrated (+/-0.3 dB @ -14 dBFS) warm asymmetric even+odd tape saturation + 10 Hz DC block
        double drive = 1.0 + 1.45 * tw;
        double bias = 0.075 * tw;
        double tb = bias - (bias * bias * bias) * (1.0 / 3.0); // |bias|<=0.075 -> <2e-7 error vs tanh(bias)
        double sech2 = std::max(0.5, 1.0 - tb * tb);
        double inv_gain = (1.0 + 0.12 * tw) / (drive * sech2);

        double sat_l = (std::tanh(tl * drive + bias) - tb) * inv_gain;
        double sat_r = (std::tanh(tr * drive + bias) - tb) * inv_gain;
        double dc_l = sat_l - tape_dc_x_l_ + tape_dc_r * tape_dc_y_l_;
        tape_dc_x_l_ = sat_l;
        tape_dc_y_l_ = dc_l;
        double dc_r = sat_r - tape_dc_x_r_ + tape_dc_r * tape_dc_y_r_;
        tape_dc_x_r_ = sat_r;
        tape_dc_y_r_ = dc_r;

        double bl_l = tl + tw * (dc_l - tl);
        double bl_r = tr + tw * (dc_r - tr);

        double tape_lp_a = 1.0 - std::exp(-kStudioTwoPi * (18500.0 - 7500.0 * tw) / sr);
        tape_lp_l_ += tape_lp_a * (bl_l - tape_lp_l_);
        tape_lp_r_ += tape_lp_a * (bl_r - tape_lp_r_);
        double wet_tl = tl + tw * (tape_lp_l_ - tl);
        double wet_tr = tr + tw * (tape_lp_r_ - tr);

        if (tape_engage_fade_rem_ > 0) {
          double u = 1.0 - static_cast<double>(tape_engage_fade_rem_) / static_cast<double>(std::max(1, tape_engage_fade_len_));
          double wf = 0.5 * (1.0 - std::cos(kStudioPi * u));
          l = l + wf * (wet_tl - l);
          r = r + wf * (wet_tr - r);
          tape_engage_fade_rem_--;
        }
        else {
          l = wet_tl;
          r = wet_tr;
        }
      }

      // --- Engine 4b: Sibilance-Safe In-Band 2nd-Harmonic Air Exciter (Zero Nyquist Aliasing!) ---
      if (do_air) {
        double m = 0.5 * (l + r);
        double sib = std::abs(air_sib_cf_.process(m, air_sib_st_));
        air_sib_env_ += (sib > air_sib_env_ ? air_sib_att : air_sib_rel) * (sib - air_sib_env_);
        double sib_guard = 1.0 / (1.0 + 7.5 * air_sib_env_);

        // 1) In-band 2nd-harmonic sparkle: 3.4-9.8 kHz BP -> soft-bounded x^2 -> 7.5 kHz HPF
        //    (2*f lands at 7-19.6 kHz, 100% below Nyquist; HPF strips source, DC, and difference tones!)
        double bpl = air_ex_bp_cf_.process(l, air_ex_bp_l_);
        double bpr = air_ex_bp_cf_.process(r, air_ex_bp_r_);
        double bsl = bpl / (1.0 + std::abs(bpl));
        double bsr = bpr / (1.0 + std::abs(bpr));
        double h2l = air_hp_cf_.process(bsl * bsl, air_h2_hp_l_);
        double h2r = air_hp_cf_.process(bsr * bsr, air_h2_hp_r_);

        // 2) Clean linear Maag-style >7.5 kHz air sheen
        double cll = air_hp_cf_.process(l, air_hp_l_);
        double clr = air_hp_cf_.process(r, air_hp_r_);

        double g = air_smooth_ * sib_guard;
        l += g * (0.48 * cll + 1.45 * h2l);
        r += g * (0.48 * clr + 1.45 * h2r);
      }

      // --- Engine 4c: True 2x Polyphase Allpass Halfband IIR -0.30 dBFS Soft Clipper ---
      float out_l = static_cast<float>(l);
      float out_r = static_cast<float>(r);
      if (do_clip) {
        double c_drive = 1.0 + 1.8 * clip_smooth_;
        double s0_l, s1_l, s0_r, s1_r;
        clip_hb_l_.upsample(l, s0_l, s1_l);
        clip_hb_r_.upsample(r, s0_r, s1_r);

        double c0_l = softClip2xSample(s0_l, c_drive);
        double c1_l = softClip2xSample(s1_l, c_drive);
        double c0_r = softClip2xSample(s0_r, c_drive);
        double c1_r = softClip2xSample(s1_r, c_drive);

        double raw_l = clip_hb_l_.downsample(c0_l, c1_l);
        double raw_r = clip_hb_r_.downsample(c0_r, c1_r);

        out_l = softSafetyCeiling(raw_l);
        out_r = softSafetyCeiling(raw_r);

        // Smooth phase-aligned wet->dry crossfade as soft clip ramps off to 0
        if (clip_target <= 0.01 && clip_smooth_ < 0.02) {
          float cm = static_cast<float>(std::clamp(clip_smooth_ / 0.02, 0.0, 1.0));
          out_l = static_cast<float>(l) + cm * (out_l - static_cast<float>(l));
          out_r = static_cast<float>(r) + cm * (out_r - static_cast<float>(r));
        }

        double in_drv = std::max(std::abs(l), std::abs(r)) * c_drive;
        double post_pk = std::max(std::abs(static_cast<double>(out_l)), std::abs(static_cast<double>(out_r)));
        if (in_drv > clip_driven_peak) clip_driven_peak = in_drv;
        if (post_pk > clip_post_peak) clip_post_peak = post_pk;
      }

      audio_out[i] = poly_float(out_l, out_r, 0.0f, 0.0f);
    }

    // Flush any stage that finished ramping back to 0 so stale audio never leaks on future re-engage!
    if (shimmer_target <= 1e-4 && shim_mix_smooth_ <= 1e-4 && shim_was_active_)
      flushShimmer();
    if (granular_target <= 1e-4 && gran_mix_smooth_ <= 1e-4 && gran_was_active_)
      flushGranular();
    if (tape_target <= 1e-4 && tape_smooth_ <= 1e-4 && tape_was_active_)
      flushTape();
    if (air_target <= 1e-4 && air_smooth_ <= 1e-4 && air_was_active_)
      flushAir();
    if (clip_target <= 0.01 && clip_smooth_ <= 1e-4 && clip_was_active_)
      flushClip();
    else {
      float gr_db = 0.0f;
      if (do_clip && clip_driven_peak > kSoftClipKnee && clip_post_peak > 1e-6) {
        gr_db = static_cast<float>(std::clamp(20.0 * std::log10(clip_driven_peak / clip_post_peak), 0.0, 12.0));
      }
      last_soft_clip_gr_db_.store(gr_db, std::memory_order_relaxed);
      if (telemetry_)
        telemetry_->soft_clip_gr_db.store(gr_db, std::memory_order_relaxed);
    }

    auto flush = [](BiquadSt& st) noexcept {
      if (std::abs(st.z1) < kStudioEps) st.z1 = 0.0;
      if (std::abs(st.z2) < kStudioEps) st.z2 = 0.0;
    };
    if (do_beat_flip)
      flip_free_beat_ += static_cast<double>(num_samples) * beats_per_sample;
    flush(air_hp_l_);
    flush(air_hp_r_);
    flush(air_ex_bp_l_);
    flush(air_ex_bp_r_);
    flush(air_h2_hp_l_);
    flush(air_h2_hp_r_);
    flush(air_sib_st_);
    flush(stut_hpf_l_);
    flush(stut_hpf_r_);
    flush(stut_pres_l_);
    flush(stut_pres_r_);
    flush(stut_air_hp_l_);
    flush(stut_air_hp_r_);
    flush(stut_sib_st_);
    stut_tail_active_.store(do_stut && (isFreezeWarpMode(stut_mode) ? stut_freeze_valid_ : (stut_gate_gain_ > 1e-3)),
                            std::memory_order_relaxed);
  }

} // namespace vital
