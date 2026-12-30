/* NOVA Synth v2.1 Real-Time Spectral Morph & Vocoder Processor (GPLv3)
 *
 * Phase-preserving cross-spectral envelope transfer adapted from QenTerra Morph:
 *   Copyright (c) 2026 Nikita Melnychenko (QenTerra) — MIT License.
 */

#include "nova_spectral_morph.h"
#include "sample_source.h"

#include <algorithm>
#include <cmath>

namespace vital {

  namespace {
    constexpr float kMorphPi = 3.14159265358979323846f;
    constexpr float kDryFloor = 3.16227766e-6f;     // -110 dBFS
    constexpr float kKnee = 0.94f;
    constexpr float kSpectralLimit = 1.38155106f;   // +/-12 dB in ln domain
    constexpr float kBaseDynamicsLimit = 0.46051702f; // +/-4 dB at default dyn_norm=0.5

    template<int N>
    struct FftPlan {
      std::array<int, N> rev{};
      std::array<float, N> window{};
      std::array<std::complex<float>, N / 2> twiddle{};

      FftPlan() {
        for (int i = 0; i < N; ++i) {
          unsigned r = 0;
          unsigned b = static_cast<unsigned>(i);
          for (int j = N; j > 1; j >>= 1) {
            r = (r << 1) | (b & 1u);
            b >>= 1;
          }
          rev[static_cast<size_t>(i)] = static_cast<int>(r);
          window[static_cast<size_t>(i)] = std::sin(kMorphPi * (static_cast<float>(i) + 0.5f) / static_cast<float>(N));
        }
        for (int i = 0; i < N / 2; ++i) {
          float angle = -2.0f * kMorphPi * static_cast<float>(i) / static_cast<float>(N);
          twiddle[static_cast<size_t>(i)] = std::complex<float>(std::cos(angle), std::sin(angle));
        }
      }

      void fft(std::complex<float>* x, bool inverse) const noexcept {
        for (int i = 0; i < N; ++i) {
          int r = rev[static_cast<size_t>(i)];
          if (i < r)
            std::swap(x[i], x[r]);
        }
        for (int len = 2; len <= N; len <<= 1) {
          int half = len >> 1;
          int step = N / len;
          for (int offset = 0; offset < N; offset += len) {
            for (int j = 0; j < half; ++j) {
              const auto t = twiddle[static_cast<size_t>(j * step)];
              const auto odd = x[offset + j + half] * (inverse ? std::conj(t) : t);
              const auto even = x[offset + j];
              x[offset + j] = even + odd;
              x[offset + j + half] = even - odd;
            }
          }
        }
        if (inverse) {
          const float inv_n = 1.0f / static_cast<float>(N);
          for (int i = 0; i < N; ++i)
            x[i] *= inv_n;
        }
      }
    };

    const FftPlan<512>& plan512() {
      static const FftPlan<512> p;
      return p;
    }

    const FftPlan<2048>& plan2048() {
      static const FftPlan<2048> p;
      return p;
    }

    inline float peakGuard(float sample, float original) noexcept {
      const float threshold = std::clamp(std::abs(original), kKnee, 0.99999f);
      const float mag = std::abs(sample);
      if (mag <= threshold)
        return (mag < 1.0e-30f) ? 0.0f : sample;
      const float over = mag - threshold;
      const float width = 1.0f - threshold;
      return std::copysign(threshold + width * (over / (width + over)), sample);
    }

    inline float safeSample(float x) noexcept {
      return std::isfinite(x) ? std::clamp(x, -16.0f, 16.0f) : 0.0f;
    }
  } // namespace

  NovaSpectralMorphProcessor::NovaSpectralMorphProcessor()
      : Processor(kNumInputs, 1) {
    // Lazy-allocate MorphBuffers + FFT plans on first active use (saves ~172 KB/instance when Morph is off).
    hardReset();
  }

  NovaSpectralMorphProcessor::NovaSpectralMorphProcessor(const NovaSpectralMorphProcessor& other)
      : Processor(other),
        internal_sample_(other.internal_sample_),
        sample_phase_(0.0),
        active_fft_size_(other.active_fft_size_),
        frozen_fft_size_(other.frozen_fft_size_),
        has_frozen_shape_(other.has_frozen_shape_),
        last_source_mode_(other.last_source_mode_) {
    if (other.has_frozen_shape_ && other.bufs_) {
      bufs_ = std::make_unique<MorphBuffers>();
      bufs_->frozen_shape = other.bufs_->frozen_shape;
    }
    resetRings();
  }

