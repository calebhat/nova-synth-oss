/* NOVA Riff Zero-Latency Bitwig PPQ + Dry Mono DI POSIX Shared-Memory Tap (GPLv3)
 *
 * Exact binary layout shared with cpp-riff-dsp and cpp-highway-ui at /dev/shm/nova-riff-sync.
 * Zero syscalls, zero mutexes, and zero heap allocations on the audio thread!
 *
 * Layout (sizeof(NovaRiffShm) == 1311104):
 *   Cache Line 0    (offset       0,      64B): header + seqlock + host transport/PPQ
 *   Cache Line 1    (offset      64,      64B): flags + audio format + ring write_count + peak
 *   Cache Lines 2-5 (offset     128,     256B): chart seqlock + length + ipc_sock_path + track_name
 *   Audio Ring      (offset     384, 1048576B): 262144 dry mono DI channel-0 float32 samples
 *   Project Chart   (offset 1048960,  262144B): null-terminated embedded chart JSON
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace nova_riff {

  static constexpr const char* kNovaRiffShmName = "/nova-riff-sync";
  static constexpr uint32_t kNovaRiffMagic = 0x4E565246u; // "NVRF"
  static constexpr uint32_t kNovaRiffVersion = 2u;
  static constexpr uint32_t kNovaRiffRingSamples = 262144u;
  static constexpr uint32_t kNovaRiffRingMask = 0x3FFFFu;
  static constexpr uint32_t kNovaRiffMaxChartBytes = 262144u;
  static constexpr int64_t kNovaRiffStaleNs = 250000000LL; // 250 ms

  static constexpr uint32_t kFlagIsPlaying = 1u << 0;
  static constexpr uint32_t kFlagIsLooping = 1u << 1;
  static constexpr uint32_t kFlagIsRecording = 1u << 2;
  static constexpr uint32_t kFlagTapActive = 1u << 3;
  static constexpr uint32_t kFlagHasChart = 1u << 4;

  static constexpr uint32_t kAudioFlagsMask =
      kFlagIsPlaying | kFlagIsLooping | kFlagIsRecording | kFlagTapActive;

  struct NovaRiffShm {
    // --- Cache Line 0 (alignas(64), 64 bytes) ---
    alignas(64) std::atomic<uint32_t> magic;
    std::atomic<uint32_t> version;
    std::atomic<uint64_t> seq;
    double ppq_position;
    double bpm;
    double ppq_loop_start;
    double ppq_loop_end;
    int64_t host_sample_pos;
    int64_t updated_monotonic_ns;

    // --- Cache Line 1 (alignas(64), 64 bytes) ---
    alignas(64) std::atomic<uint32_t> flags;
    std::atomic<uint32_t> sample_rate;
    std::atomic<uint32_t> block_size;
    std::atomic<uint32_t> writer_pid;
    std::atomic<uint64_t> write_count;
    std::atomic<uint32_t> input_peak_bits;
    uint32_t pad1[7];

    // --- Cache Lines 2..5 (alignas(64), 256 bytes) ---
    alignas(64) std::atomic<uint64_t> chart_seq;
    std::atomic<uint32_t> chart_len;
    uint32_t chart_reserved;
    char ipc_sock_path[112];
    char track_name[128];

    // --- Audio Ring (1,048,576 bytes) ---
    float di_ring[kNovaRiffRingSamples];

    // --- Embedded Project Chart (262,144 bytes) ---
    char chart_json[kNovaRiffMaxChartBytes];
  };

  static_assert(offsetof(NovaRiffShm, magic) == 0, "magic offset must be 0");
  static_assert(offsetof(NovaRiffShm, flags) == 64, "flags offset must be 64");
  static_assert(offsetof(NovaRiffShm, chart_seq) == 128, "chart_seq offset must be 128");
  static_assert(offsetof(NovaRiffShm, ipc_sock_path) == 144, "ipc_sock_path offset must be 144");
  static_assert(offsetof(NovaRiffShm, track_name) == 256, "track_name offset must be 256");
  static_assert(offsetof(NovaRiffShm, di_ring) == 384, "di_ring offset must be 384");
  static_assert(offsetof(NovaRiffShm, chart_json) == 1048960, "chart_json offset must be 1048960");
  static_assert(sizeof(NovaRiffShm) == 1311104, "NovaRiffShm must be exactly 1311104 bytes");

  inline uint32_t floatToBits(float f) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(uint32_t));
    return bits;
  }

  inline float bitsToFloat(uint32_t bits) noexcept {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
  }

  // Safe non-RT initialization (call in SynthPlugin constructor for NOVA_FX_PLUGIN)
  NovaRiffShm* initRiffShm();

  // Lock-free, zero-syscall audio-thread accessor (returns nullptr if not yet initialized)
  NovaRiffShm* getRiffShm() noexcept;

  // Monotonic nanosecond clock (vDSO on Linux x86_64 -> zero kernel syscall)
  int64_t nowMonotonicNs() noexcept;

  // Real-time-safe audio-thread writer: zero locks, zero heap allocs, zero syscalls.
  // Copies dry mono DI channel-0 samples BEFORE publishing write_count with release ordering.
  // Preserves kFlagHasChart (bit 4) owned by the off-RT chart publisher.
  inline void writeTransportAndDiBlock(NovaRiffShm* shm,
                                       const float* dry_ch0,
                                       int num_samples,
                                       double ppq_position,
                                       double bpm,
                                       double ppq_loop_start,
                                       double ppq_loop_end,
                                       int64_t host_sample_pos,
                                       uint32_t audio_flags,
                                       uint32_t sample_rate,
                                       uint32_t block_size,
                                       uint32_t writer_pid) noexcept {
    if (!shm)
      return;

    float block_peak = 0.0f;
    if (dry_ch0 && num_samples > 0) {
      uint64_t w = shm->write_count.load(std::memory_order_relaxed);
      for (int i = 0; i < num_samples; ++i) {
        const float s = dry_ch0[i];
        shm->di_ring[(w + static_cast<uint64_t>(i)) & kNovaRiffRingMask] = s;
        const float a = std::fabs(s);
        if (a > block_peak)
          block_peak = a;
      }
      shm->write_count.store(w + static_cast<uint64_t>(num_samples), std::memory_order_release);
    }

    uint64_t s = shm->seq.load(std::memory_order_relaxed);
    if (s & 1u)
      ++s;
    shm->seq.store(s + 1u, std::memory_order_release); // odd = write in progress

    shm->ppq_position = ppq_position;
    shm->bpm = bpm;
    shm->ppq_loop_start = ppq_loop_start;
    shm->ppq_loop_end = ppq_loop_end;
    shm->host_sample_pos = host_sample_pos;
    shm->updated_monotonic_ns = nowMonotonicNs();

    uint32_t cur_flags = shm->flags.load(std::memory_order_relaxed);
    uint32_t next_flags = (cur_flags & ~kAudioFlagsMask) | (audio_flags & kAudioFlagsMask);
    while (next_flags != cur_flags &&
           !shm->flags.compare_exchange_weak(cur_flags, next_flags,
                                             std::memory_order_release,
                                             std::memory_order_relaxed)) {
      next_flags = (cur_flags & ~kAudioFlagsMask) | (audio_flags & kAudioFlagsMask);
    }

    shm->sample_rate.store(sample_rate, std::memory_order_relaxed);
    shm->block_size.store(block_size, std::memory_order_relaxed);
    shm->writer_pid.store(writer_pid, std::memory_order_relaxed);
    shm->input_peak_bits.store(floatToBits(block_peak), std::memory_order_relaxed);

    shm->seq.store(s + 2u, std::memory_order_release); // even = stable snapshot
  }

  // Strictly OFF-RT chart publisher (uses chart_seq seqlock + internal mutex).
  // Returns new even chart_seq on success, or 0 on failure / oversized chart.
  uint64_t publishChart(NovaRiffShm* shm,
                        const std::string& chart_json,
                        const std::string& ipc_sock_path,
                        const std::string& track_name);

  // Strictly OFF-RT metadata updater (updates ipc_sock_path / track_name without touching chart_json).
  uint64_t updateMetadata(NovaRiffShm* shm,
                          const std::string& ipc_sock_path,
                          const std::string& track_name);

} // namespace nova_riff
