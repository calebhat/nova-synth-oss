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

    const std::array<float, kHannLutSize + 1>& getSinPowLut() {
      static const std::array<float, kHannLutSize + 1> lut = []() {
        std::array<float, kHannLutSize + 1> t{};
        for (int i = 0; i <= kHannLutSize; ++i) {
          double u = static_cast<double>(i) / static_cast<double>(kHannLutSize);
          t[static_cast<size_t>(i)] = static_cast<float>(std::sin(kPitchPi * u));
        }
        return t;
      }();
      return lut;
    }

    inline float sinPowLookup(double u) {
      const auto& lut = getSinPowLut();
      double f = u * static_cast<double>(kHannLutSize);
      int idx = static_cast<int>(f);
      if (idx < 0 || idx >= kHannLutSize)
        return 0.0f;
      float frac = static_cast<float>(f - static_cast<double>(idx));
      return lut[static_cast<size_t>(idx)] + frac * (lut[static_cast<size_t>(idx + 1)] - lut[static_cast<size_t>(idx)]);
    }

    inline float readRingCubic(const std::array<float, 8192>& ring, double pos) {
      int64_t i1 = static_cast<int64_t>(std::floor(pos));
      float t = static_cast<float>(pos - static_cast<double>(i1));
      int idx0 = static_cast<int>((i1 - 1) & 8191);
      int idx1 = static_cast<int>(i1 & 8191);
      int idx2 = (idx1 + 1) & 8191;
      int idx3 = (idx1 + 2) & 8191;
      float y0 = ring[static_cast<size_t>(idx0)];
      float y1 = ring[static_cast<size_t>(idx1)];
      float y2 = ring[static_cast<size_t>(idx2)];
      float y3 = ring[static_cast<size_t>(idx3)];
      float c0 = y1;
      float c1 = 0.5f * (y2 - y0);
      float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
      float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
      return ((c3 * t + c2) * t + c1) * t + c0;
    }

    inline double median3(double a, double b, double c) noexcept {
      if (a > b) std::swap(a, b);
      if (b > c) std::swap(b, c);
      if (a > b) std::swap(a, b);
      return b;
    }

    inline int effectiveScaleMask(int key_root, int key_scale, int note_mask) noexcept {
      if (note_mask > 0)
        return note_mask & 0x0FFF;
      return nova_key::scaleBitmask(key_root, key_scale);
    }

    inline bool isNoteInScale(double midi_note, int key_root, int key_scale, int note_mask = 0) noexcept {
      int mask = effectiveScaleMask(key_root, key_scale, note_mask);
      if (mask == 0)
        return true;
      int n = static_cast<int>(std::lround(midi_note));
      int pc = ((n % 12) + 12) % 12;
      return (mask & (1 << pc)) != 0;
    }

    inline double nearestScaleNote(double midi_float, int key_root, int key_scale, int note_mask = 0) {
      int mask = effectiveScaleMask(key_root, key_scale, note_mask);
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

    // Step strictly by diatonic scale degrees through effectiveScaleMask (fallback +4/+7 if Chromatic)
    inline double diatonicStepSemitones(double midi_float, int degree_steps, int key_root, int key_scale, int note_mask = 0) {
      int mask = effectiveScaleMask(key_root, key_scale, note_mask);
      if (mask == 0 || mask == 0x0FFF) {
        if (degree_steps == 2) return 4.0;
        if (degree_steps == -2) return -3.0;
        if (degree_steps == 4) return 7.0;
        return static_cast<double>(degree_steps) * 2.0;
      }

      int anchor = static_cast<int>(std::lround(nearestScaleNote(midi_float, key_root, key_scale, note_mask)));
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

    inline float svfProcessLowpass(float v0, float& ic1eq, float& ic2eq,
                                   float a1, float a2, float a3) noexcept {
      float v3 = v0 - ic2eq;
      float v1 = a1 * ic1eq + a2 * v3;
      float v2 = ic2eq + a2 * ic1eq + a3 * v3;
      ic1eq = 2.0f * v1 - ic1eq;
      ic2eq = 2.0f * v2 - ic2eq;
      return v2;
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
    voc_noise_lp_a = static_cast<float>(std::clamp(1.0 - std::exp(-kPitchTwoPi * 2900.0 / safe_sr), 0.02, 0.85));
    voc_makeup_a = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, safe_sr * 0.0104)));
    voc_voice_smooth_a = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, safe_sr * 0.004)));

    constexpr double kFmin = 95.0;
    constexpr double kFmax = 11500.0;
    constexpr double kQ = 4.2;
    for (int b = 0; b < kNumVocBands; ++b) {
      double frac = static_cast<double>(b) / static_cast<double>(kNumVocBands - 1);
      double fc = kFmin * std::pow(kFmax / kFmin, frac);
      computeSvfCoeffs(fc, safe_sr, kQ, g[b], k[b], a1[b], a2[b], a3[b]);
      // Classic analog vocoder alternating synthesis band polarity slashes midpoint comb ripple (~4.8 dB -> ~1.5 dB)
      float pol = (b & 1) ? -1.0f : 1.0f;
      boost[b] = pol * ((b >= 7 && b <= 13) ? 1.25f : 1.0f);
    }
    computeSvfCoeffs(5500.0, safe_sr, 0.7071, sib_g, sib_k, sib_a1, sib_a2, sib_a3);
  }

  void NovaPitchProcessor::StereoLane::updateVocoderVoices(const BlockParams& bp, bool apply_glide) {
    if (voiced) {
      voc_last_midi = has_locked_target
          ? locked_target_midi
          : nearestScaleNote(center_midi, bp.key_root, bp.key_scale, bp.note_mask);
    }
    else if (voc_last_midi < 24.0 || voc_last_midi > 96.0) {
      voc_last_midi = 48.0 + static_cast<double>(bp.key_root);
    }

    if (apply_glide)
      voc_smooth_midi += bp.voc_glide_hop_a * (voc_last_midi - voc_smooth_midi);
    double lead_midi = voc_smooth_midi;

    auto commitVoiceTargets = [&]() {
      for (int i = 0; i < voc_num_voices; ++i) {
        auto& v = voc_voices[static_cast<size_t>(i)];
        v.target_dt_l = std::clamp(v.freq_hz * v.detune_l * bp.inv_sr, 1e-5f, 0.45f);
        v.target_dt_r = std::clamp(v.freq_hz * v.detune_r * bp.inv_sr, 1e-5f, 0.45f);
        if (!v.initialized) {
          v.dt_l = v.target_dt_l;
          v.dt_r = v.target_dt_r;
          v.inv_dt_l = 1.0f / v.dt_l;
          v.inv_dt_r = 1.0f / v.dt_r;
          v.initialized = true;
        }
      }
      for (int i = voc_num_voices; i < kMaxVocVoices; ++i) {
        auto& v = voc_voices[static_cast<size_t>(i)];
        v.target_gain_l = 0.0f;
        v.target_gain_r = 0.0f;
      }
    };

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
          v.target_gain_l = norm * (0.85f - 0.30f * pan);
          v.target_gain_r = norm * (0.85f + 0.30f * pan);
        }
        commitVoiceTargets();
        return;
      }

      // Auto key-locked 4-voice diatonic chord: [root, +3rd, +5th, -12st]
      double root_m = std::clamp(lead_midi, 36.0, 84.0);
      double third_m = root_m + diatonicStepSemitones(root_m, +2, bp.key_root, bp.key_scale, bp.note_mask);
      double fifth_m = root_m + diatonicStepSemitones(root_m, +4, bp.key_root, bp.key_scale, bp.note_mask);
      double sub_m = std::max(28.0, root_m - 12.0);

      voc_num_voices = 4;
      const double notes[4] = { root_m, third_m, fifth_m, sub_m };
      const float gl[4] = { 0.56f, 0.62f, 0.38f, 0.52f };
      const float gr[4] = { 0.56f, 0.38f, 0.62f, 0.52f };
      const float dl[4] = { 0.9970f, 0.9950f, 0.9955f, 0.9990f };
      const float dr[4] = { 1.0030f, 1.0050f, 1.0045f, 1.0010f };
      for (int i = 0; i < 4; ++i) {
        voc_voices[static_cast<size_t>(i)].freq_hz = midiToHz(notes[i]);
        voc_voices[static_cast<size_t>(i)].target_gain_l = gl[i];
        voc_voices[static_cast<size_t>(i)].target_gain_r = gr[i];
        voc_voices[static_cast<size_t>(i)].detune_l = dl[i];
        voc_voices[static_cast<size_t>(i)].detune_r = dr[i];
      }
    }
    else if (bp.vocoder_mode == 1) {
      // Mode 1: TALKBOX SAW (tight phase-locked mono+octave bright pulse-saw tracking snapped F0)
      double f0_m = std::clamp(lead_midi, 34.0, 86.0);
      voc_num_voices = 3;
      voc_voices[0].freq_hz = midiToHz(f0_m);
      voc_voices[0].target_gain_l = 0.72f; voc_voices[0].target_gain_r = 0.72f;
      voc_voices[0].detune_l = 0.9992f; voc_voices[0].detune_r = 1.0008f;

      voc_voices[1].freq_hz = midiToHz(f0_m + 12.0);
      voc_voices[1].target_gain_l = 0.42f; voc_voices[1].target_gain_r = 0.42f;
      voc_voices[1].detune_l = 0.9988f; voc_voices[1].detune_r = 1.0012f;

      voc_voices[2].freq_hz = midiToHz(std::max(26.0, f0_m - 12.0));
      voc_voices[2].target_gain_l = 0.34f; voc_voices[2].target_gain_r = 0.34f;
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
        voc_voices[static_cast<size_t>(i)].target_gain_l = gl[i];
        voc_voices[static_cast<size_t>(i)].target_gain_r = gr[i];
        voc_voices[static_cast<size_t>(i)].detune_l = dl[i];
        voc_voices[static_cast<size_t>(i)].detune_r = dr[i];
      }
    }
    else {
      // Mode 3: AIR WHISPER (filtered stereo breathy noise + soft octave triangle shimmer)
      double r_m = std::clamp(lead_midi, 36.0, 84.0);
      voc_num_voices = 2;
      voc_voices[0].freq_hz = midiToHz(r_m);
      voc_voices[0].target_gain_l = 0.32f; voc_voices[0].target_gain_r = 0.28f;
      voc_voices[0].detune_l = 0.9965f; voc_voices[0].detune_r = 1.0035f;

      voc_voices[1].freq_hz = midiToHz(r_m + 12.0);
      voc_voices[1].target_gain_l = 0.26f; voc_voices[1].target_gain_r = 0.30f;
      voc_voices[1].detune_l = 0.9950f; voc_voices[1].detune_r = 1.0050f;
    }

    commitVoiceTargets();
  }

  void NovaPitchProcessor::StereoLane::updateMidiVocalVoices(const BlockParams& bp) {
    // Collect up to 4 held MIDI notes (preserve existing slot assignments first to prevent voice glitches!)
    std::array<int, 16> held_notes{};
    int held_count = 0;
    uint64_t m = bp.held_lo;
    while (m && held_count < 16) {
      int bit = __builtin_ctzll(m);
      m &= (m - 1ULL);
      held_notes[static_cast<size_t>(held_count++)] = bit;
    }
    m = bp.held_hi;
    while (m && held_count < 16) {
      int bit = __builtin_ctzll(m);
      m &= (m - 1ULL);
      held_notes[static_cast<size_t>(held_count++)] = 64 + bit;
    }

    // Mark currently active slots still held vs released
    std::array<bool, 16> note_assigned{};
    for (int v = 0; v < kMaxMidiVocalVoices; ++v) {
      auto& mv = mv_voices[static_cast<size_t>(v)];
      mv.held = false;
      if (mv.midi_note >= 0) {
        for (int i = 0; i < held_count; ++i) {
          if (held_notes[static_cast<size_t>(i)] == mv.midi_note) {
            mv.held = true;
            note_assigned[static_cast<size_t>(i)] = true;
            break;
          }
        }
      }
    }

    // Assign any unassigned held notes (prefer lowest/inner musical voices, stealing free or quietest released slot)
    for (int i = 0; i < held_count; ++i) {
      if (note_assigned[static_cast<size_t>(i)])
        continue;
      int note = held_notes[static_cast<size_t>(i)];
      int slot = -1;
      for (int v = 0; v < kMaxMidiVocalVoices; ++v) {
        if (!mv_voices[static_cast<size_t>(v)].held && mv_voices[static_cast<size_t>(v)].env < 1e-4f) {
          slot = v;
          break;
        }
      }
      if (slot < 0) {
        float quietest = 1e9f;
        for (int v = 0; v < kMaxMidiVocalVoices; ++v) {
          if (!mv_voices[static_cast<size_t>(v)].held && mv_voices[static_cast<size_t>(v)].env < quietest) {
            quietest = mv_voices[static_cast<size_t>(v)].env;
            slot = v;
          }
        }
      }
      if (slot < 0)
        break;
      auto& mv = mv_voices[static_cast<size_t>(slot)];
      bool was_idle = (mv.env < 1e-4f);
      mv.midi_note = note;
      mv.held = true;
      if (was_idle) {
        for (auto& g : mv.grains) g.active = false;
        mv.synth_accum = 0.0;
      }
    }

    // Update pitch ratios anchored to live detected F0 (with smooth E3 fallback before pitch locks)
    static constexpr float kPanL[kMaxMidiVocalVoices] = { 0.88f, 0.28f, 0.72f, 0.44f };
    static constexpr float kPanR[kMaxMidiVocalVoices] = { 0.28f, 0.88f, 0.44f, 0.72f };
    const double src_midi = (voiced && detected_midi >= 28.0 && detected_midi <= 96.0)
                                ? detected_midi
                                : (voc_last_midi >= 28.0 && voc_last_midi <= 96.0 ? voc_last_midi : 52.0);
    for (int v = 0; v < kMaxMidiVocalVoices; ++v) {
      auto& mv = mv_voices[static_cast<size_t>(v)];
      mv.pan_l = kPanL[v];
      mv.pan_r = kPanR[v];
      if (mv.midi_note >= 0) {
        double target_ratio = std::clamp(std::exp2((static_cast<double>(mv.midi_note) - src_midi) * (1.0 / 12.0)), 0.25, 4.0);
        if (!mv.held || mv.env < 0.01f)
          mv.cached_ratio = target_ratio;
        else
          mv.cached_ratio += 0.35 * (target_ratio - mv.cached_ratio);
      }
    }
    mv_last_held_lo = bp.held_lo;
    mv_last_held_hi = bp.held_hi;
  }

  void NovaPitchProcessor::StereoLane::reset() {
    ring_l.fill(0.0f);
    ring_r.fill(0.0f);
    ring_aa_l.fill(0.0f);
    ring_aa_r.fill(0.0f);
    ring_lpf.fill(0.0f);
    dbl_l.fill(0.0f);
    dbl_r.fill(0.0f);
    haas_l.fill(0.0f);
    haas_r.fill(0.0f);
    aa_l_ic1 = aa_l_ic2 = 0.0f;
    aa_r_ic1 = aa_r_ic2 = 0.0f;
    for (auto& g : grains)
      g.active = false;
    for (auto& hv : harm_voices)
      hv.reset();
    for (auto& mv : mv_voices)
      mv.reset();
    mv_mix_smooth = 0.0f;
    mv_hp_l = mv_hp_r = 0.0f;
    mv_lp_l = mv_lp_r = 0.0f;
    mv_in_env = 0.0f;
    mv_norm_smooth = 0.55f;
    was_mv_active = false;
    mv_last_held_lo = 0ULL;
    mv_last_held_hi = 0ULL;
    pm_buf.fill(0.0);
    pm_head = 0;
    pm_count = 0;
    last_pm_pos = 0.0;
    pm_seeded = false;
    pm_polarity = 1.0f;
    pre_dc_x = 0.0f;
    pre_dc_y = 0.0f;
    pre_lp_y = 0.0f;
    pre_hf_x = 0.0f;
    hf_rms_sq = 0.0f;
    lf_rms_sq = 0.0f;
    midi_med_buf = { 60.0, 60.0, 60.0 };
    midi_med_idx = 0;
    midi_med_init = false;
    raw_last_midi = 60.0;
    octave_jump_streak = 0;
    center_win.fill(60.0);
    center_win_head = 0;
    center_win_count = 0;
    center_win_sum = 0.0;
    center_midi = 60.0;
    locked_target_midi = 60.0;
    has_locked_target = false;
    jump_confirm_hops = 0;
    voiced_hold_hops = 0;
    unvoiced_hops = 0;
    onset_hops = 0;
    smooth_base_pitch = 60.0;
    base_pitch_init = false;
    cached_out_period = 200.0;
    voiced_wet_env = 0.0f;
    for (int b = 0; b < kNumVocBands; ++b) {
      voc_mod_ic1[b] = voc_mod_ic2[b] = 0.0f;
      voc_car_l_ic1[b] = voc_car_l_ic2[b] = 0.0f;
      voc_car_r_ic1[b] = voc_car_r_ic2[b] = 0.0f;
      voc_env[b] = 0.0f;
    }
    sib_l_ic1 = sib_l_ic2 = 0.0f;
    sib_r_ic1 = sib_r_ic2 = 0.0f;
    for (int i = 0; i < kMaxVocVoices; ++i) {
      auto& v = voc_voices[static_cast<size_t>(i)];
      v.phase_l = 0.11f * static_cast<float>(i);
      v.phase_r = 0.37f + 0.09f * static_cast<float>(i);
      if (v.phase_r >= 1.0f)
        v.phase_r -= 1.0f;
      v.gain_l = v.gain_r = 0.0f;
      v.target_gain_l = v.target_gain_r = 0.0f;
      v.initialized = false;
    }
    voc_last_midi = 60.0;
    voc_smooth_midi = 60.0;
    voc_mod_rms_sq = 0.0f;
    voc_out_rms_sq = 0.0f;
    voc_target_makeup = 2.4f;
    voc_makeup_smooth = 2.4f;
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
    harm_hp_l = 0.0;
    harm_hp_r = 0.0;
    harm_voiced_env = 0.0f;
    harm_mix_smooth = 0.0f;
    last_harmony_mode = -1;
    was_harm_active = false;
    voc_mix_smooth = 0.0f;
    was_voc_active = false;
    dbl_phase_l = 0.0;
    dbl_phase_r = 0.5;
    dbl_lp_l = 0.0;
    dbl_lp_r = 0.0;
    dbl_hp_l = 0.0;
    dbl_hp_r = 0.0;
    dbl_mix_smooth = 0.0;
    was_double_active = false;
  }

  // 2x box-downsampled float YIN (24 kHz, W=384, pre-filtered, octave-jump guarded,
  // 3-frame median filtered, vibrato-canceling note-center tracker + hysteresis note lock!)
  void NovaPitchProcessor::StereoLane::detectPitchYinHalfRate(const BlockParams& bp) {
    const double sample_rate = bp.sr;
    const double sr_half = sample_rate * 0.5;
    const int tau_min = std::clamp(static_cast<int>(std::floor(sr_half / 1000.0)), 12, 128);
    const int tau_max = std::clamp(static_cast<int>(std::ceil(sr_half / 65.0)), tau_min + 8, 408);
    const int W = std::min(kYinWindowHalf, (kRingSize / 2) - tau_max - 8);
    if (W < 64)
      return;

    const int total_half = W + tau_max;
    const int64_t start_idx = write_pos - static_cast<int64_t>(total_half * 2);
    alignas(32) float m_half[kYinWindowHalf + 424];
    float energy = 0.0f;

    for (int i = 0; i < total_half; ++i) {
      int r0 = static_cast<int>((start_idx + 2 * i) & kRingMask);
      int r1 = (r0 + 1) & kRingMask;
      float m = 0.5f * (ring_lpf[static_cast<size_t>(r0)] + ring_lpf[static_cast<size_t>(r1)]);
      m_half[i] = m;
      if (i >= tau_max)
        energy += m * m;
    }

    auto handleUnvoiced = [&]() {
      if (voiced_hold_hops > 0) {
        --voiced_hold_hops;
        // Hold last trusted period & pitch target across tiny (<21ms) consonant/fry dropouts
        voiced = true;
      }
      else {
        voiced = false;
        ++unvoiced_hops;
        target_delta_st *= 0.90;
        if (unvoiced_hops > 10) {
          midi_med_init = false;
          center_win_count = 0;
          center_win_head = 0;
          center_win_sum = 0.0;
          has_locked_target = false;
          base_pitch_init = false;
          jump_confirm_hops = 0;
          octave_jump_streak = 0;
          pm_seeded = false;
        }
      }
    };

    float rms = std::sqrt(energy / static_cast<float>(W));
    if (rms < 0.0020f) {
      handleUnvoiced();
      return;
    }

    const bool prev_voiced = (voiced_hold_hops > 0);
    // Hop-0 Sibilant & Breath Voicing Guard: reject HF-dominated consonants (s/sh/f/t/h)
    // immediately even when close-mic proximity rumble leaks low-end energy into YIN.
    const float hf_lf_ratio = hf_rms_sq / (lf_rms_sq + 1e-10f);
    const float sibilant_thresh = prev_voiced ? 5.5f : 3.5f;
    if (hf_lf_ratio > sibilant_thresh) {
      voiced_hold_hops = 0;
      handleUnvoiced();
      return;
    }

    float cmnd[424];
    cmnd[0] = 1.0f;
    float running_sum = 0.0f;

    for (int tau = 1; tau <= tau_max; ++tau) {
      const float* a = m_half;
      const float* b = m_half + tau;
      float diff = 0.0f;
      for (int j = 0; j < W; ++j) {
        float d = a[j] - b[j];
        diff += d * d;
      }
      running_sum += diff;
      cmnd[tau] = (running_sum > 1e-10f) ? (diff * static_cast<float>(tau) / running_sum) : 1.0f;
    }

    const float voice_thresh = prev_voiced ? 0.28f : 0.19f;

    // Collect local minima in [tau_min, tau_max]
    int first_strong_tau = -1;
    int deepest_tau = -1;
    float deepest_val = 1e9f;

    int cand_taus[32];
    int num_cands = 0;

    for (int tau = tau_min; tau < tau_max; ++tau) {
      float v = cmnd[tau];
      if (v <= cmnd[tau - 1] && v < cmnd[tau + 1]) {
        if (v < deepest_val) {
          deepest_val = v;
          deepest_tau = tau;
        }
        if (first_strong_tau < 0 && v < 0.15f)
          first_strong_tau = tau;
        if (v < voice_thresh && num_cands < 32)
          cand_taus[num_cands++] = tau;
      }
    }

    int chosen_tau = (first_strong_tau > 0) ? first_strong_tau
                                            : ((deepest_val < voice_thresh) ? deepest_tau : -1);
    if (chosen_tau < tau_min || chosen_tau >= tau_max) {
      handleUnvoiced();
      return;
    }

    // Octave-jump / subharmonic continuity guard: if chosen_tau flips ~1 octave from recent pitch
    // while a valid local minimum exists near raw_last_midi, prefer the continuous track
    // (real intentional octave leaps still commit cleanly after 3 consecutive hops = ~8ms).
    if (prev_voiced && num_cands > 1) {
      double chosen_f0 = sr_half / static_cast<double>(chosen_tau);
      double chosen_midi = 69.0 + 12.0 * std::log2(std::max(1.0, chosen_f0) / 440.0);
      double jump_st = std::abs(chosen_midi - raw_last_midi);
      if (jump_st > 9.5 && jump_st < 14.5) {
        int cont_tau = -1;
        float cont_val = 1e9f;
        for (int c = 0; c < num_cands; ++c) {
          int ct = cand_taus[c];
          double cf0 = sr_half / static_cast<double>(ct);
          double cmidi = 69.0 + 12.0 * std::log2(std::max(1.0, cf0) / 440.0);
          if (std::abs(cmidi - raw_last_midi) < 2.8 && cmnd[ct] < 0.26f && cmnd[ct] < cont_val) {
            cont_val = cmnd[ct];
            cont_tau = ct;
          }
        }
        if (cont_tau > 0 && octave_jump_streak < 3) {
          ++octave_jump_streak;
          chosen_tau = cont_tau;
        }
        else {
          octave_jump_streak = 0;
        }
      }
      else {
        octave_jump_streak = 0;
      }
    }
    else {
      octave_jump_streak = 0;
    }

    // Parabolic sub-sample refinement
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
    if (f0 < 62.0 || f0 > 1050.0) {
      handleUnvoiced();
      return;
    }

    const bool is_new_onset = (!prev_voiced && unvoiced_hops > 4) || !midi_med_init;
    voiced = true;
    voiced_hold_hops = 4; // ~10.7ms hangover @ 48kHz/128 hop (bridges fry, stays crisp on consonants)
    unvoiced_hops = 0;
    if (is_new_onset)
      onset_hops = 0;
    else if (onset_hops < 256)
      ++onset_hops;

    auto computeBaseTarget = [&](double c_midi, double tgt_midi) -> double {
      double raw_err = tgt_midi - c_midi;
      double eff_err = raw_err;
      if (bp.humanize > 1e-4) {
        double tol = bp.humanize * 0.35; // 0..35 cent soft-knee expressive deadzone
        double aerr = std::abs(raw_err);
        if (aerr <= tol)
          eff_err = raw_err * 0.15;
        else
          eff_err = (raw_err >= 0.0 ? 1.0 : -1.0) * (0.15 * tol + (aerr - tol));
      }
      return c_midi + eff_err * bp.snap;
    };

    double raw_midi = 69.0 + 12.0 * std::log2(f0 / 440.0);
    raw_last_midi = raw_midi;

    // 3-frame median filter removes single-hop YIN spikes with zero phase lag on smooth pitch contours
    if (is_new_onset) {
      midi_med_buf = { raw_midi, raw_midi, raw_midi };
      midi_med_idx = 0;
      midi_med_init = true;
    }
    else {
      midi_med_buf[static_cast<size_t>(midi_med_idx)] = raw_midi;
      midi_med_idx = (midi_med_idx + 1) % 3;
    }
    double p_inst = median3(midi_med_buf[0], midi_med_buf[1], midi_med_buf[2]);
    detected_midi = p_inst;
    detected_period = std::clamp(sample_rate / std::max(50.0, static_cast<double>(midiToHz(p_inst))), 40.0, 760.0);

    // Vibrato-canceling note-center tracker (~185ms moving average -> exact notch at ~5.4Hz vibrato!)
    // Resets cleanly on voiced onsets and genuine melodic note jumps (>0.78st sustained or >1.35st immediate).
    const int win_len = std::clamp(static_cast<int>(std::lround(0.185 * sample_rate / std::max(1, bp.yin_hop))),
                                   16, kCenterWinMax);
    if (is_new_onset || center_win_count == 0) {
      center_win[0] = p_inst;
      center_win_head = 1 % win_len;
      center_win_count = 1;
      center_win_sum = p_inst;
      center_midi = p_inst;
      jump_confirm_hops = 0;
      locked_target_midi = nearestScaleNote(center_midi, bp.key_root, bp.key_scale, bp.note_mask);
      has_locked_target = true;
      double base_target = computeBaseTarget(center_midi, locked_target_midi);
      smooth_base_pitch = (bp.speed_instant || bp.snap < 1e-4) ? base_target : p_inst;
      base_pitch_init = true;
    }
    else {
      double dev = p_inst - center_midi;
      double adev = std::abs(dev);
      bool do_jump = false;
      if (adev > 1.35) {
        do_jump = true;
      }
      else if (adev > 0.78) {
        if (++jump_confirm_hops >= 2)
          do_jump = true;
      }
      else {
        jump_confirm_hops = 0;
      }

      if (do_jump) {
        // Preserve C0 pitch continuity when resetting center window onto the new note!
        double old_out = smooth_base_pitch + std::clamp(dev, -1.5, 1.5) * (1.0 - bp.smooth);
        center_win[0] = p_inst;
        center_win_head = 1 % win_len;
        center_win_count = 1;
        center_win_sum = p_inst;
        center_midi = p_inst;
        jump_confirm_hops = 0;
        onset_hops = 0;
        double new_cand = nearestScaleNote(center_midi, bp.key_root, bp.key_scale, bp.note_mask);
        locked_target_midi = new_cand;
        has_locked_target = true;
        if (bp.speed_instant && bp.snap >= 1e-4)
          smooth_base_pitch = computeBaseTarget(center_midi, locked_target_midi);
        else
          smooth_base_pitch = old_out;
      }
      else {
        if (center_win_count < win_len) {
          center_win[static_cast<size_t>(center_win_head)] = p_inst;
          center_win_sum += p_inst;
          ++center_win_count;
          center_win_head = (center_win_head + 1) % win_len;
        }
        else {
          center_win_sum -= center_win[static_cast<size_t>(center_win_head)];
          center_win[static_cast<size_t>(center_win_head)] = p_inst;
          center_win_sum += p_inst;
          center_win_head = (center_win_head + 1) % win_len;
        }
        center_midi = center_win_sum / static_cast<double>(std::max(1, center_win_count));
      }

      // Hysteresis scale-note lock anchored to center_midi (NOT raw vibrato!)
      double cand = nearestScaleNote(center_midi, bp.key_root, bp.key_scale, bp.note_mask);
      if (!has_locked_target || !isNoteInScale(locked_target_midi, bp.key_root, bp.key_scale, bp.note_mask)) {
        locked_target_midi = cand;
        has_locked_target = true;
      }
      else if (cand != locked_target_midi) {
        double dist_cur = std::abs(center_midi - locked_target_midi);
        double dist_cand = std::abs(center_midi - cand);
        // 22-cent hysteresis margin (must cross 11 cents past exact midpoint to switch)
        if (dist_cand + 0.22 < dist_cur)
          locked_target_midi = cand;
      }
    }

    // Immediate pitch-target update on hop (zero extra 16-sample lag on instant/fast settings)
    double base_target = computeBaseTarget(center_midi, locked_target_midi);
    if (bp.snap < 1e-4)
      smooth_base_pitch = center_midi;
    else if (bp.speed_instant)
      smooth_base_pitch = base_target;

    double vib = std::clamp(detected_midi - center_midi, -1.5, 1.5);
    double p_out = smooth_base_pitch + vib * (1.0 - bp.smooth);
    double delta_st = std::clamp(p_out - detected_midi, -6.0, 6.0);
    p_out = detected_midi + delta_st;
    target_delta_st = delta_st;
    smooth_delta_st = delta_st;
    cached_pitch_ratio = std::exp2(delta_st * (1.0 / 12.0));
    cached_out_period = std::clamp(sample_rate / std::max(40.0, static_cast<double>(midiToHz(p_out))), 32.0, 960.0);

    // Update exact diatonic harmony intervals anchored to locked center pitch!
    if (bp.do_harmony) {
      double lead_midi = (bp.snap > 0.25) ? locked_target_midi : center_midi;
      double lead_delta = std::clamp(p_out - detected_midi, -6.0, 6.0);
      if (bp.harmony_mode == 0) { // 3rd Duet: +2 deg L, -2 deg R
        harm_voices[0].target_st = lead_delta + diatonicStepSemitones(lead_midi, +2, bp.key_root, bp.key_scale, bp.note_mask);
        harm_voices[1].target_st = lead_delta + diatonicStepSemitones(lead_midi, -2, bp.key_root, bp.key_scale, bp.note_mask);
      }
      else if (bp.harmony_mode == 1) { // 3rd + 5th: +2 deg L, +4 deg R
        harm_voices[0].target_st = lead_delta + diatonicStepSemitones(lead_midi, +2, bp.key_root, bp.key_scale, bp.note_mask);
        harm_voices[1].target_st = lead_delta + diatonicStepSemitones(lead_midi, +4, bp.key_root, bp.key_scale, bp.note_mask);
      }
      else if (bp.harmony_mode == 2) { // Octaves: -12 st L, +12 st R
        harm_voices[0].target_st = lead_delta - 12.0;
        harm_voices[1].target_st = lead_delta + 12.0;
      }
      else { // 4-Voice Choir: +3rd, +5th, -12, +12
        harm_voices[0].target_st = lead_delta + diatonicStepSemitones(lead_midi, +2, bp.key_root, bp.key_scale, bp.note_mask);
        harm_voices[1].target_st = lead_delta + diatonicStepSemitones(lead_midi, +4, bp.key_root, bp.key_scale, bp.note_mask);
        harm_voices[2].target_st = lead_delta - 12.0;
        harm_voices[3].target_st = lead_delta + 12.0;
      }
      int nv = (bp.harmony_mode == 3) ? 4 : 2;
      for (int v = 0; v < nv; ++v) {
        auto& hv = harm_voices[static_cast<size_t>(v)];
        if (!hv.initialized) {
          hv.smooth_st = hv.target_st;
          hv.cached_ratio = std::exp2(hv.smooth_st * (1.0 / 12.0));
          hv.initialized = true;
        }
      }
    }
  }

  void NovaPitchProcessor::StereoLane::updatePitchMarks(double T0) {
    if (!voiced || write_pos < static_cast<int64_t>(2.0 * T0) + 4)
      return;

    auto pushMark = [&](double pos) {
      pm_buf[static_cast<size_t>(pm_head)] = pos;
      pm_head = (pm_head + 1) % kMaxPitchMarks;
      if (pm_count < kMaxPitchMarks)
        ++pm_count;
      last_pm_pos = pos;
    };

    if (!pm_seeded) {
      int64_t i_start = std::max<int64_t>(write_pos - kRingSize + 4,
                                          write_pos - static_cast<int64_t>(std::ceil(1.5 * T0)));
      int64_t i_end = std::max<int64_t>(i_start + 1,
                                        write_pos - static_cast<int64_t>(std::floor(0.35 * T0)));
      float max_v = -1e9f;
      float min_v = 1e9f;
      int64_t max_i = i_start;
      int64_t min_i = i_start;
      for (int64_t i = i_start; i <= i_end; ++i) {
        float v = ring_lpf[static_cast<size_t>(i & kRingMask)];
        if (v > max_v) { max_v = v; max_i = i; }
        if (v < min_v) { min_v = v; min_i = i; }
      }
      pm_polarity = (max_v >= -min_v) ? 1.0f : -1.0f;
      int64_t best_i = (pm_polarity > 0.0f) ? max_i : min_i;
      double peak_pos = static_cast<double>(best_i);
      if (best_i > i_start && best_i < i_end) {
        double s0 = static_cast<double>(pm_polarity * ring_lpf[static_cast<size_t>((best_i - 1) & kRingMask)]);
        double s1 = static_cast<double>(pm_polarity * ring_lpf[static_cast<size_t>(best_i & kRingMask)]);
        double s2 = static_cast<double>(pm_polarity * ring_lpf[static_cast<size_t>((best_i + 1) & kRingMask)]);
        double denom = (s0 - 2.0 * s1 + s2);
        if (std::abs(denom) > 1e-12)
          peak_pos += std::clamp(0.5 * (s0 - s2) / denom, -0.5, 0.5);
      }
      pm_seeded = true;
      pushMark(peak_pos);
      return;
    }

    if (static_cast<double>(write_pos) - last_pm_pos > 4.0 * T0) {
      last_pm_pos = static_cast<double>(write_pos) - 1.5 * T0;
    }

    int guard = 0;
    while (static_cast<double>(write_pos) >= last_pm_pos + 1.24 * T0 + 2.0 && guard < 4) {
      ++guard;
      int64_t i_start = static_cast<int64_t>(std::floor(last_pm_pos + 0.78 * T0));
      int64_t i_end = static_cast<int64_t>(std::ceil(last_pm_pos + 1.22 * T0));
      i_start = std::max<int64_t>(i_start, write_pos - kRingSize + 4);
      i_end = std::min<int64_t>(i_end, write_pos - 1);
      if (i_end <= i_start + 1) {
        pushMark(last_pm_pos + T0);
        continue;
      }

      float best_v = -1e9f;
      int64_t best_i = static_cast<int64_t>(std::llround(last_pm_pos + T0));
      for (int64_t i = i_start; i <= i_end; ++i) {
        float v = pm_polarity * ring_lpf[static_cast<size_t>(i & kRingMask)];
        if (v > best_v) {
          best_v = v;
          best_i = i;
        }
      }

      double peak_pos = (best_v > 1e-5f) ? static_cast<double>(best_i) : (last_pm_pos + T0);
      if (best_v > 1e-5f && best_i > i_start && best_i < i_end) {
        double s0 = static_cast<double>(pm_polarity * ring_lpf[static_cast<size_t>((best_i - 1) & kRingMask)]);
        double s1 = static_cast<double>(pm_polarity * ring_lpf[static_cast<size_t>(best_i & kRingMask)]);
        double s2 = static_cast<double>(pm_polarity * ring_lpf[static_cast<size_t>((best_i + 1) & kRingMask)]);
        double denom = (s0 - 2.0 * s1 + s2);
        if (std::abs(denom) > 1e-12)
          peak_pos += std::clamp(0.5 * (s0 - s2) / denom, -0.5, 0.5);
      }
      pushMark(peak_pos);
    }
  }

  double NovaPitchProcessor::StereoLane::findBestPitchMark(double half_span, double fallback_phase, double T0,
                                                           double formant_ratio, double grain_len) const {
    const double drift_back = std::max(0.0, 1.0 - formant_ratio) * grain_len;
    const double max_safe = static_cast<double>(write_pos) - half_span - 2.0;
    const double min_safe = static_cast<double>(write_pos) - static_cast<double>(kRingSize) + half_span + drift_back + 16.0;
    const double max_age = half_span + 3.5 * T0 + 32.0;
    if (voiced) {
      for (int k = 0; k < pm_count; ++k) {
        int idx = (pm_head - 1 - k + kMaxPitchMarks) % kMaxPitchMarks;
        double pm = pm_buf[static_cast<size_t>(idx)];
        if (static_cast<double>(write_pos) - pm > max_age)
          break;
        if (pm <= max_safe && pm >= min_safe)
          return pm;
      }
    }
    return std::clamp(static_cast<double>(write_pos) - half_span - fallback_phase, min_safe, max_safe);
  }

  void NovaPitchProcessor::StereoLane::processPair(float in_l, float in_r, float& out_l, float& out_r,
                                                   const BlockParams& bp, const VocoderCoeffCache& vc) {
    int w_idx = static_cast<int>(write_pos & kRingMask);
    ring_l[static_cast<size_t>(w_idx)] = in_l;
    ring_r[static_cast<size_t>(w_idx)] = in_r;
    if (bp.use_formant_aa || bp.use_midi_vocal_aa) {
      ring_aa_l[static_cast<size_t>(w_idx)] = svfProcessLowpass(in_l, aa_l_ic1, aa_l_ic2, bp.aa_a1, bp.aa_a2, bp.aa_a3);
      ring_aa_r[static_cast<size_t>(w_idx)] = svfProcessLowpass(in_r, aa_r_ic1, aa_r_ic2, bp.aa_a1, bp.aa_a2, bp.aa_a3);
    }

    // Analysis-only DC block + 950Hz LPF + HF/LF energy envelopes for clean YIN,
    // sub-sample glottal pitch marks, and Hop-0 sibilant/breath rejection.
    float mono_in = 0.5f * (in_l + in_r);
    float dc_out = mono_in - pre_dc_x + 0.992f * pre_dc_y;
    pre_dc_x = mono_in;
    pre_dc_y = dc_out;
    pre_lp_y += bp.lpf_yin_a * (dc_out - pre_lp_y);
    ring_lpf[static_cast<size_t>(w_idx)] = pre_lp_y;
    float hf_in = mono_in - pre_hf_x;
    pre_hf_x = mono_in;
    hf_rms_sq += bp.env_4ms_a * (hf_in * hf_in - hf_rms_sq);
    lf_rms_sq += bp.env_4ms_a * (pre_lp_y * pre_lp_y - lf_rms_sq);

    float stage1_l = in_l;
    float stage1_r = in_r;

    const bool run_harmony = bp.do_harmony || (harm_mix_smooth > 1e-4f);
    const bool run_midi_vocal = bp.do_midi_vocal || (mv_mix_smooth > 1e-4f);
    const bool run_vocoder = bp.do_vocoder || (voc_mix_smooth > 1e-4f);
    bool need_yin = bp.do_pitch_or_formant || run_harmony || run_midi_vocal || run_vocoder;
    if (need_yin) {
      if (++hop_counter >= bp.yin_hop) {
        hop_counter = 0;
        detectPitchYinHalfRate(bp);
        if (run_vocoder)
          updateVocoderVoices(bp, true);
        if (run_midi_vocal)
          updateMidiVocalVoices(bp);
      }

      if (++ratio_counter >= 16) {
        ratio_counter = 0;
        if (bp.do_pitch_or_formant) {
          if (voiced && base_pitch_init) {
            double raw_err = locked_target_midi - center_midi;
            double eff_err = raw_err;
            if (bp.humanize > 1e-4) {
              double tol = bp.humanize * 0.35;
              double aerr = std::abs(raw_err);
              if (aerr <= tol)
                eff_err = raw_err * 0.15;
              else
                eff_err = (raw_err >= 0.0 ? 1.0 : -1.0) * (0.15 * tol + (aerr - tol));
            }
            double base_target = center_midi + eff_err * bp.snap;
            if (bp.snap < 1e-4) {
              smooth_base_pitch = center_midi;
            }
            else if (bp.speed_instant) {
              smooth_base_pitch = base_target;
            }
            else {
              double coeff = bp.speed_coeff_16;
              if (bp.humanize > 1e-4 && onset_hops < 17)
                coeff /= (1.0 + 1.8 * bp.humanize);
              smooth_base_pitch += coeff * (base_target - smooth_base_pitch);
            }

            double vib = std::clamp(detected_midi - center_midi, -1.5, 1.5);
            double p_out = smooth_base_pitch + vib * (1.0 - bp.smooth);
            double delta_st = std::clamp(p_out - detected_midi, -6.0, 6.0);
            p_out = detected_midi + delta_st;
            smooth_delta_st = delta_st;
            cached_pitch_ratio = std::exp2(delta_st * (1.0 / 12.0));
            cached_out_period = std::clamp(bp.sr / std::max(40.0, static_cast<double>(midiToHz(p_out))), 32.0, 960.0);
          }
          else {
            smooth_delta_st *= 0.96;
            cached_pitch_ratio = std::exp2(smooth_delta_st * (1.0 / 12.0));
            cached_out_period = std::clamp(detected_period / std::max(0.5, cached_pitch_ratio), 32.0, 960.0);
          }
        }
        if (run_harmony) {
          if (bp.harmony_mode != last_harmony_mode) {
            for (auto& hv : harm_voices)
              hv.initialized = false;
            last_harmony_mode = bp.harmony_mode;
          }
          int nv = (bp.harmony_mode == 3) ? 4 : 2;
          for (int v = 0; v < nv; ++v) {
            auto& hv = harm_voices[static_cast<size_t>(v)];
            if (!hv.initialized && voiced && std::abs(hv.target_st) > 1e-4) {
              hv.smooth_st = hv.target_st;
              hv.cached_ratio = std::exp2(hv.smooth_st * (1.0 / 12.0));
              hv.initialized = true;
            }
            else {
              double dh = hv.target_st - hv.smooth_st;
              if (std::abs(dh) > 1e-4) {
                hv.smooth_st += std::max(0.25, bp.speed_coeff_16) * dh;
                hv.cached_ratio = std::exp2(hv.smooth_st * (1.0 / 12.0));
              }
            }
          }
        }
      }

      // Hold last valid detected_period across unvoiced edges (never slam to 75Hz!)
      double T0 = std::clamp(detected_period, 48.0, 720.0);

      analysis_phase += 1.0;
      if (analysis_phase >= T0)
        analysis_phase -= T0 * std::floor(analysis_phase / T0);

      updatePitchMarks(T0);

      if (bp.do_pitch_or_formant) {
        double synth_period = (voiced && base_pitch_init)
            ? cached_out_period
            : std::clamp(T0 / std::max(0.5, cached_pitch_ratio), 32.0, 960.0);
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
            // Exact COLA window (2 * synth_period) + sub-sample age keeps grain center timing
            // 100% decoupled from input T0 vibrato (eliminates d(T0)/dt FM sidebands!).
            double grain_len = 2.0 * std::clamp(synth_period, 32.0, std::min(960.0, 1.6 * T0));
            double half_span = 0.5 * grain_len * bp.half_span_mult + 4.0;
            double center_src = findBestPitchMark(half_span, analysis_phase, T0, bp.formant_ratio, grain_len);
            grains[slot].active = true;
            grains[slot].center_src = center_src;
            grains[slot].len = grain_len;
            grains[slot].inv_len = 1.0 / std::max(1.0, grain_len);
            grains[slot].age = synth_accum;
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
          const bool use_aa = (bp.use_formant_aa && grains[g].formant_ratio > 1.02);
          sum_l += w * readRingCubic(use_aa ? ring_aa_l : ring_l, src_pos);
          sum_r += w * readRingCubic(use_aa ? ring_aa_r : ring_r, src_pos);
          sum_w += w;
          grains[g].age += 1.0;
        }
        if (sum_w > 1e-4f) {
          float inv_w = 1.0f / std::max(0.5f, sum_w);
          stage1_l = sum_l * inv_w;
          stage1_r = sum_r * inv_w;
        }

        // Track phase-aligned dry lookback lag for both unvoiced consonant pass-through and dry/wet mix
        double target_lag = std::clamp(T0 * (1.25 + 0.5 * bp.half_span_mult) + 4.0, 64.0, 2048.0);
        if (!dry_lag_init) {
          dry_lag_smooth = target_lag;
          dry_lag_init = true;
        }
        else {
          dry_lag_smooth += 0.002 * (target_lag - dry_lag_smooth);
        }

        // Clean consonant/sibilant bypass when unvoiced (also protects s/sh/f/t under formant shift!)
        const bool is_unvoiced_sibilant = (!voiced && (hf_rms_sq > 2.5f * lf_rms_sq));
        float target_ve = (voiced || (bp.has_formant_shift && !is_unvoiced_sibilant)) ? 1.0f : 0.0f;
        voiced_wet_env += ((target_ve > voiced_wet_env) ? 0.008f : 0.005f) * (target_ve - voiced_wet_env);
        float eff_wet = static_cast<float>(bp.pitch_mix) * voiced_wet_env;
        if (eff_wet < 0.999f) {
          double dry_pos = static_cast<double>(write_pos) - dry_lag_smooth;
          float dry_l = readRingCubic(ring_l, dry_pos);
          float dry_r = readRingCubic(ring_r, dry_pos);
          stage1_l = (1.0f - eff_wet) * dry_l + eff_wet * stage1_l;
          stage1_r = (1.0f - eff_wet) * dry_r + eff_wet * stage1_r;
        }
      }

      // Engine 1 (v1.5+): Key-Locked Diatonic Vocal Harmonizer (voicing-gated, cubic sub-sample TD-PSOLA + wet HPF)
      if (run_harmony) {
        if (!was_harm_active) {
          haas_l.fill(0.0f);
          haas_r.fill(0.0f);
          harm_lp_l = harm_lp_r = 0.0;
          harm_hp_l = harm_hp_r = 0.0;
          harm_voiced_env = voiced ? 1.0f : 0.0f;
          for (auto& hv : harm_voices)
            hv.reset();
          last_harmony_mode = bp.harmony_mode;
          was_harm_active = true;
        }

        float hm_tgt = static_cast<float>(bp.harmony_mix);
        harm_mix_smooth += bp.smooth_4ms_a * (hm_tgt - harm_mix_smooth);
        if (!bp.do_harmony && harm_mix_smooth < 1e-4f)
          harm_mix_smooth = 0.0f;

        float hv_tgt = voiced ? 1.0f : 0.0f;
        harm_voiced_env += ((hv_tgt > harm_voiced_env) ? bp.harm_atk_a : bp.harm_rel_a) * (hv_tgt - harm_voiced_env);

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
              // Upward shifts use exact 2*h_period COLA (eliminates 4-grain smearing); downward uses 2*T0 glottal pulse
              double glen = (ratio >= 1.0)
                  ? (2.0 * std::clamp(h_period, 32.0, 1.5 * T0))
                  : (2.0 * std::clamp(T0, 48.0, 720.0));
              double hspan = 0.5 * glen * std::max(1.0, v_formant) + 4.0;
              hv.grains[slot].active = true;
              hv.grains[slot].center_src = findBestPitchMark(hspan, analysis_phase, T0, v_formant, glen);
              hv.grains[slot].len = glen;
              hv.grains[slot].inv_len = 1.0 / std::max(1.0, glen);
              hv.grains[slot].age = hv.synth_accum;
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
            float mono_s = 0.5f * (readRingCubic(ring_l, src_pos) + readRingCubic(ring_r, src_pos));
            vs += w * mono_s;
            vw += w;
            hv.grains[g].age += 1.0;
          }

          // Pure unclipped Hann overlap for downward shifts (fixes trapezoid AM buzz on -3rd/-12st!), COLA for upward
          float sample_v = 0.0f;
          if (ratio < 1.0)
            sample_v = vs * static_cast<float>(1.0 / std::sqrt(std::max(0.35, ratio)));
          else if (vw > 1e-4f)
            sample_v = vs / std::max(0.5f, vw);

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

        // 1-pole HPF (170 Hz normal / 120 Hz oct-down) keeps lead chest clear + 6.5 kHz velvet LPF
        double dl = static_cast<double>(haas_l[static_cast<size_t>(rl_idx)]);
        double dr = static_cast<double>(haas_r[static_cast<size_t>(rr_idx)]);
        harm_hp_l += bp.harm_hp_a * (dl - harm_hp_l);
        harm_hp_r += bp.harm_hp_a * (dr - harm_hp_r);
        double hl_clean = dl - harm_hp_l;
        double hr_clean = dr - harm_hp_r;

        harm_lp_l += bp.harm_lp_a * (hl_clean - harm_lp_l);
        harm_lp_r += bp.harm_lp_a * (hr_clean - harm_lp_r);

        float hm = harm_mix_smooth * harm_voiced_env;
        stage1_l = stage1_l + hm * static_cast<float>(harm_lp_l);
        stage1_r = stage1_r + hm * static_cast<float>(harm_lp_r);
      }
      else if (was_harm_active) {
        was_harm_active = false;
      }

      // Engine 1B: MIDI-Gated 4-Voice Polyphonic Vocal Formant/Grain Synth (Manipulator-style, <5ms live!)
      if (run_midi_vocal) {
        if (!was_mv_active) {
          for (auto& mv : mv_voices)
            mv.reset();
          mv_hp_l = mv_hp_r = 0.0f;
          mv_lp_l = mv_lp_r = 0.0f;
          mv_in_env = 0.0f;
          mv_norm_smooth = 0.55f;
          was_mv_active = true;
          updateMidiVocalVoices(bp);
        }
        else if (bp.held_lo != mv_last_held_lo || bp.held_hi != mv_last_held_hi) {
          // Respond on the very next sample when a MIDI note arrives (zero hop wait!)
          updateMidiVocalVoices(bp);
        }

        float mvm_tgt = static_cast<float>(bp.midi_vocal_mix);
        mv_mix_smooth += bp.smooth_4ms_a * (mvm_tgt - mv_mix_smooth);
        if (!bp.do_midi_vocal && mv_mix_smooth < 1e-4f)
          mv_mix_smooth = 0.0f;

        float in_abs = std::max(std::abs(in_l), std::abs(in_r));
        mv_in_env += ((in_abs > mv_in_env) ? bp.mv_atk_a : bp.mv_env_a) * (in_abs - mv_in_env);

        const double mv_f_ratio = bp.midi_vocal_formant_ratio;
        const bool mv_use_aa = (bp.use_midi_vocal_aa && mv_f_ratio > 1.02);
        const auto& src_ring_l = mv_use_aa ? ring_aa_l : ring_l;
        const auto& src_ring_r = mv_use_aa ? ring_aa_r : ring_r;

        float mv_sum_l = 0.0f;
        float mv_sum_r = 0.0f;
        int active_mv_count = 0;

        for (int v = 0; v < kMaxMidiVocalVoices; ++v) {
          auto& mv = mv_voices[static_cast<size_t>(v)];
          float gate_tgt = mv.held ? 1.0f : 0.0f;
          mv.env += ((gate_tgt > mv.env) ? bp.mv_atk_a : bp.mv_rel_a) * (gate_tgt - mv.env);
          if (mv.env < 1e-4f) {
            if (!mv.held) {
              mv.env = 0.0f;
              mv.midi_note = -1;
              for (auto& g : mv.grains) g.active = false;
            }
            continue;
          }
          ++active_mv_count;

          double ratio = std::clamp(mv.cached_ratio, 0.25, 4.0);
          double mv_period = std::clamp(T0 / ratio, 20.0, 1280.0);
          mv.synth_accum += 1.0;
          if (mv.synth_accum >= mv_period) {
            mv.synth_accum -= mv_period;
            int slot = -1;
            double oldest_u = -1.0;
            for (int g = 0; g < kMaxMidiVocalGrains; ++g) {
              if (!mv.grains[g].active) {
                slot = g;
                break;
              }
              double u = mv.grains[g].age * mv.grains[g].inv_len;
              if (u > oldest_u) {
                oldest_u = u;
                slot = g;
              }
            }
            if (slot >= 0) {
              // Tight low-latency COLA grain window (<5ms lookback on typical singing -> chord shifts!)
              double glen = (ratio >= 1.0)
                  ? (2.0 * std::clamp(mv_period, 24.0, std::min(480.0, 1.35 * T0)))
                  : (2.0 * std::clamp(T0, 48.0, 480.0));
              double hspan = 0.5 * glen * bp.midi_vocal_half_span_mult + 3.0;
              mv.grains[slot].active = true;
              mv.grains[slot].center_src = findBestPitchMark(hspan, analysis_phase, T0, mv_f_ratio, glen);
              mv.grains[slot].len = glen;
              mv.grains[slot].inv_len = 1.0 / std::max(1.0, glen);
              mv.grains[slot].age = mv.synth_accum;
              mv.grains[slot].formant_ratio = mv_f_ratio;
            }
          }

          float vs_l = 0.0f, vs_r = 0.0f, vw = 0.0f;
          for (int g = 0; g < kMaxMidiVocalGrains; ++g) {
            if (!mv.grains[g].active)
              continue;
            double u = mv.grains[g].age * mv.grains[g].inv_len;
            if (u >= 1.0) {
              mv.grains[g].active = false;
              continue;
            }
            float w = hannLookup(u);
            double src_pos = mv.grains[g].center_src + (mv.grains[g].age - 0.5 * mv.grains[g].len) * mv.grains[g].formant_ratio;
            vs_l += w * readRingCubic(src_ring_l, src_pos);
            vs_r += w * readRingCubic(src_ring_r, src_pos);
            vw += w;
            mv.grains[g].age += 1.0;
          }

          float mono_v = 0.0f;
          if (ratio < 1.0)
            mono_v = 0.5f * (vs_l + vs_r) * static_cast<float>(1.0 / std::sqrt(std::max(0.35, ratio)));
          else if (vw > 1e-4f)
            mono_v = 0.5f * (vs_l + vs_r) / std::max(0.5f, vw);

          float g_env = mv.env;
          mv_sum_l += mono_v * mv.pan_l * g_env;
          mv_sum_r += mono_v * mv.pan_r * g_env;
        }

        float target_norm = (active_mv_count > 1) ? (0.85f / std::sqrt(static_cast<float>(active_mv_count))) : 0.85f;
        mv_norm_smooth += bp.mv_env_a * (target_norm - mv_norm_smooth);
        mv_sum_l *= mv_norm_smooth;
        mv_sum_r *= mv_norm_smooth;

        // 160 Hz wet HPF clears sub rumble + 8.5 kHz silk LPF keeps stacked chords smooth
        mv_hp_l += bp.mv_hp_a * (mv_sum_l - mv_hp_l);
        mv_hp_r += bp.mv_hp_a * (mv_sum_r - mv_hp_r);
        float clean_l = mv_sum_l - mv_hp_l;
        float clean_r = mv_sum_r - mv_hp_r;
        mv_lp_l += bp.mv_lp_a * (clean_l - mv_lp_l);
        mv_lp_r += bp.mv_lp_a * (clean_r - mv_lp_r);

        float mv_wet_l = fastTanh(mv_lp_l * 0.72f) * 1.3888f;
        float mv_wet_r = fastTanh(mv_lp_r * 0.72f) * 1.3888f;

        float mvm = mv_mix_smooth;
        stage1_l = (1.0f - mvm) * stage1_l + mvm * mv_wet_l;
        stage1_r = (1.0f - mvm) * stage1_r + mvm * mv_wet_r;
      }
      else if (was_mv_active) {
        was_mv_active = false;
      }

      // Engine 2 (v1.6.2+): Zero-Allocation 16-Band Key/Chord-Locked Stereo Polyphonic Vocoder
      // Alternating synthesis polarity + SR-invariant glide/noise/makeup + click-free MIDI/mix smoothing
      if (run_vocoder) {
        if (!was_voc_active) {
          for (int b = 0; b < kNumVocBands; ++b) {
            voc_mod_ic1[b] = voc_mod_ic2[b] = 0.0f;
            voc_car_l_ic1[b] = voc_car_l_ic2[b] = 0.0f;
            voc_car_r_ic1[b] = voc_car_r_ic2[b] = 0.0f;
            voc_env[b] = 0.0f;
          }
          sib_l_ic1 = sib_l_ic2 = 0.0f;
          sib_r_ic1 = sib_r_ic2 = 0.0f;
          voc_mod_rms_sq = voc_out_rms_sq = 0.0f;
          voc_makeup_smooth = 2.4f;
          voc_target_makeup = 2.4f;
          was_voc_active = true;
        }

        float vm_tgt = static_cast<float>(bp.vocoder_mix);
        voc_mix_smooth += bp.smooth_4ms_a * (vm_tgt - voc_mix_smooth);
        if (!bp.do_vocoder && voc_mix_smooth < 1e-4f)
          voc_mix_smooth = 0.0f;

        float car_l = 0.0f;
        float car_r = 0.0f;
        const float vs_a = bp.voc_voice_smooth_a;

        if (bp.vocoder_mode == 3) {
          // Mode 3: AIR WHISPER — SR-scaled filtered stereo breathy noise + soft octave triangle shimmer
          float nl = xorshiftNoise(voc_rng_l);
          float nr = xorshiftNoise(voc_rng_r);
          voc_noise_lp_l += bp.voc_noise_lp_a * (nl - voc_noise_lp_l);
          voc_noise_lp_r += bp.voc_noise_lp_a * (nr - voc_noise_lp_r);
          car_l = 0.72f * (nl - 0.35f * voc_noise_lp_l);
          car_r = 0.72f * (nr - 0.35f * voc_noise_lp_r);

          for (int v = 0; v < kMaxVocVoices; ++v) {
            auto& vv = voc_voices[static_cast<size_t>(v)];
            if (vv.gain_l < 1e-5f && vv.gain_r < 1e-5f && vv.target_gain_l == 0.0f && vv.target_gain_r == 0.0f)
              continue;
            vv.gain_l += vs_a * (vv.target_gain_l - vv.gain_l);
            vv.gain_r += vs_a * (vv.target_gain_r - vv.gain_r);
            vv.dt_l += vs_a * (vv.target_dt_l - vv.dt_l);
            vv.dt_r += vs_a * (vv.target_dt_r - vv.dt_r);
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
          for (int v = 0; v < kMaxVocVoices; ++v) {
            auto& vv = voc_voices[static_cast<size_t>(v)];
            if (vv.gain_l < 1e-5f && vv.gain_r < 1e-5f && vv.target_gain_l == 0.0f && vv.target_gain_r == 0.0f)
              continue;
            vv.gain_l += vs_a * (vv.target_gain_l - vv.gain_l);
            vv.gain_r += vs_a * (vv.target_gain_r - vv.gain_r);
            if (std::abs(vv.target_dt_l - vv.dt_l) > 1e-7f) {
              vv.dt_l += vs_a * (vv.target_dt_l - vv.dt_l);
              vv.inv_dt_l = 1.0f / std::max(1e-5f, vv.dt_l);
            }
            if (std::abs(vv.target_dt_r - vv.dt_r) > 1e-7f) {
              vv.dt_r += vs_a * (vv.target_dt_r - vv.dt_r);
              vv.inv_dt_r = 1.0f / std::max(1e-5f, vv.dt_r);
            }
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
          for (int v = 0; v < kMaxVocVoices; ++v) {
            auto& vv = voc_voices[static_cast<size_t>(v)];
            if (vv.gain_l < 1e-5f && vv.gain_r < 1e-5f && vv.target_gain_l == 0.0f && vv.target_gain_r == 0.0f)
              continue;
            vv.gain_l += vs_a * (vv.target_gain_l - vv.gain_l);
            vv.gain_r += vs_a * (vv.target_gain_r - vv.gain_r);
            if (std::abs(vv.target_dt_l - vv.dt_l) > 1e-7f) {
              vv.dt_l += vs_a * (vv.target_dt_l - vv.dt_l);
              vv.inv_dt_l = 1.0f / std::max(1e-5f, vv.dt_l);
            }
            if (std::abs(vv.target_dt_r - vv.dt_r) > 1e-7f) {
              vv.dt_r += vs_a * (vv.target_dt_r - vv.dt_r);
              vv.inv_dt_r = 1.0f / std::max(1e-5f, vv.dt_r);
            }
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

        // RMS makeup gain for unity loudness (target refreshed every 16 samples; SR-scaled smoother)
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
        voc_makeup_smooth += bp.voc_makeup_a * (voc_target_makeup - voc_makeup_smooth);

        const float voc_wet_l = fastTanh((voc_sum_l * voc_makeup_smooth + 0.22f * sib_l) * 0.65f) * 1.538f;
        const float voc_wet_r = fastTanh((voc_sum_r * voc_makeup_smooth + 0.22f * sib_r) * 0.65f) * 1.538f;

        const float vm = voc_mix_smooth;
        stage1_l = (1.0f - vm) * stage1_l + vm * voc_wet_l;
        stage1_r = (1.0f - vm) * stage1_r + vm * voc_wet_r;
      }
      else if (was_voc_active) {
        was_voc_active = false;
      }
    }

    write_pos += 1;

    // Stage 2: ±12 cent L/R velvet micro-doubler (cubic interp, constant-power crossfade, 180 Hz wet HPF)
    const bool run_double = bp.do_double || (dbl_mix_smooth > 1e-4);
    if (run_double) {
      if (!was_double_active) {
        dbl_l.fill(0.0f);
        dbl_r.fill(0.0f);
        dbl_lp_l = dbl_lp_r = 0.0;
        dbl_hp_l = dbl_hp_r = 0.0;
        was_double_active = true;
      }

      dbl_mix_smooth += static_cast<double>(bp.smooth_4ms_a) * (bp.dbl_mix - dbl_mix_smooth);
      if (!bp.do_double && dbl_mix_smooth < 1e-4)
        dbl_mix_smooth = 0.0;

      int dw_idx = static_cast<int>(dbl_write & kRingMask);
      dbl_l[static_cast<size_t>(dw_idx)] = stage1_l;
      dbl_r[static_cast<size_t>(dw_idx)] = stage1_r;

      dbl_phase_l += bp.rate_l;
      if (dbl_phase_l >= 1.0) dbl_phase_l -= 1.0;
      double p_l1 = dbl_phase_l;
      double p_l2 = (dbl_phase_l >= 0.5) ? (dbl_phase_l - 0.5) : (dbl_phase_l + 0.5);
      // Constant-power sin(pi*p) / cos(pi*p) crossfade eliminates -3 dB RMS breathing on 16ms-spaced taps
      float w_l1 = sinPowLookup(p_l1);
      float w_l2 = sinPowLookup(p_l2);
      double d_l1 = bp.base_l + (1.0 - p_l1) * bp.win_samples;
      double d_l2 = bp.base_l + (1.0 - p_l2) * bp.win_samples;
      double wet_l = w_l1 * readRingCubic(dbl_l, static_cast<double>(dbl_write) - d_l1)
                   + w_l2 * readRingCubic(dbl_l, static_cast<double>(dbl_write) - d_l2);

      dbl_phase_r += bp.rate_r;
      if (dbl_phase_r >= 1.0) dbl_phase_r -= 1.0;
      double p_r1 = dbl_phase_r;
      double p_r2 = (dbl_phase_r >= 0.5) ? (dbl_phase_r - 0.5) : (dbl_phase_r + 0.5);
      float w_r1 = sinPowLookup(p_r1);
      float w_r2 = sinPowLookup(p_r2);
      double d_r1 = bp.base_r + p_r1 * bp.win_samples;
      double d_r2 = bp.base_r + p_r2 * bp.win_samples;
      double wet_r = w_r1 * readRingCubic(dbl_r, static_cast<double>(dbl_write) - d_r1)
                   + w_r2 * readRingCubic(dbl_r, static_cast<double>(dbl_write) - d_r2);

      // 180 Hz wet HPF keeps lead vocal chest 100% mono-coherent + 6.5 kHz velvet LPF
      dbl_hp_l += bp.dbl_hp_a * (wet_l - dbl_hp_l);
      dbl_hp_r += bp.dbl_hp_a * (wet_r - dbl_hp_r);
      double wet_hp_l = wet_l - dbl_hp_l;
      double wet_hp_r = wet_r - dbl_hp_r;

      dbl_lp_l += bp.lp_a * (wet_hp_l - dbl_lp_l);
      dbl_lp_r += bp.lp_a * (wet_hp_r - dbl_lp_r);

      dbl_write += 1;

      double dm = dbl_mix_smooth;
      double dry_g = std::sqrt(std::max(0.0, 1.0 - 0.35 * dm));
      double wet_g = 0.65 * dm;
      out_l = static_cast<float>(dry_g * stage1_l + wet_g * dbl_lp_l);
      out_r = static_cast<float>(dry_g * stage1_r + wet_g * dbl_lp_r);
    }
    else {
      was_double_active = false;
      out_l = stage1_l;
      out_r = stage1_r;
    }
  }

  NovaPitchProcessor::NovaPitchProcessor() : Processor(kNumInputs, 1) {
    (void)getHannLut();
    (void)getSinPowLut();
    hardReset();
  }

  NovaPitchProcessor::NovaPitchProcessor(const NovaPitchProcessor& other)
      : Processor(other),
        coeff_cache_(other.coeff_cache_),
        coeff_sr_(other.coeff_sr_),
        telemetry_(other.telemetry_),
        held_notes_lo_(other.held_notes_lo_),
        held_notes_hi_(other.held_notes_hi_) {
    // Lazy-allocate StereoLanes on first active process (saves ~533 KB per cloned SampleModule/FX instance!).
  }

  void NovaPitchProcessor::ensureLane(int index) {
    if (index < 0 || index >= 2)
      return;
    if (!lanes_[index]) {
      lanes_[index] = std::make_unique<StereoLane>();
      lanes_[index]->reset();
    }
  }

  void NovaPitchProcessor::hardReset() {
    if (lanes_[0])
      lanes_[0]->reset();
    if (lanes_[1])
      lanes_[1]->reset();
  }

  bool NovaPitchProcessor::isActive() const {
    float p_mix = input(kPitchMix)->source ? input(kPitchMix)->at(0)[0] : 1.0f;
    if (p_mix >= 1e-4f) {
      if (input(kPitchSnap)->source && input(kPitchSnap)->at(0)[0] >= 1e-4f) return true;
      if (input(kPitchSmooth)->source && input(kPitchSmooth)->at(0)[0] >= 1e-4f) return true;
      if (input(kFormantShift)->source && std::abs(input(kFormantShift)->at(0)[0]) >= 1e-3f) return true;
    }
    if (input(kVocalDouble)->source && input(kVocalDouble)->at(0)[0] >= 1e-4f) return true;
    if (input(kHarmonyMix)->source && input(kHarmonyMix)->at(0)[0] >= 1e-4f) return true;
    if (input(kVocoderMix)->source && input(kVocoderMix)->at(0)[0] >= 1e-4f) return true;
    if (input(kMidiVocalMix)->source && input(kMidiVocalMix)->at(0)[0] >= 1e-4f) return true;
    // Stay active while click-free 4ms fade-outs settle to 0
    if (lanes_[0] && (lanes_[0]->harm_mix_smooth > 1e-4f || lanes_[0]->voc_mix_smooth > 1e-4f ||
                      lanes_[0]->mv_mix_smooth > 1e-4f || lanes_[0]->dbl_mix_smooth > 1e-4))
      return true;
    if (lanes_[1] && (lanes_[1]->harm_mix_smooth > 1e-4f || lanes_[1]->voc_mix_smooth > 1e-4f ||
                      lanes_[1]->mv_mix_smooth > 1e-4f || lanes_[1]->dbl_mix_smooth > 1e-4))
      return true;
    return false;
  }

  void NovaPitchProcessor::process(int num_samples) {
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }

  void NovaPitchProcessor::processWithInput(const poly_float* audio_in, int num_samples) {
    poly_float* audio_out = output()->buffer;

    double snap = input(kPitchSnap)->source ? std::clamp(static_cast<double>(input(kPitchSnap)->at(0)[0]), 0.0, 1.0) : 0.0;
    double speed = input(kPitchSpeed)->source ? std::clamp(static_cast<double>(input(kPitchSpeed)->at(0)[0]), 0.0, 1.0) : 0.5;
    double smooth = input(kPitchSmooth)->source ? std::clamp(static_cast<double>(input(kPitchSmooth)->at(0)[0]), 0.0, 1.0) : 0.0;
    double humanize = input(kPitchHumanize)->source ? std::clamp(static_cast<double>(input(kPitchHumanize)->at(0)[0]), 0.0, 1.0) : 0.0;
    int note_mask = input(kPitchNoteMask)->source ? (static_cast<int>(std::lround(input(kPitchNoteMask)->at(0)[0])) & 0x0FFF) : 0;
    double formant_st = input(kFormantShift)->source ? std::clamp(static_cast<double>(input(kFormantShift)->at(0)[0]), -12.0, 12.0) : 0.0;
    double dbl_mix = input(kVocalDouble)->source ? std::clamp(static_cast<double>(input(kVocalDouble)->at(0)[0]), 0.0, 1.0) : 0.0;
    int key_root = input(kKeyRoot)->source ? (((static_cast<int>(std::lround(input(kKeyRoot)->at(0)[0])) % 12) + 12) % 12) : 0;
    int key_scale = input(kKeyScale)->source ? std::clamp(static_cast<int>(std::lround(input(kKeyScale)->at(0)[0])), 0, nova_key::kNumScales - 1) : 0;
    double harm_mix = input(kHarmonyMix)->source ? std::clamp(static_cast<double>(input(kHarmonyMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    int harm_mode = input(kHarmonyMode)->source ? std::clamp(static_cast<int>(std::lround(input(kHarmonyMode)->at(0)[0])), 0, 3) : 0;
    double pitch_mix = input(kPitchMix)->source ? std::clamp(static_cast<double>(input(kPitchMix)->at(0)[0]), 0.0, 1.0) : 1.0;
    double vocoder_mix = input(kVocoderMix)->source ? std::clamp(static_cast<double>(input(kVocoderMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    int vocoder_mode = input(kVocoderMode)->source ? std::clamp(static_cast<int>(std::lround(input(kVocoderMode)->at(0)[0])), 0, 3) : 0;
    double midi_vocal_mix = input(kMidiVocalMix)->source ? std::clamp(static_cast<double>(input(kMidiVocalMix)->at(0)[0]), 0.0, 1.0) : 0.0;
    double midi_vocal_formant_st = input(kMidiVocalFormant)->source ? std::clamp(static_cast<double>(input(kMidiVocalFormant)->at(0)[0]), -12.0, 12.0) : 0.0;

    bool has_formant = (std::abs(formant_st) >= 1e-3);
    bool do_pf = ((snap >= 1e-4) || (smooth >= 1e-4) || has_formant) && (pitch_mix >= 1e-4);
    bool need_harm_run = (harm_mix >= 1e-4) || (lanes_[0] && lanes_[0]->harm_mix_smooth > 1e-4f) || (lanes_[1] && lanes_[1]->harm_mix_smooth > 1e-4f);
    bool need_mv_run = (midi_vocal_mix >= 1e-4) || (lanes_[0] && lanes_[0]->mv_mix_smooth > 1e-4f) || (lanes_[1] && lanes_[1]->mv_mix_smooth > 1e-4f);
    bool need_voc_run = (vocoder_mix >= 1e-4) || (lanes_[0] && lanes_[0]->voc_mix_smooth > 1e-4f) || (lanes_[1] && lanes_[1]->voc_mix_smooth > 1e-4f);
    bool need_dbl_run = (dbl_mix >= 1e-4) || (lanes_[0] && lanes_[0]->dbl_mix_smooth > 1e-4) || (lanes_[1] && lanes_[1]->dbl_mix_smooth > 1e-4);

    // Zero-latency, bit-transparent, zero-CPU bypass when all stages are off & settled (100% backward-compatible!)
    if (!do_pf && !need_dbl_run && !need_harm_run && !need_mv_run && !need_voc_run) {
      if (lanes_[0]) {
        lanes_[0]->was_harm_active = false;
        lanes_[0]->was_mv_active = false;
        lanes_[0]->was_voc_active = false;
        lanes_[0]->was_double_active = false;
      }
      if (lanes_[1]) {
        lanes_[1]->was_harm_active = false;
        lanes_[1]->was_mv_active = false;
        lanes_[1]->was_voc_active = false;
        lanes_[1]->was_double_active = false;
      }
      if (audio_out != audio_in)
        utils::copyBuffer(audio_out, audio_in, num_samples);
      if (telemetry_) {
        telemetry_->pitch_detected_midi.store(0.0f, std::memory_order_relaxed);
        telemetry_->pitch_error_cents.store(0.0f, std::memory_order_relaxed);
        telemetry_->pitch_target_midi.store(0.0f, std::memory_order_relaxed);
        telemetry_->pitch_raw_error_cents.store(0.0f, std::memory_order_relaxed);
        telemetry_->harmony_active_voices.store(0u, std::memory_order_relaxed);
      }
      return;
    }

    ensureLane(0);

    BlockParams bp;
    bp.sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    bp.snap = snap;
    bp.smooth = smooth;
    bp.humanize = humanize;
    bp.note_mask = note_mask;
    bp.pitch_mix = pitch_mix;
    bp.formant_ratio = std::exp2(formant_st * (1.0 / 12.0));
    bp.half_span_mult = std::max(1.0, bp.formant_ratio);
    bp.dbl_mix = dbl_mix;
    bp.harmony_mix = harm_mix;
    bp.harmony_mode = harm_mode;
    bp.vocoder_mix = vocoder_mix;
    bp.vocoder_mode = vocoder_mode;
    bp.midi_vocal_mix = midi_vocal_mix;
    bp.midi_vocal_formant_ratio = std::exp2(midi_vocal_formant_st * (1.0 / 12.0));
    bp.midi_vocal_half_span_mult = std::max(1.0, bp.midi_vocal_formant_ratio);
    bp.held_lo = held_notes_lo_ ? held_notes_lo_->load(std::memory_order_relaxed) : 0ULL;
    bp.held_hi = held_notes_hi_ ? held_notes_hi_->load(std::memory_order_relaxed) : 0ULL;
    bp.key_root = key_root;
    bp.key_scale = key_scale;
    bp.do_pitch_or_formant = do_pf;
    bp.has_formant_shift = has_formant;
    bp.do_harmony = (harm_mix >= 1e-4);
    bp.do_midi_vocal = (midi_vocal_mix >= 1e-4);
    bp.do_vocoder = (vocoder_mix >= 1e-4);
    bp.do_double = (dbl_mix >= 1e-4);
    bp.yin_hop = (snap < 1e-4 && smooth < 1e-4 && !need_harm_run && !need_mv_run && !need_voc_run) ? kYinHopFormantOnly : kYinHopSnap;

    bp.speed_instant = (speed >= 0.995);
    double tau_s = 0.001 * std::pow(120.0, 1.0 - speed); // 120ms (0.0) -> 1ms -> 0ms instant (>=0.995)
    bp.speed_coeff_16 = bp.speed_instant ? 1.0 : (1.0 - std::exp(-16.0 / std::max(1.0, bp.sr * tau_s)));
    bp.lpf_yin_a = static_cast<float>(std::clamp(1.0 - std::exp(-kPitchTwoPi * 950.0 / bp.sr), 0.02, 0.55));
    bp.env_4ms_a = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, bp.sr * 0.004)), 0.001, 0.25));
    bp.smooth_4ms_a = bp.env_4ms_a;

    // 2-pole TPT anti-aliasing LPF active only on upward formant shifts (>1.02x)
    bp.use_formant_aa = (do_pf && bp.formant_ratio > 1.02);
    bp.use_midi_vocal_aa = (need_mv_run && bp.midi_vocal_formant_ratio > 1.02);
    if (bp.use_formant_aa || bp.use_midi_vocal_aa) {
      double max_ratio = std::max(bp.use_formant_aa ? bp.formant_ratio : 1.0,
                                  bp.use_midi_vocal_aa ? bp.midi_vocal_formant_ratio : 1.0);
      double fc_aa = std::clamp(0.42 * bp.sr / max_ratio, 1200.0, 0.44 * bp.sr);
      float dummy_g = 0.0f, dummy_k = 0.0f;
      computeSvfCoeffs(fc_aa, bp.sr, 0.7071067811865476, dummy_g, dummy_k, bp.aa_a1, bp.aa_a2, bp.aa_a3);
    }

    if (need_mv_run) {
      bp.mv_atk_a = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, bp.sr * 0.0035)), 0.001, 0.35));
      bp.mv_rel_a = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, bp.sr * 0.018)), 0.0002, 0.20));
      bp.mv_hp_a = static_cast<float>(std::clamp(1.0 - std::exp(-kPitchTwoPi * 160.0 / bp.sr), 0.001, 0.25));
      bp.mv_lp_a = static_cast<float>(std::clamp(1.0 - std::exp(-kPitchTwoPi * 8500.0 / bp.sr), 0.05, 0.95));
      bp.mv_env_a = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, bp.sr * 0.012)), 0.0005, 0.20));
    }

    if (need_harm_run) {
      bp.harm_haas_l = std::clamp(bp.sr * 0.018, 64.0, static_cast<double>(kHaasSize - 16));
      bp.harm_haas_r = std::clamp(bp.sr * 0.025, 96.0, static_cast<double>(kHaasSize - 16));
      bp.harm_lp_a = std::clamp(1.0 - std::exp(-kPitchTwoPi * 6500.0 / bp.sr), 0.05, 0.95);
      double harm_hp_hz = (harm_mode >= 2) ? 120.0 : 170.0;
      bp.harm_hp_a = std::clamp(1.0 - std::exp(-kPitchTwoPi * harm_hp_hz / bp.sr), 0.001, 0.25);
      bp.harm_atk_a = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, bp.sr * 0.010)), 0.0005, 0.25));
      bp.harm_rel_a = static_cast<float>(std::clamp(1.0 - std::exp(-1.0 / std::max(1.0, bp.sr * 0.035)), 0.0001, 0.15));
    }

    if (need_voc_run) {
      if (std::abs(bp.sr - coeff_sr_) > 1e-3) {
        coeff_cache_.ensure(bp.sr);
        coeff_sr_ = bp.sr;
      }
      bp.voc_atk = coeff_cache_.voc_atk;
      bp.voc_rel = coeff_cache_.voc_rel;
      bp.voc_rms_coeff = coeff_cache_.voc_rms_coeff;
      bp.voc_noise_lp_a = coeff_cache_.voc_noise_lp_a;
      bp.voc_makeup_a = coeff_cache_.voc_makeup_a;
      bp.voc_voice_smooth_a = coeff_cache_.voc_voice_smooth_a;
      bp.voc_glide_hop_a = std::clamp(1.0 - std::exp(-static_cast<double>(bp.yin_hop) / std::max(1.0, bp.sr * 0.0062)),
                                      0.05, 0.95);
      bp.inv_sr = coeff_cache_.inv_sr;
      lanes_[0]->updateVocoderVoices(bp, false);
    }

    if (need_dbl_run) {
      bp.win_samples = std::clamp(bp.sr * 0.032, 512.0, 2048.0);
      bp.rate_l = (kPlus12CentsRatio - 1.0) / bp.win_samples;
      bp.rate_r = (1.0 - kMinus12CentsRatio) / bp.win_samples;
      double max_base = static_cast<double>(kRingSize) - bp.win_samples - 16.0;
      bp.base_l = std::clamp(bp.sr * 0.014, 64.0, max_base);
      bp.base_r = std::clamp(bp.sr * 0.021, 96.0, max_base);
      bp.lp_a = std::clamp(1.0 - std::exp(-kPitchTwoPi * 6500.0 / bp.sr), 0.05, 0.95);
      bp.dbl_hp_a = std::clamp(1.0 - std::exp(-kPitchTwoPi * 180.0 / bp.sr), 0.001, 0.25);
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
    if (has_pair1) {
      ensureLane(1);
      if (need_voc_run)
        lanes_[1]->updateVocoderVoices(bp, false);
    }

    for (int i = 0; i < num_samples; ++i) {
      float out0 = 0.0f, out1 = 0.0f, out2 = 0.0f, out3 = 0.0f;
      lanes_[0]->processPair(audio_in[i][0], audio_in[i][1], out0, out1, bp, coeff_cache_);
      if (has_pair1)
        lanes_[1]->processPair(audio_in[i][2], audio_in[i][3], out2, out3, bp, coeff_cache_);
      audio_out[i] = poly_float(out0, out1, out2, out3);
    }

    if (telemetry_) {
      bool v = lanes_[0]->voiced && (bp.do_pitch_or_formant || bp.do_harmony || bp.do_midi_vocal || bp.do_vocoder);
      float det_midi = v ? static_cast<float>(lanes_[0]->detected_midi) : 0.0f;
      float tgt_midi = 0.0f;
      float err_ct = 0.0f;
      float raw_err_ct = 0.0f;
      if (v) {
        double target_midi = lanes_[0]->has_locked_target
            ? lanes_[0]->locked_target_midi
            : nearestScaleNote(lanes_[0]->detected_midi, bp.key_root, bp.key_scale, bp.note_mask);
        double out_midi = lanes_[0]->detected_midi + (bp.do_pitch_or_formant ? lanes_[0]->smooth_delta_st : 0.0);
        tgt_midi = static_cast<float>(target_midi);
        raw_err_ct = static_cast<float>(std::clamp((lanes_[0]->detected_midi - target_midi) * 100.0, -100.0, 100.0));
        err_ct = static_cast<float>(std::clamp((out_midi - target_midi) * 100.0, -50.0, 50.0));
      }
      uint32_t mv_v = 0u;
      if (bp.do_midi_vocal) {
        for (int vi = 0; vi < kMaxMidiVocalVoices; ++vi) {
          if (lanes_[0]->mv_voices[static_cast<size_t>(vi)].env > 1e-3f)
            ++mv_v;
        }
      }
      uint32_t harm_v = std::max(
          mv_v,
          (bp.do_harmony && lanes_[0]->voiced)
              ? (bp.harmony_mode == 3 ? 4u : 2u)
              : (bp.do_vocoder ? static_cast<uint32_t>(std::clamp(lanes_[0]->voc_num_voices, 0, 8)) : 0u));
      telemetry_->pitch_detected_midi.store(det_midi, std::memory_order_relaxed);
      telemetry_->pitch_error_cents.store(err_ct, std::memory_order_relaxed);
      telemetry_->pitch_target_midi.store(tgt_midi, std::memory_order_relaxed);
      telemetry_->pitch_raw_error_cents.store(raw_err_ct, std::memory_order_relaxed);
      telemetry_->harmony_active_voices.store(harm_v, std::memory_order_relaxed);
    }
  }

} // namespace vital
