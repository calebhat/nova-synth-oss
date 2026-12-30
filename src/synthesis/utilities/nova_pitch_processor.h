/* NOVA Synth Built-In Pitch Corrector, Formant Shifter, Velvet Micro-Doubler,
 * Diatonic Harmonizer & 16-Band Key/Chord-Locked Polyphonic Vocoder (GPLv3)
 *
 * High-speed real-time zero-allocation C++ DSP chain (v1.6):
 *   1. 2x box-downsampled float YIN CMND pitch detector (24 kHz, W=256, -O3 -mavx2)
 *      with parabolic sub-sample refinement (<1 cent precision, 70..1000 Hz)
 *   2. Key/scale nearest-note quantizer (nova_key_root 0..11, nova_key_scale 0..7)
 *   3. Phase-locked TD-PSOLA Hann-LUT grain shifter preserving formants + independent
 *      formant shift (nova_formant_shift -12..+12 st) + phase-aligned dry/wet mix
 *      (nova_pitch_mix 0..1, default 1.0)
 *   4. Key-Locked Diatonic Vocal Harmonizer (nova_harmony_mix 0..1, nova_harmony_mode:
 *      0=3rd Duet [+2/-2 deg L/R], 1=3rd+5th [+2/+4 deg L/R], 2=Octaves [-12/+12 st L/R],
 *      3=4-Voice Choir [+3rd,+5th,-12,+12]) with 18ms/25ms Haas stereo width & 6.5 kHz velvet LPF
 *   5. 16-Band Key/Chord-Locked Polyphonic Vocoder (nova_vocoder_mix 0..1, nova_vocoder_mode:
 *      0=SMART CHORD [live held MIDI/IPC chord or key-locked 4-voice diatonic chord],
 *      1=TALKBOX SAW [phase-locked mono+octave bright pulse-saw],
 *      2=SUPERSAW 5THS [wide 6-voice stereo detuned supersaw],
 *      3=AIR WHISPER [filtered stereo breathy noise + soft octave triangle shimmer])
 *      with >5.5 kHz unvoiced sibilance pass-through & unity RMS makeup gain
 *   6. ±12 cent L/R velvet micro-doubler (nova_vocal_double 0..1)
 *
 * Zero-latency bit-transparent bypass when all stages are off (100% backward-compatible).
 */

#pragma once

#include "processor.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

namespace vital {

  struct NovaFxTelemetry;

  class NovaPitchProcessor : public Processor {
    public:
      enum {
        kAudio,
        kPitchSnap,
        kPitchSpeed,
        kPitchSmooth,
        kPitchHumanize,
        kPitchNoteMask,
        kFormantShift,
        kVocalDouble,
        kKeyRoot,
        kKeyScale,
        kHarmonyMix,
        kHarmonyMode,
        kPitchMix,
        kVocoderMix,
        kVocoderMode,
        kMidiVocalMix,
        kMidiVocalFormant,
        kNumInputs
      };

      NovaPitchProcessor();
      NovaPitchProcessor(const NovaPitchProcessor& other);
      virtual ~NovaPitchProcessor() = default;

      virtual Processor* clone() const override { return new NovaPitchProcessor(*this); }
      void process(int num_samples) override;
      void processWithInput(const poly_float* audio_in, int num_samples);
      bool isActive() const;
      void hardReset() override;
      void ensureLane(int index);
      void setTelemetry(NovaFxTelemetry* telemetry) noexcept { telemetry_ = telemetry; }
      void setHeldNoteMaskPtr(const std::atomic<uint64_t>* lo, const std::atomic<uint64_t>* hi) noexcept {
        held_notes_lo_ = lo;
        held_notes_hi_ = hi;
      }

    private:
      static constexpr int kRingSize = 8192;
      static constexpr int kRingMask = kRingSize - 1;
      static constexpr int kHaasSize = 4096;
      static constexpr int kHaasMask = kHaasSize - 1;
      static constexpr int kYinWindowHalf = 384; // 384 @ 24kHz = 768 @ 48kHz (~16.0ms, >1.5 cycles @ G2/98Hz)
      static constexpr int kYinHopSnap = 128;
      static constexpr int kYinHopFormantOnly = 256;
      static constexpr int kMaxGrains = 8;
      static constexpr int kMaxHarmVoices = 4;
      static constexpr int kMaxHarmGrains = 6;
      static constexpr int kMaxMidiVocalVoices = 4;
      static constexpr int kMaxMidiVocalGrains = 6;
      static constexpr int kNumVocBands = 16;
      static constexpr int kMaxVocVoices = 8;
      static constexpr int kMaxPitchMarks = 32;
      static constexpr int kCenterWinMax = 72; // ~192ms @ 48kHz/128 hop (exact notch for 5Hz vibrato)

