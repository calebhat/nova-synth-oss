/* NOVA Synth Built-In Pitch Corrector, Formant Shifter, Velvet Micro-Doubler,
 * Diatonic Harmonizer & 16-Band Key/Chord-Locked Polyphonic Vocoder (GPLv3) */

#include "nova_pitch_processor.h"

#include "nova_fx_telemetry.h"
#include "nova_session_key.h"

#include <algorithm>
#include <cmath>

namespace vital {

  namespace {
    constexpr double kPitchPi = 3.14159265358979323846;
    constexpr double kPitchTwoPi = 6.28318530717958647692;
    constexpr double kPlus12CentsRatio = 1.0069555500567189;   // 2^(+12/1200)
    constexpr double kMinus12CentsRatio = 0.9930924954370359;  // 2^(-12/1200)
    constexpr int kHannLutSize = 256;

    const std::array<float, kHannLutSize + 1>& getHannLut() {
      static const std::array<float, kHannLutSize + 1> lut = []() {
        std::array<float, kHannLutSize + 1> t{};
        for (int i = 0; i <= kHannLutSize; ++i) {
          double u = static_cast<double>(i) / static_cast<double>(kHannLutSize);
          t[static_cast<size_t>(i)] = static_cast<float>(0.5 * (1.0 - std::cos(kPitchTwoPi * u)));
        }
        return t;
      }();
      return lut;
    }

    inline float hannLookup(double u) {
      const auto& lut = getHannLut();
      double f = u * static_cast<double>(kHannLutSize);
      int idx = static_cast<int>(f);
      if (idx < 0 || idx >= kHannLutSize)
        return 0.0f;
      float frac = static_cast<float>(f - static_cast<double>(idx));
      return lut[static_cast<size_t>(idx)] + frac * (lut[static_cast<size_t>(idx + 1)] - lut[static_cast<size_t>(idx)]);
    }

    inline float readRingLinear(const std::array<float, 4096>& ring, double pos) {
      int64_t i0 = static_cast<int64_t>(std::floor(pos));
      float frac = static_cast<float>(pos - static_cast<double>(i0));
      int idx0 = static_cast<int>(i0 & 4095);
      int idx1 = (idx0 + 1) & 4095;
      return ring[static_cast<size_t>(idx0)] + frac * (ring[static_cast<size_t>(idx1)] - ring[static_cast<size_t>(idx0)]);
    }

    inline double nearestScaleNote(double midi_float, int key_root, int key_scale) {
      int mask = nova_key::scaleBitmask(key_root, key_scale);
      if (mask == 0)
        return std::round(midi_float);

      int base_midi = static_cast<int>(std::floor(midi_float));
      double best_note = std::round(midi_float);
      double best_dist = 1e9;
      for (int offset = -6; offset <= 6; ++offset) {
        int cand = base_midi + offset;
        int pc = ((cand % 12) + 12) % 12;
        if ((mask & (1 << pc)) == 0)
          continue;
        double d = std::abs(static_cast<double>(cand) - midi_float);
        if (d < best_dist) {
          best_dist = d;
          best_note = static_cast<double>(cand);
        }
      }
      return best_note;
    }

    // Step strictly by diatonic scale degrees through nova_key::scaleBitmask (fallback +4/+7 if Chromatic)
    inline double diatonicStepSemitones(double midi_float, int degree_steps, int key_root, int key_scale) {
      int mask = nova_key::scaleBitmask(key_root, key_scale);
      if (mask == 0 || mask == 0x0FFF) {
        if (degree_steps == 2) return 4.0;
        if (degree_steps == -2) return -3.0;
        if (degree_steps == 4) return 7.0;
        return static_cast<double>(degree_steps) * 2.0;
      }

      int anchor = static_cast<int>(std::lround(nearestScaleNote(midi_float, key_root, key_scale)));
      int dir = (degree_steps >= 0) ? 1 : -1;
      int steps_left = std::abs(degree_steps);
      int cur = anchor;
      int guard = 0;
      while (steps_left > 0 && guard < 36) {
        cur += dir;
        ++guard;
        int pc = ((cur % 12) + 12) % 12;
        if ((mask & (1 << pc)) != 0)
          --steps_left;
      }
      return static_cast<double>(cur - anchor);
    }

    inline float midiToHz(double midi_note) noexcept {
      return static_cast<float>(440.0 * std::exp2((midi_note - 69.0) * (1.0 / 12.0)));
    }

    inline float polyBlepBranchless(float t, float dt, float inv_dt) noexcept {
      // Strictly branchless 2nd-order PolyBLEP residual (dt <= 0.45f => regions disjoint)
      const float m1 = (t < dt) ? 1.0f : 0.0f;
      const float x1 = t * inv_dt;
      const float b1 = x1 + x1 - x1 * x1 - 1.0f;

      const float m2 = (t > (1.0f - dt)) ? 1.0f : 0.0f;
      const float x2 = (t - 1.0f) * inv_dt;
      const float b2 = x2 * x2 + x2 + x2 + 1.0f;

      return m1 * b1 + m2 * b2;
    }

    inline float polyBlepSawBranchless(float phase, float dt, float inv_dt) noexcept {
      return (2.0f * phase - 1.0f) - polyBlepBranchless(phase, dt, inv_dt);
    }

    inline float polyBlepPulseBranchless(float phase, float dt, float inv_dt, float pw = 0.35f) noexcept {
      // DC-compensated branchless band-limited pulse wave (mean = 0)
      float raw = ((phase < pw) ? 1.0f : -1.0f) - (2.0f * pw - 1.0f);
      raw += polyBlepBranchless(phase, dt, inv_dt);
      float p2 = phase - pw;
      p2 += (p2 < 0.0f) ? 1.0f : 0.0f;
      raw -= polyBlepBranchless(p2, dt, inv_dt);
      return raw;
    }

    inline float fastTanh(float x) noexcept {
      // Branchless C1-continuous Padé [3/2] rational soft-clipper strictly in [-1, 1] (zero transcendentals)
      float c = std::clamp(x, -3.0f, 3.0f);
      float c2 = c * c;
      return c * (27.0f + c2) / (27.0f + 9.0f * c2);
    }

    inline float triangleWave(float phase) noexcept {
      return 1.0f - 4.0f * std::abs(phase - 0.5f);
    }

    inline float xorshiftNoise(uint32_t& state) noexcept {
      state ^= state << 13;
      state ^= state >> 17;
      state ^= state << 5;
      return static_cast<float>(static_cast<int32_t>(state)) * (1.0f / 2147483648.0f);
    }

    inline float svfProcessHighpass(float v0, float& ic1eq, float& ic2eq,
                                    float a1, float a2, float a3, float k) noexcept {
      float v3 = v0 - ic2eq;
      float v1 = a1 * ic1eq + a2 * v3;
      float v2 = ic2eq + a2 * ic1eq + a3 * v3;
      ic1eq = 2.0f * v1 - ic1eq;
      ic2eq = 2.0f * v2 - ic2eq;
      return v0 - k * v1 - v2;
    }

