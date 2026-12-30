/* NOVA Synth v2.1 Real-Time Spectral Morph & Vocoder Processor (GPLv3)
 *
 * Core phase-preserving log-domain cross-spectral envelope transfer algorithm
 * adapted from QenTerra Morph (https://github.com/qenterra/morph):
 *   Copyright (c) 2026 Nikita Melnychenko (QenTerra) — MIT License.
 *
 * Real-time streaming adaptations for NOVA Synth / NOVA Synth FX:
 *   - Zero-allocation 4x-overlap stereo STFT ring buffer (512-pt Live 10.6ms / 2048-pt Silky 42.6ms)
 *   - Dual-speed causal RMS baseline trackers for real-time relative dynamics transfer
 *   - Three guide sources: VST3 Aux Bus 2 Sidechain, Internal SampleSource, and Spectral Freeze
 *   - Bidirectional A->B / B->A swap, sweepable proportional bandwidth, transient guard & peak guard
 *   - True 0-CPU, 0-sample-latency bypass whenever Morph Amount == 0 or Source == OFF.
 */

#pragma once

#include "processor.h"

#include <array>
#include <atomic>
#include <complex>
#include <cstdint>
#include <memory>

namespace vital {

  class Sample;

  class NovaSpectralMorphProcessor : public Processor {
    public:
      enum {
        kAudio,
        kAmount,
        kSource,
        kDirection,
        kResolution,
        kBandwidth,
        kTransientGuard,
        kDynamicsDepth,
        kNumInputs
      };

      enum SourceMode {
        kSourceOff = 0,
        kSourceSidechain = 1,
        kSourceSample = 2,
        kSourceFreeze = 3
      };

      static constexpr int kLiveFftSize = 512;
      static constexpr int kSilkyFftSize = 2048;
      static constexpr int kMaxFftSize = kSilkyFftSize;
      static constexpr int kMaxBins = kMaxFftSize / 2 + 1;
      static constexpr int kRingSize = 4096;
      static constexpr int kRingMask = kRingSize - 1;
      static constexpr int kMaxSidechainBlock = 1024;

      NovaSpectralMorphProcessor();
      NovaSpectralMorphProcessor(const NovaSpectralMorphProcessor& other);
      virtual ~NovaSpectralMorphProcessor() = default;

      virtual Processor* clone() const override { return new NovaSpectralMorphProcessor(*this); }
      void process(int num_samples) override;
      void processWithInput(const poly_float* audio_in, int num_samples);
      void hardReset() override;

      bool isActive() const noexcept;
      int getLatencySamples() const noexcept;

      void setInternalSample(Sample* sample) noexcept { internal_sample_ = sample; }
      void ensureBuffersAllocated();
      void feedSidechainBlock(const float* left, const float* right, int num_samples) noexcept;
      void clearSidechainActive() noexcept;
      void triggerFreezeCapture() noexcept { freeze_capture_pending_.store(true, std::memory_order_release); }
      void notifyWakeFromIdle() noexcept { wake_reset_pending_.store(true, std::memory_order_release); }
      void notifyBypassed() noexcept {
        if (was_active_) {
          resetRings();
          was_active_ = false;
        }
      }

    private:
      using Complex = std::complex<float>;

      struct MorphBuffers {
        // Sidechain block staging (populated per audio sub-block from VST3 Aux Bus 2 or headless CLI)
        std::array<float, kMaxSidechainBlock> sc_l{};
        std::array<float, kMaxSidechainBlock> sc_r{};
        // Streaming OLA ring buffers
        std::array<float, kRingSize> in_prim_l{};
        std::array<float, kRingSize> in_prim_r{};
        std::array<float, kRingSize> in_guide_l{};
        std::array<float, kRingSize> in_guide_r{};
        std::array<float, kRingSize> out_l{};
        std::array<float, kRingSize> out_r{};
        // Per-frame STFT scratch
        std::array<Complex, kMaxFftSize> fft_x{};
        std::array<Complex, kMaxFftSize> fft_y{};
        std::array<double, kMaxBins + 1> pow_x{};
        std::array<double, kMaxBins + 1> pow_y{};
        std::array<float, kMaxBins> prev_mag{};
        std::array<float, kMaxBins> smoothed{};
        // Spectral Freeze state
        std::array<double, kMaxBins> frozen_shape{};
      };

      void resetRings() noexcept;
      void processFrame(int fft_size, float amt, int source_mode, int direction,
                        float bw_norm, float transient_guard, float dyn_norm) noexcept;

      Sample* internal_sample_ = nullptr;
      std::unique_ptr<MorphBuffers> bufs_;
      int sc_count_ = 0;
      bool sc_active_ = false;

      // Internal sample guide playback phase
      double sample_phase_ = 0.0;

      uint32_t write_pos_ = 0;
      int hop_counter_ = 0;
      int active_fft_size_ = kLiveFftSize;
      bool was_active_ = false;
      int fade_in_samples_ = 0;
      int samples_since_reset_ = 0;

      // Causal dual-speed RMS baselines for real-time relative dynamics transfer
      double slow_prim_rms_ = 0.02;
      double slow_guide_rms_ = 0.02;

      int frozen_fft_size_ = 0;
      bool has_frozen_shape_ = false;
      int last_source_mode_ = kSourceOff;
      std::atomic<bool> freeze_capture_pending_{false};
      std::atomic<bool> wake_reset_pending_{false};
  };

} // namespace vital