      struct BlockParams {
        double sr = 48000.0;
        double snap = 0.0;
        double smooth = 0.0;
        double humanize = 0.0;
        int note_mask = 0;
        double pitch_mix = 1.0;
        double formant_ratio = 1.0;
        double half_span_mult = 1.0;
        double dbl_mix = 0.0;
        double harmony_mix = 0.0;
        int harmony_mode = 0;
        double vocoder_mix = 0.0;
        int vocoder_mode = 0;
        double midi_vocal_mix = 0.0;
        double midi_vocal_formant_ratio = 1.0;
        double midi_vocal_half_span_mult = 1.0;
        bool use_midi_vocal_aa = false;
        float mv_atk_a = 0.0052f;
        float mv_rel_a = 0.0012f;
        float mv_hp_a = 0.021f;
        float mv_lp_a = 0.65f;
        float mv_env_a = 0.0052f;
        uint64_t held_lo = 0;
        uint64_t held_hi = 0;
        double speed_coeff_16 = 0.1;
        bool speed_instant = false;
        float lpf_yin_a = 0.12f;
        float env_4ms_a = 0.0052f;
        double win_samples = 1536.0;
        double rate_l = 0.0;
        double rate_r = 0.0;
        double base_l = 672.0;
        double base_r = 1008.0;
        double lp_a = 0.5;
        double dry_g = 1.0;
        double wet_g = 0.0;
        double harm_haas_l = 864.0;
        double harm_haas_r = 1200.0;
        double harm_lp_a = 0.5;
        double harm_hp_a = 0.022;
        float harm_atk_a = 0.0021f;
        float harm_rel_a = 0.0006f;
        double dbl_hp_a = 0.023;
        float smooth_4ms_a = 0.0052f;
        float aa_a1 = 1.0f;
        float aa_a2 = 0.0f;
        float aa_a3 = 0.0f;
        bool use_formant_aa = false;
        float voc_atk = 0.01f;
        float voc_rel = 0.001f;
        float voc_rms_coeff = 0.0005f;
        float voc_noise_lp_a = 0.32f;
        float voc_makeup_a = 0.002f;
        float voc_voice_smooth_a = 0.0052f;
        double voc_glide_hop_a = 0.35;
        float inv_sr = 1.0f / 48000.0f;
        int yin_hop = kYinHopSnap;
        int key_root = 0;
        int key_scale = 0;
        bool do_pitch_or_formant = false;
        bool has_formant_shift = false;
        bool do_harmony = false;
        bool do_vocoder = false;
        bool do_midi_vocal = false;
        bool do_double = false;
      };

      struct alignas(32) VocoderCoeffCache {
        alignas(32) float g[kNumVocBands]{};
        alignas(32) float k[kNumVocBands]{};
        alignas(32) float a1[kNumVocBands]{};
        alignas(32) float a2[kNumVocBands]{};
        alignas(32) float a3[kNumVocBands]{};
        alignas(32) float boost[kNumVocBands]{};
        float sib_g = 0.1f;
        float sib_k = 1.41421356f;
        float sib_a1 = 0.9f;
        float sib_a2 = 0.09f;
        float sib_a3 = 0.009f;
        float voc_atk = 0.01f;
        float voc_rel = 0.001f;
        float voc_rms_coeff = 0.0005f;
        float voc_noise_lp_a = 0.32f;
        float voc_makeup_a = 0.002f;
        float voc_voice_smooth_a = 0.0052f;
        float inv_sr = 1.0f / 48000.0f;
        double coeff_sr = 0.0;

        void ensure(double sr) noexcept;
      };

      struct Grain {
        bool active = false;
        double center_src = 0.0;
        double len = 256.0;
        double inv_len = 1.0 / 256.0;
        double age = 0.0;
        double formant_ratio = 1.0;
      };