  void NovaSpectralMorphProcessor::ensureBuffersAllocated() {
    if (!bufs_) {
      (void)plan512();
      (void)plan2048();
      bufs_ = std::make_unique<MorphBuffers>();
    }
  }

  void NovaSpectralMorphProcessor::resetRings() noexcept {
    if (bufs_) {
      bufs_->in_prim_l.fill(0.0f);
      bufs_->in_prim_r.fill(0.0f);
      bufs_->in_guide_l.fill(0.0f);
      bufs_->in_guide_r.fill(0.0f);
      bufs_->out_l.fill(0.0f);
      bufs_->out_r.fill(0.0f);
      bufs_->prev_mag.fill(0.0f);
      bufs_->smoothed.fill(0.0f);
    }
    write_pos_ = 0;
    hop_counter_ = 0;
    slow_prim_rms_ = 0.02;
    slow_guide_rms_ = 0.02;
    fade_in_samples_ = 64;
    samples_since_reset_ = 0;
  }

  void NovaSpectralMorphProcessor::hardReset() {
    resetRings();
    if (bufs_) {
      bufs_->sc_l.fill(0.0f);
      bufs_->sc_r.fill(0.0f);
    }
    sc_count_ = 0;
    sc_active_ = false;
    sample_phase_ = 0.0;
    was_active_ = false;
    last_source_mode_ = kSourceOff;
  }

  void NovaSpectralMorphProcessor::feedSidechainBlock(const float* left, const float* right,
                                                      int num_samples) noexcept {
    if (!left || num_samples <= 0 || !bufs_) {
      sc_count_ = 0;
      sc_active_ = false;
      return;
    }
    const int n = std::min(num_samples, kMaxSidechainBlock);
    const float* rptr = right ? right : left;
    for (int i = 0; i < n; ++i) {
      bufs_->sc_l[static_cast<size_t>(i)] = safeSample(left[i]);
      bufs_->sc_r[static_cast<size_t>(i)] = safeSample(rptr[i]);
    }
    sc_count_ = n;
    sc_active_ = true;
  }

  void NovaSpectralMorphProcessor::clearSidechainActive() noexcept {
    sc_count_ = 0;
    sc_active_ = false;
  }

  bool NovaSpectralMorphProcessor::isActive() const noexcept {
    const float amt = input(kAmount)->source ? std::clamp(input(kAmount)->at(0)[0], 0.0f, 1.0f) : 0.0f;
    const int src = input(kSource)->source ? static_cast<int>(std::lround(input(kSource)->at(0)[0])) : kSourceOff;
    return (amt > 1.0e-4f) && (src > kSourceOff);
  }

  int NovaSpectralMorphProcessor::getLatencySamples() const noexcept {
    if (!isActive())
      return 0;
    const int res = input(kResolution)->source
                        ? static_cast<int>(std::lround(input(kResolution)->at(0)[0]))
                        : 0;
    const int fft_size = (res >= 1) ? kSilkyFftSize : kLiveFftSize;
    return fft_size - 1;
  }

  void NovaSpectralMorphProcessor::process(int num_samples) {
    processWithInput(input(kAudio)->source->buffer, num_samples);
  }

