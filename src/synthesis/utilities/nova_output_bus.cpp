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
    constexpr double kBusSqrt2 = 1.41421356237309504880;
    constexpr double kBusBypassHz = 5.0;
    constexpr double kBusDenormalEps = 1e-24;
    constexpr double kKickDetectHz = 140.0;
    constexpr double kScLowShelfHz = 150.0;
    constexpr double kScLowShelfK = 1.25;
    constexpr double kVoxBandFreqs[3] = { 420.0, 1950.0, 6200.0 };
    constexpr double kVoxDetQ[3]      = { 1.35,  1.20,   1.65 };
    constexpr double kVoxEqQ[3]       = { 1.05,  0.90,   1.10 };
    constexpr double kVoxBandScale[3] = { 0.70,  1.00,   0.65 };
  } // namespace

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

  void NovaOutputBus::SvfCoeffs::setCutoff(double freq_hz, double sample_rate, double q) {
    double sr = std::max(8000.0, sample_rate);
    double fc = std::clamp(freq_hz, 5.0, sr * 0.44);
    double g = std::tan(kBusPiD * fc / sr);
    k = 1.0 / std::max(0.25, q);
    a1 = 1.0 / (1.0 + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
    m1 = 0.0;
    m2 = 0.0;
  }

  void NovaOutputBus::SvfCoeffs::setLowShelfFromBase(double g_base, double k_shelf, double gain_db) {
    double A = std::pow(10.0, gain_db / 40.0);
    double sqrt_a = std::sqrt(std::max(1e-6, A));
    double g = g_base / sqrt_a;
    k = k_shelf;
    a1 = 1.0 / (1.0 + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
    m1 = k * (A - 1.0);
    m2 = A * A - 1.0;
  }

  void NovaOutputBus::SvfCoeffs::setBellFromBase(double g_base, double q, double gain_db) {
    double A = std::pow(10.0, gain_db / 40.0);
    double g = g_base;
    k = 1.0 / std::max(1e-4, q * A);
    a1 = 1.0 / (1.0 + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
    m1 = k * (A * A - 1.0);
    m2 = 0.0;
  }

  void NovaOutputBus::KickDetector::analyze(const float* mono_in, const poly_float* stereo_in, int num_samples,
                                            double sample_rate, int& out_trigger_offset, float& out_sub_env) {
    if (std::abs(sample_rate - last_sr) > 0.5) {
      double safe_sr = std::max(8000.0, sample_rate);
      lp_coeffs.setLowPass(kKickDetectHz, safe_sr, 0.7071067811865476);
      fast_att = 1.0 - std::exp(-1.0 / (0.0015 * safe_sr));
      fast_rel = 1.0 - std::exp(-1.0 / (0.028 * safe_sr));
      slow_att = 1.0 - std::exp(-1.0 / (0.006 * safe_sr));
      slow_rel = 1.0 - std::exp(-1.0 / (0.085 * safe_sr));
      holdoff_samples = std::max(1, static_cast<int>(0.075 * safe_sr));
      last_sr = sample_rate;
    }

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
      double safe_sr = std::max(8000.0, sample_rate);
      bp_lowmid.setBandPass(kVoxBandFreqs[0], safe_sr, kVoxDetQ[0]);
      bp_pres.setBandPass(kVoxBandFreqs[1], safe_sr, kVoxDetQ[1]);
      bp_air.setBandPass(kVoxBandFreqs[2], safe_sr, kVoxDetQ[2]);
      att = 1.0 - std::exp(-1.0 / (0.008 * safe_sr));
      rel = 1.0 - std::exp(-1.0 / (0.110 * safe_sr));
      last_sr = sample_rate;
    }

    for (int i = 0; i < num_samples; ++i) {
      double m = mono_in ? static_cast<double>(mono_in[i])
                         : 0.5 * (static_cast<double>(stereo_in[i][0]) + static_cast<double>(stereo_in[i][1]));
      if (!std::isfinite(m)) m = 0.0;

      double a0 = std::abs(bp_lowmid.process(m, st_lowmid));
      double a1 = std::abs(bp_pres.process(m, st_pres));
      // 4th-order cascaded bandpass on 6.2 kHz consonant detector rejects 1.95 kHz vocal bleed cleanly
      double air_s = bp_air.process(bp_air.process(m, st_air), st_air2);
      double a2 = std::abs(air_s);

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
    flush(st_air2);
    if (env_lowmid < 1e-6) env_lowmid = 0.0;
    if (env_pres < 1e-6) env_pres = 0.0;
    if (env_air < 1e-6) env_air = 0.0;

    out_lowmid = static_cast<float>(std::clamp((env_lowmid - 0.015) / 0.040, 0.0, 1.0));
    out_pres   = static_cast<float>(std::clamp((env_pres   - 0.012) / 0.040, 0.0, 1.0));
    // 6.2 kHz consonant band naturally sits ~10 dB lower in RMS than 1.95 kHz vocal presence
    out_air    = static_cast<float>(std::clamp((env_air    - 0.007) / 0.030, 0.0, 1.0));
  }

  NovaOutputBus::NovaOutputBus()
      : Processor(kNumInputs, 1),
        current_time_seconds_(0.0),
        transport_ppq_(0.0),
        transport_playing_(false),
        has_transport_(false),
        last_sample_rate_(0.0),
        last_pocket_hz_(-1.0),
        last_sub_mono_hz_(-1.0),
        last_sc_low_db_(0.0),
        sc_low_g_base_(0.0098),
        smooth_4ms_c_(0.0052),
        smooth_3ms_c_(0.0069),
        smooth_5ms_c_(0.0042),
        sc_low_att_c_(0.0052),
        sc_low_rel_c_(0.00019),
        pocket_hz_smooth_(20.0),
        pocket_mix_(0.0),
        sub_mono_hz_smooth_(20.0),
        sub_mono_mix_(0.0),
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
        pump_shape_smooth_(0.0),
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
      vox_g_base_[b] = 0.1;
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
    pocket_mix_ = 0.0;
    last_pocket_hz_ = -1.0;

    sub_side_stage1_.reset();
    sub_side_stage2_.reset();
    sub_mid_ap_.reset();
    sub_mono_mix_ = 0.0;
    last_sub_mono_hz_ = -1.0;

    sc_low_state_l_.reset();
    sc_low_state_r_.reset();
    for (int b = 0; b < 3; ++b) {
      vox_pocket_mid_state_[b].reset();
      vox_pocket_env_[b] = 0.0;
      last_vox_cut_db_[b] = 0.0;
      direct_vox_env_[b] = 0.0f;
      vox_pocket_svf_[b].setBellFromBase(vox_g_base_[b], kVoxEqQ[b], 0.0);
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
    sc_low_svf_.setLowShelfFromBase(sc_low_g_base_, kScLowShelfK, 0.0);

    kick_duck_active_ = false;
    kick_duck_elapsed_sec_ = 10.0;
    kick_start_gain_ = 1.0;
    pump_gain_smooth_ = 1.0;
    pump_shape_smooth_ = 0.0;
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

  void NovaOutputBus::ensureSampleRateCache(double sample_rate) {
    if (std::abs(sample_rate - last_sample_rate_) <= 0.5)
      return;
    double sr = std::max(8000.0, sample_rate);
    sc_low_g_base_ = std::tan(kBusPiD * std::clamp(kScLowShelfHz, 30.0, sr * 0.44) / sr);
    for (int b = 0; b < 3; ++b) {
      vox_g_base_[b] = std::tan(kBusPiD * std::clamp(kVoxBandFreqs[b], 40.0, sr * 0.44) / sr);
      vox_pocket_svf_[b].setBellFromBase(vox_g_base_[b], kVoxEqQ[b], last_vox_cut_db_[b]);
    }
    sc_low_svf_.setLowShelfFromBase(sc_low_g_base_, kScLowShelfK, last_sc_low_db_);

    smooth_3ms_c_ = 1.0 - std::exp(-1.0 / (0.003 * sr));
    smooth_4ms_c_ = 1.0 - std::exp(-1.0 / (0.004 * sr));
    smooth_5ms_c_ = 1.0 - std::exp(-1.0 / (0.005 * sr));
    sc_low_att_c_ = 1.0 - std::exp(-1.0 / (0.004 * sr));
    sc_low_rel_c_ = 1.0 - std::exp(-1.0 / (0.110 * sr));

    last_pocket_hz_ = -1.0;
    last_sub_mono_hz_ = -1.0;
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
    // Stay active while any smooth ramp / dynamic envelope finishes settling back to unity
    if (pocket_mix_ > 1e-4 || sub_mono_mix_ > 1e-4 || sc_low_env_ > 1e-4 ||
        vox_pocket_env_[0] > 1e-4 || vox_pocket_env_[1] > 1e-4 || vox_pocket_env_[2] > 1e-4 ||
        std::abs(pump_gain_smooth_ - 1.0) > 1e-4 || std::abs(trim_gain_smooth_ - 1.0) > 1e-4)
      return true;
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
    double pump_shape_tgt = input(kPumpShape)->source
        ? std::clamp(static_cast<double>(input(kPumpShape)->at(0)[0]), 0.0, 1.0)
        : 0.0;

    ensureSampleRateCache(sr);

    const bool is_kick_pub = (!offline_sidechain_mode_ && bus_role == 2);
    const bool is_vox_pub = (!offline_sidechain_mode_ && (bus_role == 1 || auto_vocal_source_));

    // Publish to lock-free 128B /dev/shm/nova-sidechain-bus when acting as Source (live VST3 only)
    if (!offline_sidechain_mode_) {
      nova_bus::SidechainBusShm* shm = nova_bus::getSharedBus();
      if (shm) {
        if (is_kick_pub) {
          int trig_off = -1;
          float k_env = 0.0f;
          pub_kick_det_.analyze(nullptr, audio_in, num_samples, sr, trig_off, k_env);
          nova_bus::storeFloat(shm->kick_sub_env_bits, k_env);
          if (trig_off >= 0)
            shm->kick_trigger_seq.fetch_add(1u, std::memory_order_acq_rel);
          shm->kick_updated_ns.store(nova_bus::nowMonotonicNs(), std::memory_order_release);
        }
        else if (is_vox_pub) {
          float v0 = 0.0f, v1 = 0.0f, v2 = 0.0f;
          pub_vox_det_.analyze(nullptr, audio_in, num_samples, sr, v0, v1, v2);
          nova_bus::storeFloat(shm->vox_lowmid_env_bits, v0);
          nova_bus::storeFloat(shm->vox_pres_env_bits, v1);
          nova_bus::storeFloat(shm->vox_air_env_bits, v2);
          shm->vocal_updated_ns.store(nova_bus::nowMonotonicNs(), std::memory_order_release);
        }
      }
    }

    bool want_pocket = pocket_hpf_hz > kBusBypassHz;
    bool want_sub_mono = sub_mono_hz > kBusBypassHz;
    bool do_pump = pump_depth > 1e-4;
    bool do_vox_pocket = vocal_pocket_db > 1e-3;
    bool do_sc_low = sc_low_db > 1e-3;
    double target_trim = std::pow(10.0, trim_db / 20.0);

    // Snap initial cutoff on dormant->active engage so the crossfade sweeps cleanly at the target Hz
    if (want_pocket && pocket_mix_ <= 1e-5) {
      pocket_hz_smooth_ = pocket_hpf_hz;
      pocket_svf_.setCutoff(pocket_hz_smooth_, sr, 0.7071067811865476);
      last_pocket_hz_ = pocket_hz_smooth_;
    }
    if (want_sub_mono && sub_mono_mix_ <= 1e-5) {
      sub_mono_hz_smooth_ = sub_mono_hz;
      sub_svf_.setCutoff(sub_mono_hz_smooth_, sr, 0.7071067811865476);
      last_sub_mono_hz_ = sub_mono_hz_smooth_;
    }

    // Resolve external kick source (Direct Bus 1 / --kick-audio first, then 128B SHM fallback; never self-duck!)
    bool has_kick_source = false;
    int kick_trig_offset = -1;
    double kick_sub_env = 0.0;
    if (direct_kick_active_) {
      has_kick_source = true;
      kick_trig_offset = direct_kick_trigger_offset_;
      direct_kick_trigger_offset_ = -1;
      kick_sub_env = static_cast<double>(direct_kick_sub_env_);
    }
    else if (!offline_sidechain_mode_ && !is_kick_pub) {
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

    // Resolve external vocal source (Direct Bus 2 / --vocal-audio first, then 128B SHM fallback; never self-duck!)
    bool has_shm_vocal = false;
    double raw_v[3] = { 0.0, 0.0, 0.0 };
    if (do_vox_pocket) {
      if (direct_vocal_active_) {
        for (int b = 0; b < 3; ++b)
          raw_v[b] = static_cast<double>(direct_vox_env_[b]);
      }
      else if (!offline_sidechain_mode_ && !is_vox_pub) {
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
    }

    uint32_t sc_source_mode = (direct_kick_active_ || direct_vocal_active_)
        ? 2u
        : ((has_kick_source || has_shm_vocal) ? 1u : 0u);

    const bool run_pocket = want_pocket || (pocket_mix_ > 1e-5);
    const bool run_sub_mono = want_sub_mono || (sub_mono_mix_ > 1e-5);
    const bool run_sc_low = (do_sc_low && has_kick_source) || (sc_low_env_ > 1e-5);
    const bool run_vox_pocket = (do_vox_pocket && (raw_v[0] > 1e-4 || raw_v[1] > 1e-4 || raw_v[2] > 1e-4))
        || (vox_pocket_env_[0] > 1e-5 || vox_pocket_env_[1] > 1e-5 || vox_pocket_env_[2] > 1e-5);

    // Fast path if completely transparent and all smoothers/envelopes settled
    if (!run_pocket && !run_sub_mono && !run_sc_low && !run_vox_pocket && !do_pump &&
        std::abs(pump_gain_smooth_ - 1.0) < 1e-5 &&
        std::abs(trim_gain_smooth_ - target_trim) < 1e-5 &&
        std::abs(target_trim - 1.0) < 1e-5) {
      if (audio_out != audio_in) {
        for (int i = 0; i < num_samples; ++i)
          audio_out[i] = audio_in[i];
      }
      if (telemetry_) {
        telemetry_->pump_gain_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->sc_low_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->vox_pocket_gr_db.store(0.0f, std::memory_order_relaxed);
        telemetry_->sc_source_mode.store(sc_source_mode, std::memory_order_relaxed);
      }
      return;
    }

    const bool use_kick_pump = (do_pump && pump_rate == 4 && has_kick_source);
    static constexpr double kPeriodBeats[5] = { 1.0, 2.0, 4.0, 0.5, 1.0 };
    const double period_beats = kPeriodBeats[pump_rate];
    const double bpm = bps * 60.0;
    constexpr double kKickAttackSec = 0.004;
    const double kick_release_sec = std::clamp(0.150 * (128.0 / std::max(60.0, bpm)), 0.080, 0.280);
    const double inv_sr = 1.0 / sr;

    const double pump_smooth_coeff = 1.0 - std::exp(-1.0 / ((use_kick_pump ? 0.001 : 0.002) * sr));
    const double trim_smooth_coeff = smooth_5ms_c_;
    const double pocket_mix_tgt = want_pocket ? 1.0 : 0.0;
    const double sub_mix_tgt = want_sub_mono ? 1.0 : 0.0;
    const double pocket_hz_tgt = want_pocket ? pocket_hpf_hz : pocket_hz_smooth_;
    const double sub_hz_tgt = want_sub_mono ? sub_mono_hz : sub_mono_hz_smooth_;
    const bool sc_low_enabled = (do_sc_low && has_kick_source);

    // Precompute shape-invariant PPQ constants; re-evaluated per sample only if shape moving
    static const double kLegacyExpNorm = 1.0 / (1.0 - std::exp(-4.2));
    static const double kMidExpNorm = 1.0 / (1.0 - std::exp(-0.6));

    double max_sc_low_block_db = 0.0;
    double max_vox_block_db = 0.0;

    for (int i = 0; i < num_samples; ++i) {
      double l = static_cast<double>(audio_in[i][0]);
      double r = static_cast<double>(audio_in[i][1]);

      if (!std::isfinite(l)) l = 0.0;
      if (!std::isfinite(r)) r = 0.0;

      // 1. Cytomic TPT SVF 2-pole Butterworth Pocket HPF (zipper-free & click-free bypass crossfade)
      if (run_pocket) {
        pocket_mix_ += smooth_4ms_c_ * (pocket_mix_tgt - pocket_mix_);
        pocket_hz_smooth_ += smooth_4ms_c_ * (pocket_hz_tgt - pocket_hz_smooth_);
        if ((i & 7) == 0 && std::abs(pocket_hz_smooth_ - last_pocket_hz_) > 0.02) {
          pocket_svf_.setCutoff(pocket_hz_smooth_, sr, 0.7071067811865476);
          last_pocket_hz_ = pocket_hz_smooth_;
        }
        double hp_l = pocket_svf_.processHighPass(l, pocket_state_l_);
        double hp_r = pocket_svf_.processHighPass(r, pocket_state_r_);
        if (pocket_mix_ >= 0.9999) {
          l = hp_l;
          r = hp_r;
        }
        else if (pocket_mix_ > 1e-5) {
          l += pocket_mix_ * (hp_l - l);
          r += pocket_mix_ * (hp_r - r);
        }
      }

      // 2. Sample-Accurate Dynamic <150 Hz Low-Shelf Kick Sidechain (TPT SVF, zero reset clicks)
      if (run_sc_low) {
        double env_in = 0.0;
        if (sc_low_enabled) {
          if (i == kick_trig_offset) {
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
            sc_low_elapsed_sec_ += inv_sr;
          }
          env_in = std::max(target_env, kick_sub_env);
        }
        else {
          sc_low_duck_active_ = false;
        }

        double c = (env_in > sc_low_env_) ? sc_low_att_c_ : sc_low_rel_c_;
        sc_low_env_ += c * (env_in - sc_low_env_);

        if ((i & 7) == 0) {
          double cut_db = sc_low_enabled
              ? (-sc_low_db * sc_low_env_)
              : (last_sc_low_db_ * std::max(0.0, 1.0 - 8.0 * smooth_4ms_c_));
          if (std::abs(cut_db) < 0.003)
            cut_db = 0.0;
          if (std::abs(cut_db - last_sc_low_db_) > 0.005 || (cut_db == 0.0 && last_sc_low_db_ != 0.0)) {
            sc_low_svf_.setLowShelfFromBase(sc_low_g_base_, kScLowShelfK, cut_db);
            last_sc_low_db_ = cut_db;
          }
          if (std::abs(last_sc_low_db_) > max_sc_low_block_db)
            max_sc_low_block_db = std::abs(last_sc_low_db_);
        }

        if (std::abs(last_sc_low_db_) > 1e-4 || sc_low_env_ > 1e-5) {
          l = sc_low_svf_.processLowShelf(l, sc_low_state_l_);
          r = sc_low_svf_.processLowShelf(r, sc_low_state_r_);
        }
      }

      // 3. M/S Stage: Phase-Coherent 4th-Order Sub-Mono (LR4 Side + AP2 Mid) + 3-Band Mid Vocal Pocket
      if (run_sub_mono || run_vox_pocket) {
        double mid = 0.5 * (l + r);
        double side = 0.5 * (l - r);

        if (run_sub_mono) {
          sub_mono_mix_ += smooth_4ms_c_ * (sub_mix_tgt - sub_mono_mix_);
          sub_mono_hz_smooth_ += smooth_4ms_c_ * (sub_hz_tgt - sub_mono_hz_smooth_);
          if ((i & 7) == 0 && std::abs(sub_mono_hz_smooth_ - last_sub_mono_hz_) > 0.02) {
            sub_svf_.setCutoff(sub_mono_hz_smooth_, sr, 0.7071067811865476);
            last_sub_mono_hz_ = sub_mono_hz_smooth_;
          }
          // Exact phase-matched 2nd-order Butterworth allpass on Mid prevents 180-deg L/R stereo flip at fc!
          double mid_ap = sub_svf_.processAllPass(mid, sub_mid_ap_);
          double side_hp = sub_svf_.processHighPass(side, sub_side_stage1_);
          side_hp = sub_svf_.processHighPass(side_hp, sub_side_stage2_);
          if (sub_mono_mix_ >= 0.9999) {
            mid = mid_ap;
            side = side_hp;
          }
          else if (sub_mono_mix_ > 1e-5) {
            mid += sub_mono_mix_ * (mid_ap - mid);
            side += sub_mono_mix_ * (side_hp - side);
          }
        }

        if (run_vox_pocket) {
          // 3ms per-sample de-zipper (Vocal3BandDetector already provides 8ms atk / 110ms rel)
          bool update_coeff = ((i & 7) == 0);
          for (int b = 0; b < 3; ++b) {
            double rv = do_vox_pocket ? raw_v[b] : 0.0;
            vox_pocket_env_[b] += smooth_3ms_c_ * (rv - vox_pocket_env_[b]);
            if (update_coeff) {
              double cut_db = do_vox_pocket
                  ? (-vocal_pocket_db * kVoxBandScale[b] * vox_pocket_env_[b])
                  : (last_vox_cut_db_[b] * (1.0 - 8.0 * smooth_3ms_c_));
              if (std::abs(cut_db) < 0.002)
                cut_db = 0.0;
              if (std::abs(cut_db - last_vox_cut_db_[b]) > 0.005 || (cut_db == 0.0 && last_vox_cut_db_[b] != 0.0)) {
                vox_pocket_svf_[b].setBellFromBase(vox_g_base_[b], kVoxEqQ[b], cut_db);
                last_vox_cut_db_[b] = cut_db;
              }
              if (std::abs(last_vox_cut_db_[b]) > max_vox_block_db)
                max_vox_block_db = std::abs(last_vox_cut_db_[b]);
            }
            if (std::abs(last_vox_cut_db_[b]) > 1e-4 || vox_pocket_env_[b] > 1e-5)
              mid = vox_pocket_svf_[b].processBell(mid, vox_pocket_mid_state_[b]);
          }
        }

        l = mid + side;
        r = mid - side;
      }

      // 4. Click-free Sidechain Pump (Syncopated KICK or DAW-PPQ-locked + nova_pump_shape)
      pump_shape_smooth_ += smooth_4ms_c_ * (pump_shape_tgt - pump_shape_smooth_);
      double shape = pump_shape_smooth_;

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
            else if (shape <= 1e-4) {
              // Exact legacy KICK recovery curve (0.0 = 100% backward-compatible)
              double v = (kick_duck_elapsed_sec_ - kKickAttackSec) / kick_release_sec;
              double env_rem = std::exp(-3.5 * v);
              target_pump = 1.0 - pump_depth * env_rem;
              if (env_rem < 1e-4)
                kick_duck_active_ = false;
            }
            else {
              double hold_sec = kick_release_sec * 0.45 * std::max(0.0, (shape - 0.35) / 0.65);
              double rel_scale = 1.0 + 0.55 * std::sin(kBusPiD * shape);
              double decay_k = 3.5 + 2.5 * std::max(0.0, (shape - 0.5) * 2.0);
              double post_atk = kick_duck_elapsed_sec_ - kKickAttackSec;
              if (post_atk < hold_sec) {
                target_pump = min_gain;
              }
              else {
                double v = (post_atk - hold_sec) / (kick_release_sec * rel_scale);
                double env_rem = std::exp(-decay_k * v);
                target_pump = 1.0 - pump_depth * env_rem;
                if (env_rem < 1e-4)
                  kick_duck_active_ = false;
              }
            }
            kick_duck_elapsed_sec_ += inv_sr;
          }
        }
        else {
          double beats = (has_transport_ && transport_playing_)
              ? (transport_ppq_ + static_cast<double>(i) * inv_sr * bps)
              : ((current_time_seconds_ + static_cast<double>(i) * inv_sr) * bps);
          double phase = beats / period_beats;
          phase -= std::floor(phase);
          if (phase < 0.0)
            phase += 1.0;

          double atk_sec = 0.010 - 0.005 * std::max(0.0, (shape - 0.5) * 2.0); // 10ms -> 5ms at gate end
          double knee_phase = std::clamp((atk_sec * bps) / period_beats, 0.002, 0.12);

          if (phase < knee_phase) {
            double u = phase / knee_phase;
            double duck = 0.5 * (1.0 - std::cos(kBusPiD * u));
            target_pump = 1.0 - pump_depth * duck;
          }
          else {
            double v = (phase - knee_phase) / (1.0 - knee_phase);
            double rec = 0.0;
            if (shape <= 1e-4) {
              // Exact legacy PPQ recovery curve (0.0 = 100% backward-compatible)
              rec = (1.0 - std::exp(-4.2 * v)) * kLegacyExpNorm;
            }
            else if (shape <= 0.5) {
              double t = shape * 2.0;
              double k = 4.2 - 3.6 * t;
              rec = (1.0 - std::exp(-k * v)) / (1.0 - std::exp(-k));
            }
            else {
              double t = (shape - 0.5) * 2.0;
              double rec0 = (1.0 - std::exp(-0.6 * v)) * kMidExpNorm;
              double rec1 = v * v * v;
              rec = rec0 + t * (rec1 - rec0);
            }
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

    // Settle tiny envelopes cleanly to 0 ONLY once completely faded out (zero clicks!)
    if (!want_pocket && pocket_mix_ < 1e-5) {
      pocket_mix_ = 0.0;
      pocket_state_l_.reset();
      pocket_state_r_.reset();
    }
    if (!want_sub_mono && sub_mono_mix_ < 1e-5) {
      sub_mono_mix_ = 0.0;
      sub_side_stage1_.reset();
      sub_side_stage2_.reset();
      sub_mid_ap_.reset();
    }
    if (sc_low_env_ < 1e-5)
      sc_low_env_ = 0.0;
    if (!sc_low_enabled && sc_low_env_ == 0.0 && std::abs(last_sc_low_db_) < 0.005) {
      last_sc_low_db_ = 0.0;
      sc_low_svf_.setLowShelfFromBase(sc_low_g_base_, kScLowShelfK, 0.0);
      sc_low_state_l_.reset();
      sc_low_state_r_.reset();
    }
    for (int b = 0; b < 3; ++b) {
      if (vox_pocket_env_[b] < 1e-5)
        vox_pocket_env_[b] = 0.0;
      if (!do_vox_pocket && vox_pocket_env_[b] == 0.0 && std::abs(last_vox_cut_db_[b]) < 0.005) {
        last_vox_cut_db_[b] = 0.0;
        vox_pocket_svf_[b].setBellFromBase(vox_g_base_[b], kVoxEqQ[b], 0.0);
        vox_pocket_mid_state_[b].reset();
      }
    }

    auto flush = [](SvfState& st) {
      if (std::abs(st.ic1eq) < kBusDenormalEps) st.ic1eq = 0.0;
      if (std::abs(st.ic2eq) < kBusDenormalEps) st.ic2eq = 0.0;
    };
    flush(pocket_state_l_);
    flush(pocket_state_r_);
    flush(sub_side_stage1_);
    flush(sub_side_stage2_);
    flush(sub_mid_ap_);
    flush(sc_low_state_l_);
    flush(sc_low_state_r_);
    for (int b = 0; b < 3; ++b)
      flush(vox_pocket_mid_state_[b]);

    if (telemetry_) {
      float pump_db = (pump_gain_smooth_ < 0.9999)
          ? static_cast<float>(std::clamp(20.0 * std::log10(std::max(1e-4, pump_gain_smooth_)), -24.0, 0.0))
          : 0.0f;
      float sc_low = static_cast<float>(std::max(max_sc_low_block_db, std::abs(last_sc_low_db_)));
      double max_vox = std::max({ max_vox_block_db,
                                  std::abs(last_vox_cut_db_[0]),
                                  std::abs(last_vox_cut_db_[1]),
                                  std::abs(last_vox_cut_db_[2]) });
      telemetry_->pump_gain_db.store(pump_db, std::memory_order_relaxed);
      telemetry_->sc_low_gr_db.store(sc_low, std::memory_order_relaxed);
      telemetry_->vox_pocket_gr_db.store(static_cast<float>(max_vox), std::memory_order_relaxed);
      telemetry_->sc_source_mode.store(sc_source_mode, std::memory_order_relaxed);
    }
  }

} // namespace vital