      struct HarmonyVoice {
        std::array<Grain, kMaxHarmGrains> grains{};
        double synth_accum = 0.0;
        double target_st = 0.0;
        double smooth_st = 0.0;
        double cached_ratio = 1.0;
        bool initialized = false;
        void reset() {
          for (auto& g : grains) g.active = false;
          synth_accum = 0.0;
          target_st = smooth_st = 0.0;
          cached_ratio = 1.0;
          initialized = false;
        }
      };

      struct MidiVocalVoice {
        std::array<Grain, kMaxMidiVocalGrains> grains{};
        double synth_accum = 0.0;
        double cached_ratio = 1.0;
        float env = 0.0f;
        float pan_l = 0.5f;
        float pan_r = 0.5f;
        int midi_note = -1;
        bool held = false;
        void reset() {
          for (auto& g : grains) g.active = false;
          synth_accum = 0.0;
          cached_ratio = 1.0;
          env = 0.0f;
          midi_note = -1;
          held = false;
        }
      };

      struct VocVoice {
        float phase_l = 0.0f;
        float phase_r = 0.25f;
        float freq_hz = 220.0f;
        float dt_l = 220.0f / 48000.0f;
        float dt_r = 220.0f / 48000.0f;
        float target_dt_l = 220.0f / 48000.0f;
        float target_dt_r = 220.0f / 48000.0f;
        float inv_dt_l = 48000.0f / 220.0f;
        float inv_dt_r = 48000.0f / 220.0f;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
        float target_gain_l = 0.0f;
        float target_gain_r = 0.0f;
        float detune_l = 1.0f;
        float detune_r = 1.0f;
        bool initialized = false;
      };

      struct StereoLane {
        std::array<float, kRingSize> ring_l{};
        std::array<float, kRingSize> ring_r{};
        std::array<float, kRingSize> ring_aa_l{};
        std::array<float, kRingSize> ring_aa_r{};
        std::array<float, kRingSize> ring_lpf{};
        std::array<float, kRingSize> dbl_l{};
        std::array<float, kRingSize> dbl_r{};
        std::array<float, kHaasSize> haas_l{};
        std::array<float, kHaasSize> haas_r{};
        std::array<Grain, kMaxGrains> grains{};
        std::array<HarmonyVoice, kMaxHarmVoices> harm_voices{};
        std::array<MidiVocalVoice, kMaxMidiVocalVoices> mv_voices{};

        // 2-pole TPT anti-aliasing LPF state (used only when upward formant_ratio > 1.02)
        float aa_l_ic1 = 0.0f, aa_l_ic2 = 0.0f;
        float aa_r_ic1 = 0.0f, aa_r_ic2 = 0.0f;

        // Pitch-mark ring buffer (sub-sample glottal peak locations in write_pos coordinates)
        std::array<double, kMaxPitchMarks> pm_buf{};
        int pm_head = 0;
        int pm_count = 0;
        double last_pm_pos = 0.0;
        bool pm_seeded = false;
        float pm_polarity = 1.0f;

        // Analysis-only prefilter (60Hz DC block + 950Hz LPF + HF/LF sibilant guard)
        float pre_dc_x = 0.0f;
        float pre_dc_y = 0.0f;
        float pre_lp_y = 0.0f;
        float pre_hf_x = 0.0f;
        float hf_rms_sq = 0.0f;
        float lf_rms_sq = 0.0f;

        // 3-frame median filter + vibrato-canceling note-center moving average + hysteresis
        std::array<double, 3> midi_med_buf{ 60.0, 60.0, 60.0 };
        int midi_med_idx = 0;
        bool midi_med_init = false;
        double raw_last_midi = 60.0;
        int octave_jump_streak = 0;
        std::array<double, kCenterWinMax> center_win{};
        int center_win_head = 0;
        int center_win_count = 0;
        double center_win_sum = 0.0;
        double center_midi = 60.0;
        double locked_target_midi = 60.0;
        bool has_locked_target = false;
        int jump_confirm_hops = 0;
        int voiced_hold_hops = 0;
        int unvoiced_hops = 0;
        int onset_hops = 0;
        double smooth_base_pitch = 60.0;
        bool base_pitch_init = false;
        double cached_out_period = 200.0;
        float voiced_wet_env = 0.0f;