  void NovaSpectralMorphProcessor::processFrame(int fft_size, float amt, int source_mode, int direction,
                                                float bw_norm, float transient_guard, float dyn_norm) noexcept {
    const int N = fft_size;
    const int H = N >> 2;
    const int K = (N >> 1) + 1;
    const uint32_t frame_start = write_pos_ - static_cast<uint32_t>(N);

    const float* win = (N == kSilkyFftSize) ? plan2048().window.data() : plan512().window.data();

    const bool swap_roles = (direction >= 1) && (source_mode != kSourceFreeze);
    auto& b = *bufs_;
    const auto& prim_l = swap_roles ? b.in_guide_l : b.in_prim_l;
    const auto& prim_r = swap_roles ? b.in_guide_r : b.in_prim_r;
    const auto& guide_l = swap_roles ? b.in_prim_l : b.in_guide_l;
    const auto& guide_r = swap_roles ? b.in_prim_r : b.in_guide_r;

    const bool need_guide_fft = (source_mode != kSourceFreeze) || !has_frozen_shape_ ||
                                (frozen_fft_size_ != N) ||
                                freeze_capture_pending_.load(std::memory_order_acquire);

    // Window primary (and guide only when needed)
    double energy_x = 0.0;
    double energy_y = 0.0;
    for (int j = 0; j < N; ++j) {
      const size_t idx = static_cast<size_t>((frame_start + static_cast<uint32_t>(j)) & kRingMask);
      const float w = win[j];
      const Complex vx(prim_l[idx] * w, prim_r[idx] * w);
      b.fft_x[static_cast<size_t>(j)] = vx;
      energy_x += static_cast<double>(vx.real()) * vx.real() + static_cast<double>(vx.imag()) * vx.imag();

      if (need_guide_fft) {
        const Complex vy(guide_l[idx] * w, guide_r[idx] * w);
        b.fft_y[static_cast<size_t>(j)] = vy;
        energy_y += static_cast<double>(vy.real()) * vy.real() + static_cast<double>(vy.imag()) * vy.imag();
      }
    }

    const double rms_x = std::sqrt(energy_x / static_cast<double>(N));
    const double rms_y = std::sqrt(energy_y / static_cast<double>(N));

    if (N == kSilkyFftSize)
      plan2048().fft(b.fft_x.data(), false);
    else
      plan512().fft(b.fft_x.data(), false);

    b.pow_x[0] = 0.0;
    for (int k = 0; k < K; ++k) {
      const int mirror = (N - k) % N;
      const Complex zk = b.fft_x[static_cast<size_t>(k)];
      const Complex zm = b.fft_x[static_cast<size_t>(mirror)];
      const double bin = 0.5 * (static_cast<double>(std::norm(zk)) + static_cast<double>(std::norm(zm)));
      b.pow_x[static_cast<size_t>(k + 1)] = b.pow_x[static_cast<size_t>(k)] + bin;
    }

    if (need_guide_fft) {
      if (N == kSilkyFftSize)
        plan2048().fft(b.fft_y.data(), false);
      else
        plan512().fft(b.fft_y.data(), false);

      b.pow_y[0] = 0.0;
      for (int k = 0; k < K; ++k) {
        const int mirror = (N - k) % N;
        const Complex zk = b.fft_y[static_cast<size_t>(k)];
        const Complex zm = b.fft_y[static_cast<size_t>(mirror)];
        const double bin = 0.5 * (static_cast<double>(std::norm(zk)) + static_cast<double>(std::norm(zm)));
        b.pow_y[static_cast<size_t>(k + 1)] = b.pow_y[static_cast<size_t>(k)] + bin;
      }
    }

    const double eX = b.pow_x[static_cast<size_t>(K)];
    const double eY = b.pow_y[static_cast<size_t>(K)];
    const float bw_frac = 0.06f + std::clamp(bw_norm, 0.0f, 1.0f) * 0.19f; // 0.40 -> ~0.136 (QenTerra 0.135)

    // Handle Freeze capture: capture sidechain if active, else primary's own spectral shape.
    // Keep freeze_capture_pending_ armed until a non-silent frame actually arrives!
    if (source_mode == kSourceFreeze) {
      const bool pending = freeze_capture_pending_.load(std::memory_order_acquire);
      const bool want_capture = pending || !has_frozen_shape_ || (frozen_fft_size_ != N);
      if (want_capture) {
        const bool use_y_for_freeze = (sc_active_ && rms_y > kDryFloor * 8.0 && eY > 1.0e-18);
        const bool use_x_for_freeze = (!use_y_for_freeze && rms_x > kDryFloor * 8.0 && eX > 1.0e-18);
        if (use_y_for_freeze || use_x_for_freeze) {
          const auto& src_pow = use_y_for_freeze ? b.pow_y : b.pow_x;
          const double src_e = use_y_for_freeze ? eY : eX;
          for (int k = 0; k < K; ++k) {
            const int half = std::max(2, static_cast<int>(std::lround(static_cast<float>(k) * bw_frac)));
            const int lo = std::max(0, k - half);
            const int hi = std::min(K, k + half + 1);
            b.frozen_shape[static_cast<size_t>(k)] =
                (src_pow[static_cast<size_t>(hi)] - src_pow[static_cast<size_t>(lo)]) /
                ((src_e + 1.0e-24) * static_cast<double>(hi - lo));
          }
          frozen_fft_size_ = N;
          has_frozen_shape_ = true;
          if (pending)
            freeze_capture_pending_.store(false, std::memory_order_release);
        }
      }
    }

    // Spectral-flux transient detector on primary (QenTerra Morph)
    double flux = 0.0;
    double magnitude = 0.0;
    for (int k = 0; k < K; ++k) {
      const float m = static_cast<float>(std::sqrt(std::max(0.0,
                          b.pow_x[static_cast<size_t>(k + 1)] - b.pow_x[static_cast<size_t>(k)])));
      flux += std::max(0.0f, m - b.prev_mag[static_cast<size_t>(k)]);
      magnitude += m;
      b.prev_mag[static_cast<size_t>(k)] = m;
    }
    const float transient = std::clamp(static_cast<float>(flux / (magnitude + 1.0e-20) - 0.06) * 2.5f, 0.0f, 1.0f);

    // Causal ~1.0s slow RMS baselines for real-time relative dynamics imprint
    const double sr = std::max(8000.0, static_cast<double>(getSampleRate()));
    const double slow_alpha = 1.0 - std::exp(-static_cast<double>(H) / (1.0 * sr));
    if (rms_x > kDryFloor)
      slow_prim_rms_ += slow_alpha * (rms_x - slow_prim_rms_);
    if (rms_y > kDryFloor)
      slow_guide_rms_ += slow_alpha * (rms_y - slow_guide_rms_);

    const double active_guide_rms = (source_mode == kSourceFreeze)
                                        ? (has_frozen_shape_ ? std::max(rms_x, 0.05) : 0.0)
                                        : rms_y;
    const float activity = std::clamp(
        static_cast<float>((std::min(rms_x, active_guide_rms) - kDryFloor) / (3.0 * kDryFloor)),
        0.0f, 1.0f);
    const float guard = std::clamp(transient_guard, 0.0f, 1.0f);
    const float strength = amt * activity * (1.0f - guard * transient);

    const float dyn_scale = std::clamp(dyn_norm, 0.0f, 1.0f);
    const float dyn_limit = kBaseDynamicsLimit * (0.25f + 1.5f * dyn_scale);
    float dynamic = 0.0f;
    if (source_mode != kSourceFreeze && dyn_scale > 1.0e-3f) {
      const double ratio_dyn = (rms_y / (slow_guide_rms_ + 1.0e-6) + 0.04) /
                               (rms_x / (slow_prim_rms_ + 1.0e-6) + 0.04);
      dynamic = std::clamp(0.27f * (2.0f * dyn_scale) * static_cast<float>(std::log(ratio_dyn)),
                           -dyn_limit, dyn_limit);
    }

    // Hop-time & sample-rate normalized envelope smoothing (~4.1 ms tau across 512/2048 & 44.1-192 kHz)
    const float smooth_alpha = static_cast<float>(
        std::clamp(1.0 - std::exp(-static_cast<double>(H) / (0.0041 * sr)), 0.05, 0.92));
    const float bin_hz_step = static_cast<float>(sr) / static_cast<float>(N);

    constexpr double kBinFloor = 1.0e-6;
    for (int k = 0; k < K; ++k) {
      const int half = std::max(2, static_cast<int>(std::lround(static_cast<float>(k) * bw_frac)));
      const int lo = std::max(0, k - half);
      const int hi = std::min(K, k + half + 1);
      const double primary_shape = (b.pow_x[static_cast<size_t>(hi)] - b.pow_x[static_cast<size_t>(lo)]) /
                                   ((eX + 1.0e-24) * static_cast<double>(hi - lo));
      const double guide_shape =
          (source_mode == kSourceFreeze && has_frozen_shape_)
              ? b.frozen_shape[static_cast<size_t>(k)]
              : ((b.pow_y[static_cast<size_t>(hi)] - b.pow_y[static_cast<size_t>(lo)]) /
                 ((eY + 1.0e-24) * static_cast<double>(hi - lo)));

      const float colour = std::clamp(
          0.5f * static_cast<float>(std::log((guide_shape + kBinFloor) / (primary_shape + kBinFloor))),
          -kSpectralLimit, kSpectralLimit);
      const float desired = colour + dynamic;
      float& sm = b.smoothed[static_cast<size_t>(k)];
      sm += smooth_alpha * (desired - sm);

      // Preserve DC & <35 Hz infra, ease smoothly 35..120 Hz independent of FFT size / SR (100% phase preserved!)
      const float bass_ease = (k == 0)
                                  ? 0.0f
                                  : std::clamp((static_cast<float>(k) * bin_hz_step - 35.0f) / 85.0f, 0.0f, 1.0f);
      const float gain = std::exp(strength * sm * bass_ease);
      b.fft_x[static_cast<size_t>(k)] *= gain;
      if (k != 0 && k != (N >> 1))
        b.fft_x[static_cast<size_t>(N - k)] *= gain;
    }

    if (N == kSilkyFftSize)
      plan2048().fft(b.fft_x.data(), true);
    else
      plan512().fft(b.fft_x.data(), true);

    // 4x sine-window overlap-add: sum of 4 shifted sin^2 windows == 2.0, so 0.5 * win[j] gives unity!
    for (int j = 0; j < N; ++j) {
      const size_t idx = static_cast<size_t>((frame_start + static_cast<uint32_t>(j)) & kRingMask);
      const float w = 0.5f * win[j];
      b.out_l[idx] += w * b.fft_x[static_cast<size_t>(j)].real();
      b.out_r[idx] += w * b.fft_x[static_cast<size_t>(j)].imag();
    }
  }

