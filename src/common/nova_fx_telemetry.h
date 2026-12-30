/* Copyright 2026 NOVA Synth (GPLv3)
 * Lock-free 64-byte audio-to-UI DSP telemetry contract (100% headless-safe, zero JUCE headers).
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace vital {

  struct alignas(64) NovaFxTelemetry {
    std::atomic<float> pitch_detected_midi{0.0f};      // 0 = unvoiced, else 36..96
    std::atomic<float> pitch_error_cents{0.0f};        // -50..+50 ct post-snap delta
    std::atomic<float> pitch_target_midi{0.0f};        // 0 = unvoiced, else locked target MIDI note
    std::atomic<float> pitch_raw_error_cents{0.0f};    // -100..+100 ct raw incoming error vs target
    std::atomic<float> deess_gr_db{0.0f};              // 0..8 dB attenuation @ 6.5 kHz
    std::atomic<float> mud_gr_db{0.0f};                // 0..6 dB attenuation @ 240 Hz
    std::atomic<float> expander_gr_db{0.0f};           // 0..18 dB pre-FX soft noise expander GR
    std::atomic<float> fx_duck_gr_db{0.0f};            // 0..7 dB tail ducking
    std::atomic<float> pump_gain_db{0.0f};             // -24..0 dB combined pump envelope
    std::atomic<float> sc_low_gr_db{0.0f};             // 0..12 dB <150 Hz kick duck
    std::atomic<float> vox_pocket_gr_db{0.0f};         // 0..6 dB max 3-band mid carve
    std::atomic<float> soft_clip_gr_db{0.0f};          // 0..6 dB soft clipper kiss
    std::atomic<float> in_rms_db{-96.0f};              // input RMS level dBFS
    std::atomic<float> out_rms_db{-96.0f};             // output RMS level dBFS
    std::atomic<float> in_peak_db{-96.0f};             // input peak level dBFS
    std::atomic<float> out_peak_db{-96.0f};            // output peak level dBFS
    std::atomic<uint32_t> sc_source_mode{0u};          // 0=PPQ, 1=SHM, 2=AUX_BUS_1_2
    std::atomic<uint32_t> active_stutter_step{0u};     // 0=off, 1..5 active stutter mode/step
    std::atomic<uint32_t> harmony_active_voices{0u};   // 0..4 active diatonic choir voices
    std::atomic<uint32_t> vocoder_midi_held{0u};       // count of held MIDI notes (held_notes_lo_/hi_)
    std::atomic<uint32_t> vocoder_mode{0u};            // 0=CHRD, 1=TKBX, 2=SAW5, 3=WHSP
    std::atomic<float> vocoder_mix{0.0f};              // 0..1 active vocoder wet mix
    std::atomic<float> comp_gr_db{0.0f};               // 0..36 dB compressor gain reduction

    void reset() noexcept {
      pitch_detected_midi.store(0.0f, std::memory_order_relaxed);
      pitch_error_cents.store(0.0f, std::memory_order_relaxed);
      pitch_target_midi.store(0.0f, std::memory_order_relaxed);
      pitch_raw_error_cents.store(0.0f, std::memory_order_relaxed);
      deess_gr_db.store(0.0f, std::memory_order_relaxed);
      mud_gr_db.store(0.0f, std::memory_order_relaxed);
      expander_gr_db.store(0.0f, std::memory_order_relaxed);
      fx_duck_gr_db.store(0.0f, std::memory_order_relaxed);
      pump_gain_db.store(0.0f, std::memory_order_relaxed);
      sc_low_gr_db.store(0.0f, std::memory_order_relaxed);
      vox_pocket_gr_db.store(0.0f, std::memory_order_relaxed);
      soft_clip_gr_db.store(0.0f, std::memory_order_relaxed);
      in_rms_db.store(-96.0f, std::memory_order_relaxed);
      out_rms_db.store(-96.0f, std::memory_order_relaxed);
      in_peak_db.store(-96.0f, std::memory_order_relaxed);
      out_peak_db.store(-96.0f, std::memory_order_relaxed);
      sc_source_mode.store(0u, std::memory_order_relaxed);
      active_stutter_step.store(0u, std::memory_order_relaxed);
      harmony_active_voices.store(0u, std::memory_order_relaxed);
      vocoder_midi_held.store(0u, std::memory_order_relaxed);
      vocoder_mode.store(0u, std::memory_order_relaxed);
      vocoder_mix.store(0.0f, std::memory_order_relaxed);
      comp_gr_db.store(0.0f, std::memory_order_relaxed);
    }
  };

  static_assert(sizeof(NovaFxTelemetry) == 128, "NovaFxTelemetry must occupy two 64-byte cache lines");

} // namespace vital