        // 16-band stereo polyphonic vocoder state (SoA 32-byte aligned for 8-wide AVX2 SIMD!)
        alignas(32) float voc_mod_ic1[kNumVocBands]{};
        alignas(32) float voc_mod_ic2[kNumVocBands]{};
        alignas(32) float voc_car_l_ic1[kNumVocBands]{};
        alignas(32) float voc_car_l_ic2[kNumVocBands]{};
        alignas(32) float voc_car_r_ic1[kNumVocBands]{};
        alignas(32) float voc_car_r_ic2[kNumVocBands]{};
        alignas(32) float voc_env[kNumVocBands]{};
        std::array<VocVoice, kMaxVocVoices> voc_voices{};
        float sib_l_ic1 = 0.0f, sib_l_ic2 = 0.0f;
        float sib_r_ic1 = 0.0f, sib_r_ic2 = 0.0f;
        double voc_last_midi = 60.0;
        double voc_smooth_midi = 60.0;
        float voc_mod_rms_sq = 0.0f;
        float voc_out_rms_sq = 0.0f;
        float voc_target_makeup = 2.4f;
        float voc_makeup_smooth = 1.0f;
        int voc_makeup_counter = 0;
        float voc_noise_lp_l = 0.0f;
        float voc_noise_lp_r = 0.0f;
        uint32_t voc_rng_l = 0x2468ACE1u;
        uint32_t voc_rng_r = 0x13579BDFu;
        int voc_num_voices = 4;

        int64_t write_pos = 0;
        int64_t dbl_write = 0;
        int haas_write = 0;
        int hop_counter = 0;
        int ratio_counter = 0;

        double detected_period = 200.0;
        double detected_midi = 60.0;
        bool voiced = false;
        double target_delta_st = 0.0;
        double smooth_delta_st = 0.0;
        double cached_pitch_ratio = 1.0;
        double dry_lag_smooth = 0.0;
        bool dry_lag_init = false;

        double analysis_phase = 0.0;
        double synth_accum = 0.0;

        double harm_lp_l = 0.0;
        double harm_lp_r = 0.0;
        double harm_hp_l = 0.0;
        double harm_hp_r = 0.0;
        float harm_voiced_env = 0.0f;
        float harm_mix_smooth = 0.0f;
        int last_harmony_mode = -1;
        bool was_harm_active = false;

        float voc_mix_smooth = 0.0f;
        bool was_voc_active = false;

        float mv_mix_smooth = 0.0f;
        float mv_hp_l = 0.0f;
        float mv_hp_r = 0.0f;
        float mv_lp_l = 0.0f;
        float mv_lp_r = 0.0f;
        float mv_in_env = 0.0f;
        float mv_norm_smooth = 0.55f;
        bool was_mv_active = false;
        uint64_t mv_last_held_lo = 0ULL;
        uint64_t mv_last_held_hi = 0ULL;

        double dbl_phase_l = 0.0;
        double dbl_phase_r = 0.5;
        double dbl_lp_l = 0.0;
        double dbl_lp_r = 0.0;
        double dbl_hp_l = 0.0;
        double dbl_hp_r = 0.0;
        double dbl_mix_smooth = 0.0;
        bool was_double_active = false;

        void reset();
        void updateVocoderVoices(const BlockParams& bp, bool apply_glide);
        void updateMidiVocalVoices(const BlockParams& bp);
        void detectPitchYinHalfRate(const BlockParams& bp);
        void updatePitchMarks(double T0);
        double findBestPitchMark(double half_span, double fallback_phase, double T0,
                                 double formant_ratio, double grain_len) const;
        void processPair(float in_l, float in_r, float& out_l, float& out_r,
                         const BlockParams& bp, const VocoderCoeffCache& vc);
      };

      VocoderCoeffCache coeff_cache_{};
      double coeff_sr_ = 0.0;
      std::unique_ptr<StereoLane> lanes_[2];
      NovaFxTelemetry* telemetry_ = nullptr;
      const std::atomic<uint64_t>* held_notes_lo_ = nullptr;
      const std::atomic<uint64_t>* held_notes_hi_ = nullptr;

      JUCE_LEAK_DETECTOR(NovaPitchProcessor)
  };

} // namespace vital