    inline void computeSvfCoeffs(double fc, double sr, double q,
                                 float& g_out, float& k_out,
                                 float& a1_out, float& a2_out, float& a3_out) noexcept {
      double safe_sr = std::max(8000.0, sr);
      double clamped_fc = std::clamp(fc, 40.0, std::max(80.0, safe_sr * 0.42));
      double g_d = std::tan(kPitchPi * clamped_fc / safe_sr);
      double k_d = 1.0 / std::max(0.5, q);
      double a1_d = 1.0 / (1.0 + g_d * (g_d + k_d));
      double a2_d = g_d * a1_d;
      double a3_d = g_d * a2_d;
      g_out = static_cast<float>(g_d);
      k_out = static_cast<float>(k_d);
      a1_out = static_cast<float>(a1_d);
      a2_out = static_cast<float>(a2_d);
      a3_out = static_cast<float>(a3_d);
    }
  } // namespace

  void NovaPitchProcessor::VocoderCoeffCache::ensure(double sr) noexcept {
    if (std::abs(sr - coeff_sr) <= 1e-3)
      return;
    coeff_sr = sr;
    double safe_sr = std::max(8000.0, sr);
    inv_sr = static_cast<float>(1.0 / safe_sr);
    voc_atk = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, safe_sr * 0.0022))); // 2.2 ms
    voc_rel = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, safe_sr * 0.0260))); // 26 ms
    voc_rms_coeff = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, safe_sr * 0.040)));

    constexpr double kFmin = 95.0;
    constexpr double kFmax = 11500.0;
    constexpr double kQ = 4.2;
    for (int b = 0; b < kNumVocBands; ++b) {
      double frac = static_cast<double>(b) / static_cast<double>(kNumVocBands - 1);
      double fc = kFmin * std::pow(kFmax / kFmin, frac);
      computeSvfCoeffs(fc, safe_sr, kQ, g[b], k[b], a1[b], a2[b], a3[b]);
      boost[b] = (b >= 7 && b <= 13) ? 1.25f : 1.0f;
    }
    computeSvfCoeffs(5500.0, safe_sr, 0.7071, sib_g, sib_k, sib_a1, sib_a2, sib_a3);
  }

  void NovaPitchProcessor::StereoLane::updateVocoderVoices(const BlockParams& bp) {
    if (voiced)
      voc_last_midi = nearestScaleNote(detected_midi + smooth_delta_st, bp.key_root, bp.key_scale);
    else if (voc_last_midi < 24.0 || voc_last_midi > 96.0)
      voc_last_midi = 48.0 + static_cast<double>(bp.key_root);

    voc_smooth_midi += 0.35 * (voc_last_midi - voc_smooth_midi);
    double lead_midi = voc_smooth_midi;

    if (bp.vocoder_mode == 0) {
      // Mode 0: SMART CHORD (live held MIDI/IPC chord if active, else key-locked 4-voice diatonic chord)
      uint64_t lo = bp.held_lo;
      uint64_t hi = bp.held_hi;
      if ((lo | hi) != 0ULL) {
        int count = 0;
        uint64_t m = lo;
        while (m && count < kMaxVocVoices) {
          int bit = __builtin_ctzll(m);
          m &= (m - 1);
          auto& v = voc_voices[static_cast<size_t>(count)];
          v.freq_hz = midiToHz(static_cast<double>(bit));
          v.detune_l = 0.9962f - 0.0005f * static_cast<float>(count & 3);
          v.detune_r = 1.0038f + 0.0005f * static_cast<float>(count & 3);
          ++count;
        }
        m = hi;
        while (m && count < kMaxVocVoices) {
          int bit = __builtin_ctzll(m);
          m &= (m - 1);
          auto& v = voc_voices[static_cast<size_t>(count)];
          v.freq_hz = midiToHz(static_cast<double>(64 + bit));
          v.detune_l = 0.9962f - 0.0005f * static_cast<float>(count & 3);
          v.detune_r = 1.0038f + 0.0005f * static_cast<float>(count & 3);
          ++count;
        }
        voc_num_voices = std::max(1, count);
        float norm = 1.0f / std::sqrt(static_cast<float>(voc_num_voices));
        for (int i = 0; i < voc_num_voices; ++i) {
          auto& v = voc_voices[static_cast<size_t>(i)];
          float pan = (voc_num_voices > 1) ? (static_cast<float>(i) / static_cast<float>(voc_num_voices - 1) - 0.5f) : 0.0f;
          v.gain_l = norm * (0.85f - 0.30f * pan);
          v.gain_r = norm * (0.85f + 0.30f * pan);
          v.dt_l = std::clamp(v.freq_hz * v.detune_l * bp.inv_sr, 1e-5f, 0.45f);
          v.dt_r = std::clamp(v.freq_hz * v.detune_r * bp.inv_sr, 1e-5f, 0.45f);
          v.inv_dt_l = 1.0f / v.dt_l;
          v.inv_dt_r = 1.0f / v.dt_r;
        }
        return;
      }

      // Auto key-locked 4-voice diatonic chord: [root, +3rd, +5th, -12st]
      double root_m = std::clamp(lead_midi, 36.0, 84.0);
      double third_m = root_m + diatonicStepSemitones(root_m, +2, bp.key_root, bp.key_scale);
      double fifth_m = root_m + diatonicStepSemitones(root_m, +4, bp.key_root, bp.key_scale);
      double sub_m = std::max(28.0, root_m - 12.0);

      voc_num_voices = 4;
      const double notes[4] = { root_m, third_m, fifth_m, sub_m };
      const float gl[4] = { 0.56f, 0.62f, 0.38f, 0.52f };
      const float gr[4] = { 0.56f, 0.38f, 0.62f, 0.52f };
      const float dl[4] = { 0.9970f, 0.9950f, 0.9955f, 0.9990f };
      const float dr[4] = { 1.0030f, 1.0050f, 1.0045f, 1.0010f };
      for (int i = 0; i < 4; ++i) {
        voc_voices[static_cast<size_t>(i)].freq_hz = midiToHz(notes[i]);
        voc_voices[static_cast<size_t>(i)].gain_l = gl[i];
        voc_voices[static_cast<size_t>(i)].gain_r = gr[i];
        voc_voices[static_cast<size_t>(i)].detune_l = dl[i];
        voc_voices[static_cast<size_t>(i)].detune_r = dr[i];
      }
    }
    else if (bp.vocoder_mode == 1) {
      // Mode 1: TALKBOX SAW (tight phase-locked mono+octave bright pulse-saw tracking snapped F0)
      double f0_m = std::clamp(lead_midi, 34.0, 86.0);
      voc_num_voices = 3;
      voc_voices[0].freq_hz = midiToHz(f0_m);
      voc_voices[0].gain_l = 0.72f; voc_voices[0].gain_r = 0.72f;
      voc_voices[0].detune_l = 0.9992f; voc_voices[0].detune_r = 1.0008f;

      voc_voices[1].freq_hz = midiToHz(f0_m + 12.0);
      voc_voices[1].gain_l = 0.42f; voc_voices[1].gain_r = 0.42f;
      voc_voices[1].detune_l = 0.9988f; voc_voices[1].detune_r = 1.0012f;

      voc_voices[2].freq_hz = midiToHz(std::max(26.0, f0_m - 12.0));
      voc_voices[2].gain_l = 0.34f; voc_voices[2].gain_r = 0.34f;
      voc_voices[2].detune_l = 1.0f; voc_voices[2].detune_r = 1.0f;
    }
    else if (bp.vocoder_mode == 2) {
      // Mode 2: SUPERSAW 5THS (wide 6-voice stereo detuned supersaw root-12/root/+5th/+8va L/R spread)
      double r_m = std::clamp(lead_midi, 36.0, 80.0);
      voc_num_voices = 6;
      const double notes[6] = { std::max(26.0, r_m - 12.0), r_m, r_m, r_m + 7.0, r_m + 7.0, r_m + 12.0 };
      const float gl[6] = { 0.48f, 0.56f, 0.24f, 0.52f, 0.22f, 0.34f };
      const float gr[6] = { 0.48f, 0.24f, 0.56f, 0.22f, 0.52f, 0.34f };
      const float dl[6] = { 0.9985f, 0.9942f, 1.0052f, 0.9928f, 1.0068f, 0.9918f };
      const float dr[6] = { 1.0015f, 0.9955f, 1.0062f, 0.9940f, 1.0078f, 1.0082f };
      for (int i = 0; i < 6; ++i) {
        voc_voices[static_cast<size_t>(i)].freq_hz = midiToHz(notes[i]);
        voc_voices[static_cast<size_t>(i)].gain_l = gl[i];
        voc_voices[static_cast<size_t>(i)].gain_r = gr[i];
        voc_voices[static_cast<size_t>(i)].detune_l = dl[i];
        voc_voices[static_cast<size_t>(i)].detune_r = dr[i];
      }
    }
    else {
      // Mode 3: AIR WHISPER (filtered stereo breathy noise + soft octave triangle shimmer)
      double r_m = std::clamp(lead_midi, 36.0, 84.0);
      voc_num_voices = 2;
      voc_voices[0].freq_hz = midiToHz(r_m);
      voc_voices[0].gain_l = 0.32f; voc_voices[0].gain_r = 0.28f;
      voc_voices[0].detune_l = 0.9965f; voc_voices[0].detune_r = 1.0035f;

      voc_voices[1].freq_hz = midiToHz(r_m + 12.0);
      voc_voices[1].gain_l = 0.26f; voc_voices[1].gain_r = 0.30f;
      voc_voices[1].detune_l = 0.9950f; voc_voices[1].detune_r = 1.0050f;
    }

    for (int i = 0; i < voc_num_voices; ++i) {
      auto& v = voc_voices[static_cast<size_t>(i)];
      v.dt_l = std::clamp(v.freq_hz * v.detune_l * bp.inv_sr, 1e-5f, 0.45f);
      v.dt_r = std::clamp(v.freq_hz * v.detune_r * bp.inv_sr, 1e-5f, 0.45f);
      v.inv_dt_l = 1.0f / v.dt_l;
      v.inv_dt_r = 1.0f / v.dt_r;
    }
  }

  void NovaPitchProcessor::StereoLane::reset() {
    ring_l.fill(0.0f);
    ring_r.fill(0.0f);
    dbl_l.fill(0.0f);
    dbl_r.fill(0.0f);
    haas_l.fill(0.0f);
    haas_r.fill(0.0f);
    for (auto& g : grains)
      g.active = false;
    for (auto& hv : harm_voices)
      hv.reset();
    for (int b = 0; b < kNumVocBands; ++b) {
      voc_mod_ic1[b] = voc_mod_ic2[b] = 0.0f;
      voc_car_l_ic1[b] = voc_car_l_ic2[b] = 0.0f;
      voc_car_r_ic1[b] = voc_car_r_ic2[b] = 0.0f;
      voc_env[b] = 0.0f;
    }
    sib_l_ic1 = sib_l_ic2 = 0.0f;
    sib_r_ic1 = sib_r_ic2 = 0.0f;
    for (int i = 0; i < kMaxVocVoices; ++i) {
      voc_voices[static_cast<size_t>(i)].phase_l = 0.11f * static_cast<float>(i);
      voc_voices[static_cast<size_t>(i)].phase_r = 0.37f + 0.09f * static_cast<float>(i);
      if (voc_voices[static_cast<size_t>(i)].phase_r >= 1.0f)
        voc_voices[static_cast<size_t>(i)].phase_r -= 1.0f;
    }
    voc_last_midi = 60.0;
    voc_smooth_midi = 60.0;
    voc_mod_rms_sq = 0.0f;
    voc_out_rms_sq = 0.0f;
    voc_target_makeup = 2.4f;
    voc_makeup_smooth = 1.0f;
    voc_makeup_counter = 0;
    voc_noise_lp_l = 0.0f;
    voc_noise_lp_r = 0.0f;
    voc_rng_l = 0x2468ACE1u;
    voc_rng_r = 0x13579BDFu;
    voc_num_voices = 4;

    write_pos = 0;
    dbl_write = 0;
    haas_write = 0;
    hop_counter = 0;
    ratio_counter = 0;
    detected_period = 200.0;
    detected_midi = 60.0;
    voiced = false;
    target_delta_st = 0.0;
    smooth_delta_st = 0.0;
    cached_pitch_ratio = 1.0;
    dry_lag_smooth = 0.0;
    dry_lag_init = false;
    analysis_phase = 0.0;
    synth_accum = 0.0;
    harm_lp_l = 0.0;
    harm_lp_r = 0.0;
    dbl_phase_l = 0.0;
    dbl_phase_r = 0.5;
    dbl_lp_l = 0.0;
    dbl_lp_r = 0.0;
  }

  // 2x box-downsampled float YIN (24 kHz, W=256, tau_max~343) — auto-vectorizes 8-wide on AVX2!
  void NovaPitchProcessor::StereoLane::detectPitchYinHalfRate(double sample_rate, int key_root, int key_scale,
                                                              double snap, bool do_harmony, int harmony_mode) {
    double sr_half = sample_rate * 0.5;
    int tau_min = std::clamp(static_cast<int>(std::floor(sr_half / 1000.0)), 12, 128);
    int tau_max = std::clamp(static_cast<int>(std::ceil(sr_half / 70.0)), tau_min + 8, 384);
    int W = std::min(kYinWindowHalf, (kRingSize / 4) - tau_max - 4);
    if (W < 64)
      return;

    int total_half = W + tau_max;
    int64_t start_idx = write_pos - static_cast<int64_t>(total_half * 2);
    alignas(32) float m_half[kYinWindowHalf + 392];
    float energy = 0.0f;

    for (int i = 0; i < total_half; ++i) {
      int r0 = static_cast<int>((start_idx + 2 * i) & kRingMask);
      int r1 = (r0 + 1) & kRingMask;
      float m = 0.25f * (ring_l[static_cast<size_t>(r0)] + ring_r[static_cast<size_t>(r0)]
                       + ring_l[static_cast<size_t>(r1)] + ring_r[static_cast<size_t>(r1)]);
      m_half[i] = m;
      if (i >= tau_max)
        energy += m * m;
    }

    float rms = std::sqrt(energy / static_cast<float>(W));
    if (rms < 0.0025f) {
      voiced = false;
      target_delta_st *= 0.85;
      return;
    }

    float cmnd[392];
    cmnd[0] = 1.0f;
    float running_sum = 0.0f;
    int best_tau = -1;
    float min_val = 1e9f;
    int min_tau = -1;

    for (int tau = 1; tau <= tau_max; ++tau) {
      const float* a = m_half;
      const float* b = m_half + tau;
      float diff = 0.0f;
      for (int j = 0; j < W; ++j) {
        float d = a[j] - b[j];
        diff += d * d;
      }
      running_sum += diff;
      float val = (running_sum > 1e-10f) ? (diff * static_cast<float>(tau) / running_sum) : 1.0f;
      cmnd[tau] = val;

      if (tau >= tau_min) {
        if (val < min_val) {
          min_val = val;
          min_tau = tau;
        }
        if (best_tau < 0 && val < 0.22f) {
          best_tau = tau;
        }
        else if (best_tau > 0) {
          if (val < cmnd[best_tau])
            best_tau = tau;
          else
            break;
        }
      }
    }

    int chosen_tau = (best_tau > 0) ? best_tau : ((min_val < 0.42f) ? min_tau : -1);
    if (chosen_tau < tau_min || chosen_tau >= tau_max) {
      voiced = false;
      target_delta_st *= 0.90;
      return;
    }

    double refined_tau_half = static_cast<double>(chosen_tau);
    if (chosen_tau > tau_min && chosen_tau < tau_max) {
      double s0 = static_cast<double>(cmnd[chosen_tau - 1]);
      double s1 = static_cast<double>(cmnd[chosen_tau]);
      double s2 = static_cast<double>(cmnd[chosen_tau + 1]);
      double denom = (s0 - 2.0 * s1 + s2);
      if (std::abs(denom) > 1e-12) {
        double delta = 0.5 * (s0 - s2) / denom;
        refined_tau_half += std::clamp(delta, -0.5, 0.5);
      }
    }

    double refined_tau = refined_tau_half * 2.0;
    double f0 = sample_rate / std::max(16.0, refined_tau);
    if (f0 < 65.0 || f0 > 1050.0) {
      voiced = false;
      return;
    }

    voiced = true;
    detected_period = std::clamp(refined_tau, 40.0, 720.0);
    double midi_f = 69.0 + 12.0 * std::log2(f0 / 440.0);
    detected_midi = midi_f;

    double snap_delta = 0.0;
    if (snap > 1e-4) {
      double target_midi = nearestScaleNote(midi_f, key_root, key_scale);
      snap_delta = std::clamp((target_midi - midi_f) * snap, -6.0, 6.0);
    }
    target_delta_st = snap_delta;

    // Update exact diatonic harmony intervals (anchored to key/scale!)
    if (do_harmony) {
      double lead_midi = midi_f + snap_delta;
      if (harmony_mode == 0) { // 3rd Duet: +2 deg L, -2 deg R
        harm_voices[0].target_st = snap_delta + diatonicStepSemitones(lead_midi, +2, key_root, key_scale);
        harm_voices[1].target_st = snap_delta + diatonicStepSemitones(lead_midi, -2, key_root, key_scale);
      }
      else if (harmony_mode == 1) { // 3rd + 5th: +2 deg L, +4 deg R
        harm_voices[0].target_st = snap_delta + diatonicStepSemitones(lead_midi, +2, key_root, key_scale);
        harm_voices[1].target_st = snap_delta + diatonicStepSemitones(lead_midi, +4, key_root, key_scale);
      }
      else if (harmony_mode == 2) { // Octaves: -12 st L, +12 st R
        harm_voices[0].target_st = snap_delta - 12.0;
        harm_voices[1].target_st = snap_delta + 12.0;
      }
      else { // 4-Voice Choir: +3rd, +5th, -12, +12
        harm_voices[0].target_st = snap_delta + diatonicStepSemitones(lead_midi, +2, key_root, key_scale);
        harm_voices[1].target_st = snap_delta + diatonicStepSemitones(lead_midi, +4, key_root, key_scale);
        harm_voices[2].target_st = snap_delta - 12.0;
        harm_voices[3].target_st = snap_delta + 12.0;
      }
    }
  }

  void NovaPitchProcessor::StereoLane::processPair(float in_l, float in_r, float& out_l, float& out_r,
                                                   const BlockParams& bp, const VocoderCoeffCache& vc) {
    int w_idx = static_cast<int>(write_pos & kRingMask);
    ring_l[static_cast<size_t>(w_idx)] = in_l;
    ring_r[static_cast<size_t>(w_idx)] = in_r;

    float stage1_l = in_l;
    float stage1_r = in_r;

    bool need_yin = bp.do_pitch_or_formant || bp.do_harmony || bp.do_vocoder;
    if (need_yin) {
      if (++hop_counter >= bp.yin_hop) {
        hop_counter = 0;
        detectPitchYinHalfRate(bp.sr, bp.key_root, bp.key_scale, bp.snap, bp.do_harmony, bp.harmony_mode);
        if (bp.do_vocoder)
          updateVocoderVoices(bp);
      }

      if (++ratio_counter >= 16) {
        ratio_counter = 0;
        if (bp.do_pitch_or_formant) {
          double diff_st = target_delta_st - smooth_delta_st;
          if (std::abs(diff_st) > 1e-4) {
            smooth_delta_st += bp.speed_coeff_16 * diff_st;
            cached_pitch_ratio = std::exp2(smooth_delta_st * (1.0 / 12.0));
          }
        }
        if (bp.do_harmony) {
          int nv = (bp.harmony_mode == 3) ? 4 : 2;
          for (int v = 0; v < nv; ++v) {
            double dh = harm_voices[static_cast<size_t>(v)].target_st - harm_voices[static_cast<size_t>(v)].smooth_st;
            if (std::abs(dh) > 1e-4) {
              harm_voices[static_cast<size_t>(v)].smooth_st += std::max(0.25, bp.speed_coeff_16) * dh;
              harm_voices[static_cast<size_t>(v)].cached_ratio = std::exp2(
                  harm_voices[static_cast<size_t>(v)].smooth_st * (1.0 / 12.0));
            }
          }
        }
      }

      double T0 = voiced ? std::clamp(detected_period, 48.0, 640.0)
                         : std::clamp(bp.sr * 0.015, 256.0, 640.0);

      analysis_phase += 1.0;
      if (analysis_phase >= T0)
        analysis_phase -= T0 * std::floor(analysis_phase / T0);

      if (bp.do_pitch_or_formant) {
        double synth_period = std::clamp(T0 / std::max(0.5, cached_pitch_ratio), 32.0, 960.0);
        synth_accum += 1.0;

        if (synth_accum >= synth_period) {
          synth_accum -= synth_period;
          int slot = -1;
          double oldest_u = -1.0;
          for (int g = 0; g < kMaxGrains; ++g) {
            if (!grains[g].active) {
              slot = g;
              break;
            }
            double u = grains[g].age * grains[g].inv_len;
            if (u > oldest_u) {
              oldest_u = u;
              slot = g;
            }
          }
          if (slot >= 0) {
            double grain_len = 2.0 * T0;
            double half_span = 0.5 * grain_len * bp.half_span_mult + 12.0;
            double center_src = static_cast<double>(write_pos) - half_span - analysis_phase;
            grains[slot].active = true;
            grains[slot].center_src = center_src;
            grains[slot].len = grain_len;
            grains[slot].inv_len = 1.0 / std::max(1.0, grain_len);
            grains[slot].age = 0.0;
            grains[slot].formant_ratio = bp.formant_ratio;
          }
        }

        float sum_l = 0.0f, sum_r = 0.0f, sum_w = 0.0f;
        for (int g = 0; g < kMaxGrains; ++g) {
          if (!grains[g].active)
            continue;
          double u = grains[g].age * grains[g].inv_len;
          if (u >= 1.0) {
            grains[g].active = false;
            continue;
          }
          float w = hannLookup(u);
          double src_pos = grains[g].center_src + (grains[g].age - 0.5 * grains[g].len) * grains[g].formant_ratio;
          sum_l += w * readRingLinear(ring_l, src_pos);
          sum_r += w * readRingLinear(ring_r, src_pos);
          sum_w += w;
          grains[g].age += 1.0;
        }
        if (sum_w > 1e-4f) {
          float inv_w = 1.0f / std::max(0.5f, sum_w);
          stage1_l = sum_l * inv_w;
          stage1_r = sum_r * inv_w;
        }

        // Phase-aligned dry/wet pitch & formant stack (nova_pitch_mix < 1.0):
        // Tap dry chest voice from ring_l/ring_r at the nominal grain-center lookback offset.
        if (bp.pitch_mix < 0.999) {
          double target_lag = std::clamp(T0 * (1.5 + bp.half_span_mult) + 12.0, 64.0, 2048.0);
          if (!dry_lag_init) {
            dry_lag_smooth = target_lag;
            dry_lag_init = true;
          }
          else {
            dry_lag_smooth += 0.002 * (target_lag - dry_lag_smooth);
          }
          double dry_pos = static_cast<double>(write_pos) - dry_lag_smooth;
          float dry_l = readRingLinear(ring_l, dry_pos);
          float dry_r = readRingLinear(ring_r, dry_pos);
          float pm = static_cast<float>(bp.pitch_mix);
          stage1_l = (1.0f - pm) * dry_l + pm * stage1_l;
          stage1_r = (1.0f - pm) * dry_r + pm * stage1_r;
        }
      }

      // Engine 1 (v1.5): Key-Locked Diatonic Vocal Harmonizer (reusing ring_l/ring_r!)
      if (bp.do_harmony) {
        int nv = (bp.harmony_mode == 3) ? 4 : 2;
        float h_raw_l = 0.0f;
        float h_raw_r = 0.0f;

        for (int v = 0; v < nv; ++v) {
          auto& hv = harm_voices[static_cast<size_t>(v)];
          double ratio = std::clamp(hv.cached_ratio, 0.45, 2.25);
          double v_formant = 1.0;
          if (bp.harmony_mode == 2)
            v_formant = (v == 0) ? 0.92 : 1.08;
          else if (bp.harmony_mode == 3 && v >= 2)
            v_formant = (v == 2) ? 0.92 : 1.08;

          double h_period = std::clamp(T0 / ratio, 24.0, 1280.0);
          hv.synth_accum += 1.0;
          if (hv.synth_accum >= h_period) {
            hv.synth_accum -= h_period;
            int slot = -1;
            double oldest_u = -1.0;
            for (int g = 0; g < kMaxHarmGrains; ++g) {
              if (!hv.grains[g].active) {
                slot = g;
                break;
              }
              double u = hv.grains[g].age * hv.grains[g].inv_len;
              if (u > oldest_u) {
                oldest_u = u;
                slot = g;
              }
            }
            if (slot >= 0) {
              double glen = 2.0 * T0;
              double hspan = 0.5 * glen * std::max(1.0, v_formant) + 12.0;
              hv.grains[slot].active = true;
              hv.grains[slot].center_src = static_cast<double>(write_pos) - hspan - analysis_phase;
              hv.grains[slot].len = glen;
              hv.grains[slot].inv_len = 1.0 / std::max(1.0, glen);
              hv.grains[slot].age = 0.0;
              hv.grains[slot].formant_ratio = v_formant;
            }
          }

          float vs = 0.0f, vw = 0.0f;
          for (int g = 0; g < kMaxHarmGrains; ++g) {
            if (!hv.grains[g].active)
              continue;
            double u = hv.grains[g].age * hv.grains[g].inv_len;
            if (u >= 1.0) {
              hv.grains[g].active = false;
              continue;
            }
            float w = hannLookup(u);
            double src_pos = hv.grains[g].center_src + (hv.grains[g].age - 0.5 * hv.grains[g].len) * hv.grains[g].formant_ratio;
            float mono_s = 0.5f * (readRingLinear(ring_l, src_pos) + readRingLinear(ring_r, src_pos));
            vs += w * mono_s;
            vw += w;
            hv.grains[g].age += 1.0;
          }

          float sample_v = (vw > 1e-4f) ? (vs / std::max(0.5f, vw)) : 0.0f;
          float pan_l = (v == 0) ? 0.88f : ((v == 1) ? 0.25f : ((v == 2) ? 0.72f : 0.35f));
          float pan_r = (v == 0) ? 0.25f : ((v == 1) ? 0.88f : ((v == 2) ? 0.35f : 0.72f));
          float v_gain = (nv == 4) ? 0.42f : 0.65f;
          h_raw_l += sample_v * pan_l * v_gain;
          h_raw_r += sample_v * pan_r * v_gain;
        }

        haas_l[static_cast<size_t>(haas_write)] = h_raw_l;
        haas_r[static_cast<size_t>(haas_write)] = h_raw_r;
        int rl_idx = (haas_write - static_cast<int>(bp.harm_haas_l)) & kHaasMask;
        int rr_idx = (haas_write - static_cast<int>(bp.harm_haas_r)) & kHaasMask;
        haas_write = (haas_write + 1) & kHaasMask;

        harm_lp_l += bp.harm_lp_a * (static_cast<double>(haas_l[static_cast<size_t>(rl_idx)]) - harm_lp_l);
        harm_lp_r += bp.harm_lp_a * (static_cast<double>(haas_r[static_cast<size_t>(rr_idx)]) - harm_lp_r);

        float hm = static_cast<float>(bp.harmony_mix);
        stage1_l = stage1_l + hm * static_cast<float>(harm_lp_l);
        stage1_r = stage1_r + hm * static_cast<float>(harm_lp_r);
      }

      // Engine 2 (v1.6.2): Zero-Allocation 16-Band Key/Chord-Locked Stereo Polyphonic Vocoder
      // Branchless PolyBLEP carriers + cached AVX2-friendly SoA Cytomic TPT SVF bank + zero transcendentals
      if (bp.do_vocoder) {
        float car_l = 0.0f;
        float car_r = 0.0f;
        const int nv = voc_num_voices;

        if (bp.vocoder_mode == 3) {
          // Mode 3: AIR WHISPER — filtered stereo breathy noise + soft octave triangle shimmer
          float nl = xorshiftNoise(voc_rng_l);
          float nr = xorshiftNoise(voc_rng_r);
          voc_noise_lp_l += 0.32f * (nl - voc_noise_lp_l);
          voc_noise_lp_r += 0.32f * (nr - voc_noise_lp_r);
          car_l = 0.72f * (nl - 0.35f * voc_noise_lp_l);
          car_r = 0.72f * (nr - 0.35f * voc_noise_lp_r);

          for (int v = 0; v < nv; ++v) {
            auto& vv = voc_voices[static_cast<size_t>(v)];
            float pl = vv.phase_l + vv.dt_l;
            pl -= (pl >= 1.0f) ? 1.0f : 0.0f;
            vv.phase_l = pl;
            float pr = vv.phase_r + vv.dt_r;
            pr -= (pr >= 1.0f) ? 1.0f : 0.0f;
            vv.phase_r = pr;
            car_l += vv.gain_l * triangleWave(pl);
            car_r += vv.gain_r * triangleWave(pr);
          }
        }
        else if (bp.vocoder_mode == 2) {
          // Mode 2: SUPERSAW 5THS — pure branchless PolyBLEP stereo sawtooths
          for (int v = 0; v < nv; ++v) {
            auto& vv = voc_voices[static_cast<size_t>(v)];
            float pl = vv.phase_l + vv.dt_l;
            pl -= (pl >= 1.0f) ? 1.0f : 0.0f;
            vv.phase_l = pl;
            float pr = vv.phase_r + vv.dt_r;
            pr -= (pr >= 1.0f) ? 1.0f : 0.0f;
            vv.phase_r = pr;
            car_l += vv.gain_l * polyBlepSawBranchless(pl, vv.dt_l, vv.inv_dt_l);
            car_r += vv.gain_r * polyBlepSawBranchless(pr, vv.dt_r, vv.inv_dt_r);
          }
        }
        else {
          // Mode 0 (SMART CHORD) & Mode 1 (TALKBOX) — branchless PolyBLEP saw+pulse blend
          const float pulse_amt = (bp.vocoder_mode == 1) ? 0.32f : 0.20f;
          const float saw_amt = 1.0f - pulse_amt;
          for (int v = 0; v < nv; ++v) {
            auto& vv = voc_voices[static_cast<size_t>(v)];
            float pl = vv.phase_l + vv.dt_l;
            pl -= (pl >= 1.0f) ? 1.0f : 0.0f;
            vv.phase_l = pl;
            float pr = vv.phase_r + vv.dt_r;
            pr -= (pr >= 1.0f) ? 1.0f : 0.0f;
            vv.phase_r = pr;
            float sl = saw_amt * polyBlepSawBranchless(pl, vv.dt_l, vv.inv_dt_l)
                     + pulse_amt * polyBlepPulseBranchless(pl, vv.dt_l, vv.inv_dt_l, 0.35f);
            float sr_s = saw_amt * polyBlepSawBranchless(pr, vv.dt_r, vv.inv_dt_r)
                       + pulse_amt * polyBlepPulseBranchless(pr, vv.dt_r, vv.inv_dt_r, 0.35f);
            car_l += vv.gain_l * sl;
            car_r += vv.gain_r * sr_s;
          }
        }

        const float mod_mono = 0.5f * (stage1_l + stage1_r);
        const float voc_atk = bp.voc_atk;
        const float voc_rel = bp.voc_rel;
        const float* __restrict a1 = vc.a1;
        const float* __restrict a2 = vc.a2;
        const float* __restrict a3 = vc.a3;
        const float* __restrict kv = vc.k;
        const float* __restrict boost = vc.boost;
        float* __restrict m_ic1 = voc_mod_ic1;
        float* __restrict m_ic2 = voc_mod_ic2;
        float* __restrict cl_ic1 = voc_car_l_ic1;
        float* __restrict cl_ic2 = voc_car_l_ic2;
        float* __restrict cr_ic1 = voc_car_r_ic1;
        float* __restrict cr_ic2 = voc_car_r_ic2;
        float* __restrict env_arr = voc_env;

        float voc_sum_l = 0.0f;
        float voc_sum_r = 0.0f;

        // 16 independent SoA bands -> auto-vectorizes 8-wide in AVX2 (2 SIMD passes per sample!)
        for (int b = 0; b < kNumVocBands; ++b) {
          const float ba1 = a1[b];
          const float ba2 = a2[b];
          const float ba3 = a3[b];
          const float bk = kv[b];

          const float mv3 = mod_mono - m_ic2[b];
          const float mv1 = ba1 * m_ic1[b] + ba2 * mv3;
          const float mv2 = m_ic2[b] + ba2 * m_ic1[b] + ba3 * mv3;
          m_ic1[b] = 2.0f * mv1 - m_ic1[b];
          m_ic2[b] = 2.0f * mv2 - m_ic2[b];

          const float rect = std::fabs(bk * mv1);
          const float cur_env = env_arr[b];
          const float coeff = (rect > cur_env) ? voc_atk : voc_rel;
          const float next_env = cur_env + coeff * (rect - cur_env);
          env_arr[b] = next_env;

          const float lv3 = car_l - cl_ic2[b];
          const float lv1 = ba1 * cl_ic1[b] + ba2 * lv3;
          const float lv2 = cl_ic2[b] + ba2 * cl_ic1[b] + ba3 * lv3;
          cl_ic1[b] = 2.0f * lv1 - cl_ic1[b];
          cl_ic2[b] = 2.0f * lv2 - cl_ic2[b];

          const float rv3 = car_r - cr_ic2[b];
          const float rv1 = ba1 * cr_ic1[b] + ba2 * rv3;
          const float rv2 = cr_ic2[b] + ba2 * cr_ic1[b] + ba3 * rv3;
          cr_ic1[b] = 2.0f * rv1 - cr_ic1[b];
          cr_ic2[b] = 2.0f * rv2 - cr_ic2[b];

          const float env_g = next_env * boost[b] * bk;
          voc_sum_l += lv1 * env_g;
          voc_sum_r += rv1 * env_g;
        }

        // Unvoiced sibilance pass-through (>5.5 kHz cached HPF)
        const float sib_l = svfProcessHighpass(stage1_l, sib_l_ic1, sib_l_ic2,
                                               vc.sib_a1, vc.sib_a2, vc.sib_a3, vc.sib_k);
        const float sib_r = svfProcessHighpass(stage1_r, sib_r_ic1, sib_r_ic2,
                                               vc.sib_a1, vc.sib_a2, vc.sib_a3, vc.sib_k);

        // RMS makeup gain for unity loudness (target refreshed every 16 samples; smoothed per sample)
        const float mod_sq = 0.5f * (stage1_l * stage1_l + stage1_r * stage1_r);
        const float raw_sq = 0.5f * (voc_sum_l * voc_sum_l + voc_sum_r * voc_sum_r);
        voc_mod_rms_sq += bp.voc_rms_coeff * (mod_sq - voc_mod_rms_sq);
        voc_out_rms_sq += bp.voc_rms_coeff * (raw_sq - voc_out_rms_sq);

        if ((++voc_makeup_counter & 15) == 0) {
          float tgt = 2.4f;
          if (voc_mod_rms_sq > 1e-8f && voc_out_rms_sq > 1e-10f)
            tgt = std::clamp(std::sqrt(voc_mod_rms_sq / voc_out_rms_sq), 0.75f, 4.8f);
          voc_target_makeup = tgt;
        }
        voc_makeup_smooth += 0.002f * (voc_target_makeup - voc_makeup_smooth);

        const float voc_wet_l = fastTanh((voc_sum_l * voc_makeup_smooth + 0.22f * sib_l) * 0.65f) * 1.538f;
        const float voc_wet_r = fastTanh((voc_sum_r * voc_makeup_smooth + 0.22f * sib_r) * 0.65f) * 1.538f;

        const float vm = static_cast<float>(bp.vocoder_mix);
        stage1_l = (1.0f - vm) * stage1_l + vm * voc_wet_l;
        stage1_r = (1.0f - vm) * stage1_r + vm * voc_wet_r;
      }
    }

    write_pos += 1;

    // Stage 2: ±12 cent L/R velvet micro-doubler
    if (bp.do_double) {
      int dw_idx = static_cast<int>(dbl_write & kRingMask);
      dbl_l[static_cast<size_t>(dw_idx)] = stage1_l;
      dbl_r[static_cast<size_t>(dw_idx)] = stage1_r;

      dbl_phase_l += bp.rate_l;
      if (dbl_phase_l >= 1.0) dbl_phase_l -= 1.0;
      double p_l1 = dbl_phase_l;
      double p_l2 = (dbl_phase_l >= 0.5) ? (dbl_phase_l - 0.5) : (dbl_phase_l + 0.5);
      float w_l1 = hannLookup(p_l1);
      float w_l2 = hannLookup(p_l2);
      double d_l1 = bp.base_l + (1.0 - p_l1) * bp.win_samples;
      double d_l2 = bp.base_l + (1.0 - p_l2) * bp.win_samples;
      double wet_l = w_l1 * readRingLinear(dbl_l, static_cast<double>(dbl_write) - d_l1)
                   + w_l2 * readRingLinear(dbl_l, static_cast<double>(dbl_write) - d_l2);

      dbl_phase_r += bp.rate_r;
      if (dbl_phase_r >= 1.0) dbl_phase_r -= 1.0;
      double p_r1 = dbl_phase_r;
      double p_r2 = (dbl_phase_r >= 0.5) ? (dbl_phase_r - 0.5) : (dbl_phase_r + 0.5);
      float w_r1 = hannLookup(p_r1);
      float w_r2 = hannLookup(p_r2);
      double d_r1 = bp.base_r + p_r1 * bp.win_samples;
      double d_r2 = bp.base_r + p_r2 * bp.win_samples;
      double wet_r = w_r1 * readRingLinear(dbl_r, static_cast<double>(dbl_write) - d_r1)
                   + w_r2 * readRingLinear(dbl_r, static_cast<double>(dbl_write) - d_r2);

      dbl_lp_l += bp.lp_a * (wet_l - dbl_lp_l);
      dbl_lp_r += bp.lp_a * (wet_r - dbl_lp_r);

      dbl_write += 1;

      out_l = static_cast<float>(bp.dry_g * stage1_l + bp.wet_g * dbl_lp_l);
      out_r = static_cast<float>(bp.dry_g * stage1_r + bp.wet_g * dbl_lp_r);
    }
    else {
      out_l = stage1_l;
      out_r = stage1_r;
    }
  }

  NovaPitchProcessor::NovaPitchProcessor() : Processor(kNumInputs, 1) {
    (void)getHannLut();
    hardReset();
  }

  void NovaPitchProcessor::hardReset() {
    lanes_[0].reset();
    lanes_[1].reset();
  }

  bool NovaPitchProcessor::isActive() const {
    if (input(kPitchSnap)->source && input(kPitchSnap)->at(0)[0] >= 1e-4f) return true;
    if (input(kFormantShift)->source && std::abs(input(kFormantShift)->at(0)[0]) >= 1e-3f) return true;
    if (input(kVocalDouble)->source && input(kVocalDouble)->at(0)[0] >= 1e-4f) return true;
    if (input(kHarmonyMix)->source && input(kHarmonyMix)->at(0)[0] >= 1e-4f) return true;
    if (input(kVocoderMix)->source && input(kVocoderMix)->at(0)[0] >= 1e-4f) return true;
    return false;
  }

  void NovaPitchProcessor::process(int num_samples) {
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }

  void NovaPitchProcessor::processWithInput(const poly_float* audio_in, int num_samples) {
    poly_float* audio_out = output()->buffer;

    double snap = input(kPitchSnap)->source ? std::clamp(static_cast<double>(input(kPitchSnap)->at(0)[0]), 0.0, 1.0) : 0.0;
    double speed = input(kPitchSpeed)->source ? std::clamp(static_cast<double>(input(kPitchSpeed)->at(0)[0]), 0.0, 1.0) : 0.5;
    double formant_st = input(kFormantShift)->source ? std::clamp(static_cast<double>(input(kFormantShift)->at(0)[0]), -12.0, 12.0) : 0.0;
    double dbl_mix = input(kVocalDouble)->source ? std::clamp(static_cast<double>(input(kVocalDouble)->at(0)[0]), 0.0, 1.0) : 0.0;
    int key_root = input(kKeyRoot)->source ? (((static_cast<int>(std::lround(input(kKeyRoot)->at(0)[0])) % 12) + 12) % 12) : 0;
    int key_scale = input(kKeyScale)->source ? std::clamp(static_cast<int>(std::lround(input(kKeyScale)->at(0)[0])), 0, nova_key::kNumScales - 1) : 0;
    double harm_mix = input(kHarmonyMix)->source ? std::clamp(static_cast<double>(input(kHarmonyMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    int harm_mode = input(kHarmonyMode)->source ? std::clamp(static_cast<int>(std::lround(input(kHarmonyMode)->at(0)[0])), 0, 3) : 0;
    double pitch_mix = input(kPitchMix)->source ? std::clamp(static_cast<double>(input(kPitchMix)->at(0)[0]), 0.0, 1.0) : 1.0;
    double vocoder_mix = input(kVocoderMix)->source ? std::clamp(static_cast<double>(input(kVocoderMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    int vocoder_mode = input(kVocoderMode)->source ? std::clamp(static_cast<int>(std::lround(input(kVocoderMode)->at(0)[0])), 0, 3) : 0;

    bool do_pf = ((snap >= 1e-4) || (std::abs(formant_st) >= 1e-3)) && (pitch_mix >= 1e-4);

    // Zero-latency, bit-transparent, zero-CPU bypass when all stages are off (100% backward-compatible!)
    if (!do_pf && dbl_mix < 1e-4 && harm_mix < 1e-4 && vocoder_mix < 1e-4) {
      if (audio_out != audio_in)
        utils::copyBuffer(audio_out, audio_in, num_samples);
      if (telemetry_) {
        telemetry_->pitch_detected_midi.store(0.0f, std::memory_order_relaxed);
        telemetry_->pitch_error_cents.store(0.0f, std::memory_order_relaxed);
        telemetry_->harmony_active_voices.store(0u, std::memory_order_relaxed);
      }
      return;
    }

    BlockParams bp;
    bp.sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    bp.snap = snap;
    bp.pitch_mix = pitch_mix;
    bp.formant_ratio = std::exp2(formant_st * (1.0 / 12.0));
    bp.half_span_mult = std::max(1.0, bp.formant_ratio);
    bp.dbl_mix = dbl_mix;
    bp.harmony_mix = harm_mix;
    bp.harmony_mode = harm_mode;
    bp.vocoder_mix = vocoder_mix;
    bp.vocoder_mode = vocoder_mode;
    bp.held_lo = held_notes_lo_ ? held_notes_lo_->load(std::memory_order_relaxed) : 0ULL;
    bp.held_hi = held_notes_hi_ ? held_notes_hi_->load(std::memory_order_relaxed) : 0ULL;
    bp.key_root = key_root;
    bp.key_scale = key_scale;
    bp.do_pitch_or_formant = do_pf;
    bp.do_harmony = (harm_mix >= 1e-4);
    bp.do_vocoder = (vocoder_mix >= 1e-4);
    bp.do_double = (dbl_mix >= 1e-4);
    bp.yin_hop = (snap < 1e-4 && !bp.do_harmony && !bp.do_vocoder) ? kYinHopFormantOnly : kYinHopSnap;

    double tau_s = 0.002 * std::pow(60.0, 1.0 - speed); // 120ms (0.0) -> 2ms (1.0)
    bp.speed_coeff_16 = 1.0 - std::exp(-16.0 / std::max(1.0, bp.sr * tau_s));

    if (bp.do_harmony) {
      bp.harm_haas_l = std::clamp(bp.sr * 0.018, 64.0, static_cast<double>(kHaasSize - 16));
      bp.harm_haas_r = std::clamp(bp.sr * 0.025, 96.0, static_cast<double>(kHaasSize - 16));
      bp.harm_lp_a = std::clamp(1.0 - std::exp(-kPitchTwoPi * 6500.0 / bp.sr), 0.05, 0.95);
    }

    if (bp.do_vocoder) {
      if (std::abs(bp.sr - coeff_sr_) > 1e-3) {
        coeff_cache_.ensure(bp.sr);
        coeff_sr_ = bp.sr;
      }
      bp.voc_atk = coeff_cache_.voc_atk;
      bp.voc_rel = coeff_cache_.voc_rel;
      bp.voc_rms_coeff = coeff_cache_.voc_rms_coeff;
      bp.inv_sr = coeff_cache_.inv_sr;
      lanes_[0].updateVocoderVoices(bp);
    }

    if (bp.do_double) {
      bp.win_samples = std::clamp(bp.sr * 0.032, 512.0, 1800.0);
      bp.rate_l = (kPlus12CentsRatio - 1.0) / bp.win_samples;
      bp.rate_r = (1.0 - kMinus12CentsRatio) / bp.win_samples;
      bp.base_l = bp.sr * 0.014;
      bp.base_r = bp.sr * 0.021;
      bp.lp_a = std::clamp(1.0 - std::exp(-kPitchTwoPi * 6500.0 / bp.sr), 0.05, 0.95);
      bp.dry_g = std::sqrt(std::max(0.0, 1.0 - 0.35 * dbl_mix));
      bp.wet_g = 0.65 * dbl_mix;
    }

    bool has_pair1 = false;
    for (int i = 0; i < num_samples; ++i) {
      if (std::abs(audio_in[i][2]) > 1e-7f || std::abs(audio_in[i][3]) > 1e-7f) {
        has_pair1 = true;
        break;
      }
    }
    if (has_pair1 && bp.do_vocoder) {
      lanes_[1].updateVocoderVoices(bp);
    }

    for (int i = 0; i < num_samples; ++i) {
      float out0 = 0.0f, out1 = 0.0f, out2 = 0.0f, out3 = 0.0f;
      lanes_[0].processPair(audio_in[i][0], audio_in[i][1], out0, out1, bp, coeff_cache_);
      if (has_pair1)
        lanes_[1].processPair(audio_in[i][2], audio_in[i][3], out2, out3, bp, coeff_cache_);
      audio_out[i] = poly_float(out0, out1, out2, out3);
    }

    if (telemetry_) {
      bool v = lanes_[0].voiced && (bp.do_pitch_or_formant || bp.do_harmony || bp.do_vocoder);
      float det_midi = v ? static_cast<float>(lanes_[0].detected_midi) : 0.0f;
      float err_ct = 0.0f;
      if (v) {
        double target_midi = nearestScaleNote(lanes_[0].detected_midi, bp.key_root, bp.key_scale);
        double out_midi = lanes_[0].detected_midi + (bp.do_pitch_or_formant ? lanes_[0].smooth_delta_st : 0.0);
        err_ct = static_cast<float>(std::clamp((out_midi - target_midi) * 100.0, -50.0, 50.0));
      }
      uint32_t harm_v = (bp.do_harmony && lanes_[0].voiced)
          ? (bp.harmony_mode == 3 ? 4u : 2u)
          : (bp.do_vocoder ? static_cast<uint32_t>(std::clamp(lanes_[0].voc_num_voices, 0, 8)) : 0u);
      telemetry_->pitch_detected_midi.store(det_midi, std::memory_order_relaxed);
      telemetry_->pitch_error_cents.store(err_ct, std::memory_order_relaxed);
      telemetry_->harmony_active_voices.store(harm_v, std::memory_order_relaxed);
    }
  }

} // namespace vital