  void NovaSpectralMorphProcessor::processWithInput(const poly_float* audio_in, int num_samples) {
    poly_float* out = output()->buffer;
    if (num_samples <= 0)
      return;

    const float amt = input(kAmount)->source ? std::clamp(input(kAmount)->at(0)[0], 0.0f, 1.0f) : 0.0f;
    const int src = input(kSource)->source
                        ? std::clamp(static_cast<int>(std::lround(input(kSource)->at(0)[0])), 0, 3)
                        : kSourceOff;
    const int dir = input(kDirection)->source
                        ? std::clamp(static_cast<int>(std::lround(input(kDirection)->at(0)[0])), 0, 1)
                        : 0;
    const int res = input(kResolution)->source
                        ? std::clamp(static_cast<int>(std::lround(input(kResolution)->at(0)[0])), 0, 1)
                        : 0;
    const float bw = input(kBandwidth)->source ? std::clamp(input(kBandwidth)->at(0)[0], 0.0f, 1.0f) : 0.40f;
    const float guard = input(kTransientGuard)->source
                            ? std::clamp(input(kTransientGuard)->at(0)[0], 0.0f, 1.0f)
                            : 0.78f;
    const float dyn = input(kDynamicsDepth)->source
                          ? std::clamp(input(kDynamicsDepth)->at(0)[0], 0.0f, 1.0f)
                          : 0.50f;

    const bool active = (amt > 1.0e-4f) && (src > kSourceOff);
    if (!active) {
      if (was_active_) {
        resetRings();
        was_active_ = false;
      }
      last_source_mode_ = src;
      if (out != audio_in)
        utils::copyBuffer(out, audio_in, num_samples);
      return;
    }

    ensureBuffersAllocated();
    auto& b = *bufs_;
    const int fft_size = (res >= 1) ? kSilkyFftSize : kLiveFftSize;
    const int hop_size = fft_size >> 2;

    if (wake_reset_pending_.exchange(false, std::memory_order_acq_rel) ||
        !was_active_ || fft_size != active_fft_size_) {
      active_fft_size_ = fft_size;
      resetRings();
      was_active_ = true;
    }

    if (src == kSourceFreeze && last_source_mode_ != kSourceFreeze)
      freeze_capture_pending_.store(true, std::memory_order_release);
    last_source_mode_ = src;

    // Acquire internal SampleSource view safely if Source == SAMPLE
    Sample::GuideView sample_view{};
    double sample_step = 1.0;
    if (src == kSourceSample && internal_sample_) {
      sample_view = internal_sample_->acquireGuideView();
      if (sample_view.length > 0) {
        const double host_sr = std::max(8000.0, static_cast<double>(getSampleRate()));
        sample_step = static_cast<double>(sample_view.sample_rate) / host_sr;
        if (sample_phase_ >= static_cast<double>(sample_view.length) || sample_phase_ < 0.0)
          sample_phase_ = 0.0;
      }
    }

    const bool swap_roles = (dir >= 1) && (src != kSourceFreeze);

    for (int i = 0; i < num_samples; ++i) {
      const float pl = safeSample(audio_in[i][0]);
      const float pr = safeSample(audio_in[i][1]);

      float gl = 0.0f;
      float gr = 0.0f;
      if (src == kSourceSidechain || src == kSourceFreeze) {
        if (sc_active_ && i < sc_count_) {
          gl = b.sc_l[static_cast<size_t>(i)];
          gr = b.sc_r[static_cast<size_t>(i)];
        }
      }
      else if (src == kSourceSample && sample_view.left && sample_view.length > 1) {
        const int len = sample_view.length;
        const int idx0 = static_cast<int>(sample_phase_) % len;
        const int idx1 = (idx0 + 1) % len;
        const float frac = static_cast<float>(sample_phase_ - std::floor(sample_phase_));
        gl = sample_view.left[idx0] + frac * (sample_view.left[idx1] - sample_view.left[idx0]);
        gr = sample_view.right[idx0] + frac * (sample_view.right[idx1] - sample_view.right[idx0]);
        // Click-free 64-sample cosine loop crossfade at sample boundary
        const int xfade = (len > 128) ? std::min(64, len / 4) : 0;
        if (xfade > 0 && idx0 >= len - xfade) {
          const int tail_off = idx0 - (len - xfade);
          const float t = (static_cast<float>(tail_off) + frac) / static_cast<float>(xfade);
          const float w_head = 0.5f * (1.0f - std::cos(kMorphPi * std::clamp(t, 0.0f, 1.0f)));
          const int h0 = tail_off % len;
          const int h1 = (h0 + 1) % len;
          const float hl = sample_view.left[h0] + frac * (sample_view.left[h1] - sample_view.left[h0]);
          const float hr = sample_view.right[h0] + frac * (sample_view.right[h1] - sample_view.right[h0]);
          gl = gl * (1.0f - w_head) + hl * w_head;
          gr = gr * (1.0f - w_head) + hr * w_head;
        }
        sample_phase_ += sample_step;
        if (sample_phase_ >= static_cast<double>(len)) {
          const double loop_span = static_cast<double>(len - xfade);
          sample_phase_ -= (loop_span > 1.0) ? loop_span : static_cast<double>(len);
        }
      }

      const size_t widx = static_cast<size_t>(write_pos_ & kRingMask);
      b.in_prim_l[widx] = pl;
      b.in_prim_r[widx] = pr;
      b.in_guide_l[widx] = gl;
      b.in_guide_r[widx] = gr;
      write_pos_++;
      hop_counter_++;
      if (samples_since_reset_ < kMaxFftSize + 256)
        samples_since_reset_++;

      if (hop_counter_ >= hop_size) {
        hop_counter_ = 0;
        processFrame(fft_size, amt, src, dir, bw, guard, dyn);
      }

      const size_t ridx = static_cast<size_t>((write_pos_ - static_cast<uint32_t>(fft_size)) & kRingMask);
      float ol = b.out_l[ridx];
      float or_ = b.out_r[ridx];
      b.out_l[ridx] = 0.0f;
      b.out_r[ridx] = 0.0f;

      const float ref_l = swap_roles ? b.in_guide_l[ridx] : b.in_prim_l[ridx];
      const float ref_r = swap_roles ? b.in_guide_r[ridx] : b.in_prim_r[ridx];
      ol = peakGuard(ol, ref_l);
      or_ = peakGuard(or_, ref_r);

      // Start 64-sample cosine fade-in at exact sample N-1 (first valid OLA output sample!)
      if (samples_since_reset_ >= fft_size && fade_in_samples_ > 0) {
        const float t = static_cast<float>(65 - fade_in_samples_) / 64.0f;
        const float fade = 0.5f * (1.0f - std::cos(kMorphPi * t));
        ol *= fade;
        or_ *= fade;
        fade_in_samples_--;
      }

      out[i] = poly_float(ol, or_, 0.0f, 0.0f);
    }

    if (sample_view.left && internal_sample_)
      internal_sample_->releaseGuideView();
  }

} // namespace vital
