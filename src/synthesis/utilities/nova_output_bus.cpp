/* NOVA Synth Producer Output Bus (GPLv3) */

#include "nova_output_bus.h"
#include "nova_fx_telemetry.h"
#include "nova_sidechain_bus.h"

#include <algorithm>
#include <cmath>

namespace vital {

  namespace {
    constexpr double kBusTwoPi = 6.28318530717958647692;
    constexpr double kBusPiD = 3.14159265358979323846;
    constexpr double kBusBypassHz = 5.0;
    constexpr double kBusDenormalEps = 1e-24;
    constexpr double kKickDetectHz = 140.0;
    constexpr double kScLowShelfHz = 150.0;
    constexpr double kVoxBandFreqs[3] = { 420.0, 1950.0, 6200.0 };
    constexpr double kVoxDetQ[3]      = { 1.35,  1.20,   1.35 };
    constexpr double kVoxEqQ[3]       = { 1.05,  0.90,   1.10 };
    constexpr double kVoxBandScale[3] = { 0.70,  1.00,   0.65 };
  } // namespace

  void NovaOutputBus::BiquadCoeffs::setHighPass(double freq_hz, double sample_rate, double q) {
    double sr = std::max(8000.0, sample_rate);
    double fc = std::clamp(freq_hz, 5.0, sr * 0.45);
    double w0 = kBusTwoPi * fc / sr;
    double cos_w0 = std::cos(w0);
    double sin_w0 = std::sin(w0);
    double alpha = sin_w0 / (2.0 * q);
    double a0 = 1.0 + alpha;
    double inv_a0 = 1.0 / a0;

    b0 = ((1.0 + cos_w0) * 0.5) * inv_a0;
    b1 = -(1.0 + cos_w0) * inv_a0;
    b2 = b0;
    a1 = (-2.0 * cos_w0) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void NovaOutputBus::BiquadCoeffs::setLowPass(double freq_hz, double sample_rate, double q) {
    double sr = std::max(8000.0, sample_rate);
    double fc = std::clamp(freq_hz, 20.0, sr * 0.45);
    double w0 = kBusTwoPi * fc / sr;
    double cos_w0 = std::cos(w0);
    double sin_w0 = std::sin(w0);
    double alpha = sin_w0 / (2.0 * q);
    double a0 = 1.0 + alpha;
    double inv_a0 = 1.0 / a0;

    b0 = ((1.0 - cos_w0) * 0.5) * inv_a0;
    b1 = (1.0 - cos_w0) * inv_a0;
    b2 = b0;
    a1 = (-2.0 * cos_w0) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void NovaOutputBus::BiquadCoeffs::setBandPass(double freq_hz, double sample_rate, double q) {
    double sr = std::max(8000.0, sample_rate);
    double fc = std::clamp(freq_hz, 40.0, sr * 0.45);
    double w0 = kBusTwoPi * fc / sr;
    double cos_w0 = std::cos(w0);
    double sin_w0 = std::sin(w0);
    double alpha = sin_w0 / (2.0 * q);
    double a0 = 1.0 + alpha;
    double inv_a0 = 1.0 / a0;

    b0 = alpha * inv_a0;
    b1 = 0.0;
    b2 = -alpha * inv_a0;
    a1 = (-2.0 * cos_w0) * inv_a0;
    a2 = (1.0 - alpha) * inv_a0;
  }

  void NovaOutputBus::BiquadCoeffs::setPeakingEq(double freq_hz, double sample_rate, double q, double gain_db) {
    double sr = std::max(8000.0, sample_rate);
    double fc = std::clamp(freq_hz, 40.0, sr * 0.45);
    double A = std::pow(10.0, gain_db / 40.0);
    double w0 = kBusTwoPi * fc / sr;
    double cos_w0 = std::cos(w0);
    double sin_w0 = std::sin(w0);
    double alpha = sin_w0 / (2.0 * q);
    double a0 = 1.0 + alpha / A;
    double inv_a0 = 1.0 / a0;

    b0 = (1.0 + alpha * A) * inv_a0;
    b1 = (-2.0 * cos_w0) * inv_a0;
    b2 = (1.0 - alpha * A) * inv_a0;
    a1 = (-2.0 * cos_w0) * inv_a0;
    a2 = (1.0 - alpha / A) * inv_a0;
  }

  void NovaOutputBus::BiquadCoeffs::setLowShelf(double freq_hz, double sample_rate, double slope, double gain_db) {
    double sr = std::max(8000.0, sample_rate);
    double fc = std::clamp(freq_hz, 30.0, sr * 0.45);
    double A = std::pow(10.0, gain_db / 40.0);
    double w0 = kBusTwoPi * fc / sr;
    double cos_w0 = std::cos(w0);
    double sin_w0 = std::sin(w0);
    double s = std::clamp(slope, 0.2, 1.5);
    double alpha = (sin_w0 * 0.5) * std::sqrt(std::max(0.01, (A + 1.0 / A) * (1.0 / s - 1.0) + 2.0));
    double two_sqrtA_alpha = 2.0 * std::sqrt(A) * alpha;

    double a0 = (A + 1.0) + (A - 1.0) * cos_w0 + two_sqrtA_alpha;
    double inv_a0 = 1.0 / a0;
    b0 = (A * ((A + 1.0) - (A - 1.0) * cos_w0 + two_sqrtA_alpha)) * inv_a0;
    b1 = (2.0 * A * ((A - 1.0) - (A + 1.0) * cos_w0)) * inv_a0;
    b2 = (A * ((A + 1.0) - (A - 1.0) * cos_w0 - two_sqrtA_alpha)) * inv_a0;
    a1 = (-2.0 * ((A - 1.0) + (A + 1.0) * cos_w0)) * inv_a0;
    a2 = ((A + 1.0) + (A - 1.0) * cos_w0 - two_sqrtA_alpha) * inv_a0;
  }

  void NovaOutputBus::KickDetector::analyze(const float* mono_in, const poly_float* stereo_in, int num_samples,
                                            double sample_rate, int& out_trigger_offset, float& out_sub_env) {
    if (std::abs(sample_rate - last_sr) > 0.5) {
      lp_coeffs.setLowPass(kKickDetectHz, sample_rate, 0.7071067811865476);
      last_sr = sample_rate;
    }

    double fast_att = 1.0 - std::exp(-1.0 / (0.0015 * sample_rate));
    double fast_rel = 1.0 - std::exp(-1.0 / (0.028 * sample_rate));
    double slow_att = 1.0 - std::exp(-1.0 / (0.006 * sample_rate));
    double slow_rel = 1.0 - std::exp(-1.0 / (0.085 * sample_rate));
    int holdoff_samples = std::max(1, static_cast<int>(0.075 * sample_rate));

    out_trigger_offset = -1;
    double block_peak = 0.0;

    for (int i = 0; i < num_samples; ++i) {
      double m = mono_in ? static_cast<double>(mono_in[i])
                         : 0.5 * (static_cast<double>(stereo_in[i][0]) + static_cast<double>(stereo_in[i][1]));
      if (!std::isfinite(m)) m = 0.0;

      double lp = lp_coeffs.process(m, lp_state);
      double a = std::abs(lp);
      fast_env += (a > fast_env ? fast_att : fast_rel) * (a - fast_env);
      slow_env += (a > slow_env ? slow_att : slow_rel) * (a - slow_env);

      if (refractory > 0)
        --refractory;

      if (refractory <= 0 && fast_env > 0.032 &&
          (fast_env > slow_env * 1.40 || prev_fast <= 0.022)) {
        if (out_trigger_offset < 0)
          out_trigger_offset = i;
        refractory = holdoff_samples;
      }

      prev_fast = fast_env;
      if (fast_env > block_peak)
        block_peak = fast_env;
    }

    if (std::abs(lp_state.z1) < kBusDenormalEps) lp_state.z1 = 0.0;
    if (std::abs(lp_state.z2) < kBusDenormalEps) lp_state.z2 = 0.0;
    out_sub_env = static_cast<float>(std::clamp(block_peak * 3.2, 0.0, 1.0));
  }

  void NovaOutputBus::Vocal3BandDetector::analyze(const float* mono_in, const poly_float* stereo_in, int num_samples,
                                                  double sample_rate,
                                                  float& out_lowmid, float& out_pres, float& out_air) {
    if (std::abs(sample_rate - last_sr) > 0.5) {
      bp_lowmid.setBandPass(kVoxBandFreqs[0], sample_rate, kVoxDetQ[0]);
      bp_pres.setBandPass(kVoxBandFreqs[1], sample_rate, kVoxDetQ[1]);
      bp_air.setBandPass(kVoxBandFreqs[2], sample_rate, kVoxDetQ[2]);
      last_sr = sample_rate;
    }

    double att = 1.0 - std::exp(-1.0 / (0.008 * sample_rate));
    double rel = 1.0 - std::exp(-1.0 / (0.110 * sample_rate));

    for (int i = 0; i < num_samples; ++i) {
      double m = mono_in ? static_cast<double>(mono_in[i])
                         : 0.5 * (static_cast<double>(stereo_in[i][0]) + static_cast<double>(stereo_in[i][1]));
      if (!std::isfinite(m)) m = 0.0;

      double a0 = std::abs(bp_lowmid.process(m, st_lowmid));
      double a1 = std::abs(bp_pres.process(m, st_pres));
      double a2 = std::abs(bp_air.process(m, st_air));

      env_lowmid += (a0 > env_lowmid ? att : rel) * (a0 - env_lowmid);
      env_pres   += (a1 > env_pres   ? att : rel) * (a1 - env_pres);
      env_air    += (a2 > env_air    ? att : rel) * (a2 - env_air);
    }

    auto flush = [](BiquadState& st) {
      if (std::abs(st.z1) < kBusDenormalEps) st.z1 = 0.0;
      if (std::abs(st.z2) < kBusDenormalEps) st.z2 = 0.0;
    };
    flush(st_lowmid);
    flush(st_pres);
    flush(st_air);
    if (env_lowmid < 1e-6) env_lowmid = 0.0;
    if (env_pres < 1e-6) env_pres = 0.0;
    if (env_air < 1e-6) env_air = 0.0;

    out_lowmid = static_cast<float>(std::clamp((env_lowmid - 0.015) / 0.040, 0.0, 1.0));
    out_pres   = static_cast<float>(std::clamp((env_pres   - 0.012) / 0.040, 0.0, 1.0));
    out_air    = static_cast<float>(std::clamp((env_air    - 0.015) / 0.038, 0.0, 1.0));
  }

  NovaOutputBus::NovaOutputBus()
      : Processor(kNumInputs, 1),
        current_time_seconds_(0.0),
        last_sample_rate_(0.0),
        last_pocket_hz_(-1.0),
        last_sub_mono_hz_(-1.0),
        last_sc_low_db_(0.0),
        sc_low_env_(0.0),
        sc_low_duck_active_(false),
        sc_low_elapsed_sec_(10.0),
        sc_low_start_env_(0.0),
        last_sc_low_kick_seq_(0),
        last_kick_seq_(0),
        kick_duck_active_(false),
        kick_duck_elapsed_sec_(10.0),
        kick_start_gain_(1.0),
        pump_gain_smooth_(1.0),
        trim_gain_smooth_(1.0),
        auto_vocal_source_(false),
        offline_sidechain_mode_(false),
        direct_kick_active_(false),
        direct_kick_trigger_offset_(-1),
        direct_kick_sub_env_(0.0f),
        direct_vocal_active_(false) {
    for (int b = 0; b < 3; ++b) {
      last_vox_cut_db_[b] = 0.0;
      vox_pocket_env_[b] = 0.0;
      direct_vox_env_[b] = 0.0f;
    }
    nova_bus::SidechainBusShm* shm = nova_bus::initSharedBus();
    if (shm) {
      uint32_t kseq = shm->kick_trigger_seq.load(std::memory_order_acquire);
      last_kick_seq_ = kseq;
      last_sc_low_kick_seq_ = kseq;
    }
  }

  void NovaOutputBus::hardReset() {
    pocket_state_l_.reset();
    pocket_state_r_.reset();
    sub_side_stage1_.reset();
    sub_side_stage2_.reset();
    sc_low_state_l_.reset();
    sc_low_state_r_.reset();
    for (int b = 0; b < 3; ++b) {
      vox_pocket_mid_state_[b].reset();
      vox_pocket_env_[b] = 0.0;
      last_vox_cut_db_[b] = 0.0;
      direct_vox_env_[b] = 0.0f;
    }
    pub_kick_det_.reset();
    pub_vox_det_.reset();
    ext_kick_det_.reset();
    ext_vox_det_.reset();

    sc_low_env_ = 0.0;
    sc_low_duck_active_ = false;
    sc_low_elapsed_sec_ = 10.0;
    sc_low_start_env_ = 0.0;
    last_sc_low_db_ = 0.0;

    kick_duck_active_ = false;
    kick_duck_elapsed_sec_ = 10.0;
    kick_start_gain_ = 1.0;
    pump_gain_smooth_ = 1.0;
    trim_gain_smooth_ = 1.0;

    direct_kick_trigger_offset_ = -1;
    direct_kick_sub_env_ = 0.0f;

    if (!offline_sidechain_mode_) {
      nova_bus::SidechainBusShm* shm = nova_bus::getSharedBus();
      if (shm) {
        uint32_t kseq = shm->kick_trigger_seq.load(std::memory_order_acquire);
        last_kick_seq_ = kseq;
        last_sc_low_kick_seq_ = kseq;
      }
    }
  }

  void NovaOutputBus::setOfflineSidechainMode(bool enabled) {
    offline_sidechain_mode_ = enabled;
    if (!enabled) {
      direct_kick_active_ = false;
      direct_vocal_active_ = false;
    }
    direct_kick_trigger_offset_ = -1;
    direct_kick_sub_env_ = 0.0f;
    for (int b = 0; b < 3; ++b)
      direct_vox_env_[b] = 0.0f;
  }

  void NovaOutputBus::feedDirectKickBlock(const float* mono_kick, int num_samples, double sample_rate) {
    direct_kick_active_ = true;
    int trig_off = -1;
    float env = 0.0f;
    ext_kick_det_.analyze(mono_kick, nullptr, num_samples, sample_rate, trig_off, env);
    direct_kick_trigger_offset_ = trig_off;
    direct_kick_sub_env_ = env;
  }

  void NovaOutputBus::feedDirectVocalBlock(const float* mono_vocal, int num_samples, double sample_rate) {
    direct_vocal_active_ = true;
    ext_vox_det_.analyze(mono_vocal, nullptr, num_samples, sample_rate,
                         direct_vox_env_[0], direct_vox_env_[1], direct_vox_env_[2]);
  }

  void NovaOutputBus::updateFilters(double sample_rate, double pocket_hz, double sub_mono_hz) {
    bool sr_changed = std::abs(sample_rate - last_sample_rate_) > 0.5;
    if (sr_changed || std::abs(pocket_hz - last_pocket_hz_) > 0.05) {
      if (pocket_hz > kBusBypassHz)
        pocket_coeffs_.setHighPass(pocket_hz, sample_rate, 0.7071067811865476);
      else {
        pocket_state_l_.reset();
        pocket_state_r_.reset();
      }
      last_pocket_hz_ = pocket_hz;
    }

    if (sr_changed || std::abs(sub_mono_hz - last_sub_mono_hz_) > 0.05) {
      if (sub_mono_hz > kBusBypassHz)
        sub_side_coeffs_.setHighPass(sub_mono_hz, sample_rate, 0.7071067811865476);
      else {
        sub_side_stage1_.reset();
        sub_side_stage2_.reset();
      }
      last_sub_mono_hz_ = sub_mono_hz;
    }

    last_sample_rate_ = sample_rate;
  }

  bool NovaOutputBus::isActive() const {
    if (auto_vocal_source_)
      return true;
    if (input(kSubMonoHz)->source && input(kSubMonoHz)->at(0)[0] > 5.0f) return true;
    if (input(kPocketHpfHz)->source && input(kPocketHpfHz)->at(0)[0] > 5.0f) return true;
    if (input(kPumpDepth)->source && input(kPumpDepth)->at(0)[0] > 1e-4f) return true;
    if (input(kOutputTrimDb)->source && std::abs(input(kOutputTrimDb)->at(0)[0]) > 1e-4f) return true;
    if (input(kVocalPocketDb)->source && input(kVocalPocketDb)->at(0)[0] > 1e-3f) return true;
    if (input(kScLowDb)->source && input(kScLowDb)->at(0)[0] > 1e-3f) return true;
    if (input(kBusRole)->source && input(kBusRole)->at(0)[0] >= 0.5f) return true;
    return false;
  }

  void NovaOutputBus::process(int num_samples) {
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }

  void NovaOutputBus::processWithInput(const poly_float* audio_in, int num_samples) {
    poly_float* audio_out = output()->buffer;

    double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    double sub_mono_hz = std::clamp(static_cast<double>(input(kSubMonoHz)->at(0)[0]), 0.0, 300.0);
    double pocket_hpf_hz = std::clamp(static_cast<double>(input(kPocketHpfHz)->at(0)[0]), 0.0, 500.0);
    double pump_depth = std::clamp(static_cast<double>(input(kPumpDepth)->at(0)[0]), 0.0, 1.0);
    int pump_rate = std::clamp(static_cast<int>(std::lround(input(kPumpRate)->at(0)[0])), 0, 4);
    double trim_db = std::clamp(static_cast<double>(input(kOutputTrimDb)->at(0)[0]), -24.0, 12.0);
    double bps = std::clamp(static_cast<double>(input(kBeatsPerSecond)->at(0)[0]), 0.25, 10.0);
    double vocal_pocket_db = input(kVocalPocketDb)->source
        ? std::clamp(static_cast<double>(input(kVocalPocketDb)->at(0)[0]), 0.0, 6.0)
        : 0.0;
    int bus_role = input(kBusRole)->source
        ? std::clamp(static_cast<int>(std::lround(input(kBusRole)->at(0)[0])), 0, 2)
        : 0;
    double sc_low_db = input(kScLowDb)->source
        ? std::clamp(static_cast<double>(input(kScLowDb)->at(0)[0]), 0.0, 12.0)
        : 0.0;

    updateFilters(sr, pocket_hpf_hz, sub_mono_hz);

    // Publish to lock-free 128B /dev/shm/nova-sidechain-bus when acting as Source (live VST3 only)
    if (!offline_sidechain_mode_) {
      nova_bus::SidechainBusShm* shm = nova_bus::getSharedBus();
      if (shm) {
        if (bus_role == 2) {
          int trig_off = -1;
          float k_env = 0.0f;
          pub_kick_det_.analyze(nullptr, audio_in, num_samples, sr, trig_off, k_env);
          nova_bus::storeFloat(shm->kick_sub_env_bits, k_env);
          if (trig_off >= 0)
            shm->kick_trigger_seq.fetch_add(1u, std::memory_order_acq_rel);
          shm->kick_updated_ns.store(nova_bus::nowMonotonicNs(), std::memory_order_release);
        }
        else if (bus_role == 1 || auto_vocal_source_) {
          float v0 = 0.0f, v1 = 0.0f, v2 = 0.0f;
          pub_vox_det_.analyze(nullptr, audio_in, num_samples, sr, v0, v1, v2);
          nova_bus::storeFloat(shm->vox_lowmid_env_bits, v0);
          nova_bus::storeFloat(shm->vox_pres_env_bits, v1);
          nova_bus::storeFloat(shm->vox_air_env_bits, v2);
          shm->vocal_updated_ns.store(nova_bus::nowMonotonicNs(), std::memory_order_release);
        }
      }
    }

    bool do_pocket = pocket_hpf_hz > kBusBypassHz;
    bool do_sub_mono = sub_mono_hz > kBusBypassHz;
    bool do_pump = pump_depth > 1e-4;
    bool do_vox_pocket = vocal_pocket_db > 1e-3;
    bool do_sc_low = sc_low_db > 1e-3;
    double target_trim = std::pow(10.0, trim_db / 20.0);
    double blk_sec = static_cast<double>(num_samples) / sr;

    // Resolve external kick source (Direct Bus 1 / --kick-audio first, then 128B SHM fallback)
    bool has_kick_source = false;
    int kick_trig_offset = -1;
    double kick_sub_env = 0.0;
    if (direct_kick_active_) {
      has_kick_source = true;
      kick_trig_offset = direct_kick_trigger_offset_;
      direct_kick_trigger_offset_ = -1;
      kick_sub_env = static_cast<double>(direct_kick_sub_env_);
    }
    else if (!offline_sidechain_mode_) {
      nova_bus::SidechainBusShm* shm = nova_bus::getSharedBus();
      if (shm) {
        int64_t now_ns = nova_bus::nowMonotonicNs();
        int64_t upd_ns = shm->kick_updated_ns.load(std::memory_order_acquire);
        if (upd_ns > 0 && (now_ns - upd_ns) <= nova_bus::kStaleThresholdNs) {
          has_kick_source = true;
          kick_sub_env = static_cast<double>(nova_bus::loadFloat(shm->kick_sub_env_bits));
          uint32_t cur_seq = shm->kick_trigger_seq.load(std::memory_order_acquire);
          if (cur_seq != last_kick_seq_ || cur_seq != last_sc_low_kick_seq_) {
            kick_trig_offset = 0;
            last_kick_seq_ = cur_seq;
            last_sc_low_kick_seq_ = cur_seq;
          }
        }
      }
    }

    // 1. Dynamic <150 Hz Low-Shelf Kick Sidechain (4ms atk / 110ms rel, zero-CPU bypass when 0 dB)
    bool apply_sc_low = false;
    if (do_sc_low && has_kick_source) {
      if (kick_trig_offset >= 0) {
        sc_low_duck_active_ = true;
        sc_low_elapsed_sec_ = 0.0;
        sc_low_start_env_ = sc_low_env_;
      }

      double target_env = 0.0;
      if (sc_low_duck_active_) {
        constexpr double kScLowAtk = 0.004;
        constexpr double kScLowRel = 0.110;
        if (sc_low_elapsed_sec_ < kScLowAtk) {
          double u = sc_low_elapsed_sec_ / kScLowAtk;
          double duck = 0.5 * (1.0 - std::cos(kBusPiD * u));
          target_env = sc_low_start_env_ + (1.0 - sc_low_start_env_) * duck;
        }
        else {
          double v = (sc_low_elapsed_sec_ - kScLowAtk) / kScLowRel;
          target_env = std::exp(-3.5 * v);
          if (target_env < 1e-4)
            sc_low_duck_active_ = false;
        }
        sc_low_elapsed_sec_ += blk_sec;
      }

      // Also track sustained <150 Hz kick/808 sub energy smoothly
      double env_in = std::max(target_env, kick_sub_env);
      double c = (env_in > sc_low_env_)
          ? (1.0 - std::exp(-blk_sec / 0.004))
          : (1.0 - std::exp(-blk_sec / 0.110));
      sc_low_env_ += c * (env_in - sc_low_env_);
      if (sc_low_env_ < 1e-4)
        sc_low_env_ = 0.0;

      double cut_db = -sc_low_db * sc_low_env_;
      if (std::abs(cut_db) >= 0.02) {
        if (std::abs(cut_db - last_sc_low_db_) > 0.02) {
          sc_low_coeffs_.setLowShelf(kScLowShelfHz, sr, 0.85, cut_db);
          last_sc_low_db_ = cut_db;
        }
        apply_sc_low = true;
      }
      else {
        last_sc_low_db_ = 0.0;
        sc_low_state_l_.reset();
        sc_low_state_r_.reset();
      }
    }
    else if (last_sc_low_db_ != 0.0 || sc_low_env_ != 0.0) {
      sc_low_env_ = 0.0;
      sc_low_duck_active_ = false;
      last_sc_low_db_ = 0.0;
      sc_low_state_l_.reset();
      sc_low_state_r_.reset();
    }

    // 2. Dynamic 3-Band Spectral Mid-Only Vocal Pocket (420 / 1950 / 6200 Hz)
    bool apply_vox_band[3] = { false, false, false };
    bool any_vox_eq = false;
    bool has_shm_vocal = false;
    if (do_vox_pocket) {
      double raw_v[3] = { 0.0, 0.0, 0.0 };
      if (direct_vocal_active_) {
        for (int b = 0; b < 3; ++b)
          raw_v[b] = static_cast<double>(direct_vox_env_[b]);
      }
      else if (!offline_sidechain_mode_) {
        nova_bus::SidechainBusShm* shm = nova_bus::getSharedBus();
        if (shm) {
          int64_t now_ns = nova_bus::nowMonotonicNs();
          int64_t upd_ns = shm->vocal_updated_ns.load(std::memory_order_acquire);
          if (upd_ns > 0 && (now_ns - upd_ns) <= nova_bus::kStaleThresholdNs) {
            has_shm_vocal = true;
            raw_v[0] = static_cast<double>(nova_bus::loadFloat(shm->vox_lowmid_env_bits));
            raw_v[1] = static_cast<double>(nova_bus::loadFloat(shm->vox_pres_env_bits));
            raw_v[2] = static_cast<double>(nova_bus::loadFloat(shm->vox_air_env_bits));
          }
        }
      }

      double att_c = 1.0 - std::exp(-blk_sec / 0.008);
      double rel_c = 1.0 - std::exp(-blk_sec / 0.110);

      for (int b = 0; b < 3; ++b) {
        double c = (raw_v[b] > vox_pocket_env_[b]) ? att_c : rel_c;
        vox_pocket_env_[b] += c * (raw_v[b] - vox_pocket_env_[b]);
        if (vox_pocket_env_[b] < 1e-4)
          vox_pocket_env_[b] = 0.0;

        double cut_db = -vocal_pocket_db * kVoxBandScale[b] * vox_pocket_env_[b];
        if (std::abs(cut_db) >= 0.015) {
          if (std::abs(cut_db - last_vox_cut_db_[b]) > 0.015) {
            vox_pocket_coeffs_[b].setPeakingEq(kVoxBandFreqs[b], sr, kVoxEqQ[b], cut_db);
            last_vox_cut_db_[b] = cut_db;
          }
          apply_vox_band[b] = true;
          any_vox_eq = true;
        }
        else {
          last_vox_cut_db_[b] = 0.0;
          vox_pocket_mid_state_[b].reset();
        }
      }
    }
    else {
      for (int b = 0; b < 3; ++b) {
        if (last_vox_cut_db_[b] != 0.0 || vox_pocket_env_[b] != 0.0) {
          vox_pocket_env_[b] = 0.0;
          last_vox_cut_db_[b] = 0.0;
          vox_pocket_mid_state_[b].reset();
        }
      }
    }

    uint32_t sc_source_mode = (direct_kick_active_ || direct_vocal_active_)
        ? 2u
        : ((has_kick_source || has_shm_vocal) ? 1u : 0u);

    // Fast path if completely transparent and smoothers settled
    if (!do_pocket && !do_sub_mono && !apply_sc_low && !any_vox_eq && !do_pump &&
        std::abs(pump_gain_smooth_ - 1.0) < 1e-5 &&
        std::abs(trim_gain_smooth_ - target_trim) < 1e-5 &&
        std::abs(target_trim - 1.0) < 1e-5) {
      for (int i = 0; i < num_samples; ++i)
        audio_out[i] = audio_in[i];
      if (telemetry_) {
        telemetry_->pump_gain_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->sc_low_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->vox_pocket_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->sc_source_mode.store(sc_source_mode, std::memory_order_relaxed);
      }
      return;
    }

    bool use_kick_pump = (do_pump && pump_rate == 4 && has_kick_source);

    static constexpr double kPeriodBeats[5] = { 1.0, 2.0, 4.0, 0.5, 1.0 };
    double period_beats = kPeriodBeats[pump_rate];
    double knee_phase = std::clamp((0.010 * bps) / period_beats, 0.002, 0.12);
    static const double kExpNorm = 1.0 / (1.0 - std::exp(-4.2));

    double bpm = bps * 60.0;
    constexpr double kKickAttackSec = 0.004;
    double kick_release_sec = std::clamp(0.150 * (128.0 / std::max(60.0, bpm)), 0.080, 0.280);

    double pump_smooth_coeff = 1.0 - std::exp(-1.0 / ((use_kick_pump ? 0.001 : 0.002) * sr));
    double trim_smooth_coeff = 1.0 - std::exp(-1.0 / (0.005 * sr));
    double inv_sr = 1.0 / sr;

    for (int i = 0; i < num_samples; ++i) {
      double l = static_cast<double>(audio_in[i][0]);
      double r = static_cast<double>(audio_in[i][1]);

      if (!std::isfinite(l)) l = 0.0;
      if (!std::isfinite(r)) r = 0.0;

      // 1. 2-pole Butterworth Pocket HPF
      if (do_pocket) {
        l = pocket_coeffs_.process(l, pocket_state_l_);
        r = pocket_coeffs_.process(r, pocket_state_r_);
      }

      // 2. Dynamic <150 Hz Low-Shelf Kick Sidechain (preserves bass growl/mids/air!)
      if (apply_sc_low) {
        l = sc_low_coeffs_.process(l, sc_low_state_l_);
        r = sc_low_coeffs_.process(r, sc_low_state_r_);
      }

      // 3. M/S Stage: 4th-order Sub-Mono Crossover (Side only) + 3-Band Mid-Only Vocal Pocket
      if (do_sub_mono || any_vox_eq) {
        double mid = 0.5 * (l + r);
        double side = 0.5 * (l - r);
        if (do_sub_mono) {
          side = sub_side_coeffs_.process(side, sub_side_stage1_);
          side = sub_side_coeffs_.process(side, sub_side_stage2_);
        }
        if (any_vox_eq) {
          if (apply_vox_band[0])
            mid = vox_pocket_coeffs_[0].process(mid, vox_pocket_mid_state_[0]);
          if (apply_vox_band[1])
            mid = vox_pocket_coeffs_[1].process(mid, vox_pocket_mid_state_[1]);
          if (apply_vox_band[2])
            mid = vox_pocket_coeffs_[2].process(mid, vox_pocket_mid_state_[2]);
        }
        l = mid + side;
        r = mid - side;
      }

      // 4. Click-free Sidechain Pump (Syncopated KICK or PPQ-locked fallback)
      double target_pump = 1.0;
      if (do_pump) {
        if (use_kick_pump) {
          if (i == kick_trig_offset) {
            kick_duck_active_ = true;
            kick_duck_elapsed_sec_ = 0.0;
            kick_start_gain_ = pump_gain_smooth_;
          }
          if (kick_duck_active_) {
            double min_gain = 1.0 - pump_depth;
            if (kick_duck_elapsed_sec_ < kKickAttackSec) {
              double u = kick_duck_elapsed_sec_ / kKickAttackSec;
              double duck = 0.5 * (1.0 - std::cos(kBusPiD * u));
              target_pump = kick_start_gain_ + (min_gain - kick_start_gain_) * duck;
            }
            else {
              double v = (kick_duck_elapsed_sec_ - kKickAttackSec) / kick_release_sec;
              double env_rem = std::exp(-3.5 * v);
              target_pump = 1.0 - pump_depth * env_rem;
              if (env_rem < 1e-4)
                kick_duck_active_ = false;
            }
            kick_duck_elapsed_sec_ += inv_sr;
          }
        }
        else {
          double t = current_time_seconds_ + static_cast<double>(i) * inv_sr;
          double beats = t * bps;
          double phase = beats / period_beats;
          phase -= std::floor(phase);
          if (phase < 0.0)
            phase += 1.0;

          if (phase < knee_phase) {
            double u = phase / knee_phase;
            double duck = 0.5 * (1.0 - std::cos(kBusPiD * u));
            target_pump = 1.0 - pump_depth * duck;
          }
          else {
            double v = (phase - knee_phase) / (1.0 - knee_phase);
            double rec = (1.0 - std::exp(-4.2 * v)) * kExpNorm;
            target_pump = (1.0 - pump_depth) + pump_depth * rec;
          }
        }
      }
      pump_gain_smooth_ += pump_smooth_coeff * (target_pump - pump_gain_smooth_);

      // 5. Smooth output trim
      trim_gain_smooth_ += trim_smooth_coeff * (target_trim - trim_gain_smooth_);

      double total_gain = pump_gain_smooth_ * trim_gain_smooth_;
      audio_out[i] = poly_float(static_cast<float>(l * total_gain),
                                static_cast<float>(r * total_gain));
    }

    auto flush = [](BiquadState& st) {
      if (std::abs(st.z1) < kBusDenormalEps) st.z1 = 0.0;
      if (std::abs(st.z2) < kBusDenormalEps) st.z2 = 0.0;
    };
    flush(pocket_state_l_);
    flush(pocket_state_r_);
    flush(sub_side_stage1_);
    flush(sub_side_stage2_);
    flush(sc_low_state_l_);
    flush(sc_low_state_r_);
    for (int b = 0; b < 3; ++b)
      flush(vox_pocket_mid_state_[b]);

    if (telemetry_) {
      float pump_db = (pump_gain_smooth_ < 0.9999)
          ? static_cast<float>(std::clamp(20.0 * std::log10(std::max(1e-4, pump_gain_smooth_)), -24.0, 0.0))
          : 0.0f;
      float sc_low = static_cast<float>(std::abs(last_sc_low_db_));
      double max_vox = std::max({ std::abs(last_vox_cut_db_[0]),
                                  std::abs(last_vox_cut_db_[1]),
                                  std::abs(last_vox_cut_db_[2]) });
      telemetry_->pump_gain_db.store(pump_db, std::memory_order_relaxed);
      telemetry_->sc_low_gr_db.store(sc_low, std::memory_order_relaxed);
      telemetry_->vox_pocket_gr_db.store(static_cast<float>(max_vox), std::memory_order_relaxed);
      telemetry_->sc_source_mode.store(sc_source_mode, std::memory_order_relaxed);
    }
  }

} // namespace vital
