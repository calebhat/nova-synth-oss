/* NOVA Synth Lock-Free 128-Byte 3-Band Shared-Memory Studio Sidechain Bus (GPLv3)
 *
 * 128-byte (2 cache lines, alignas(64)) lock-free struct mapped at /dev/shm/nova-sidechain-bus.
 * Zero syscalls, zero mutexes, and zero heap allocations on the audio thread!
 *
 * Cache Line 0 (64B): Header + Kick Trigger/Sub Env + Global A/B/C Snapshot Broadcast
 * Cache Line 1 (64B): 3-Band Vocal Spectrum (Low-Mid 200-800Hz, Pres 900-3800Hz, Air 4.5-10kHz)
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>

namespace nova_bus {

  static constexpr uint32_t kBusMagic = 0x4E565342u; // "NVSB"
  static constexpr uint32_t kBusVersion = 2u;
  static constexpr int64_t kStaleThresholdNs = 150000000LL; // 150 ms (prevents stale vocal/kick SHM bleed)

  struct alignas(64) SidechainBusShm {
    // --- Cache line 0: Header, Kick & Global Snapshot (64 bytes) ---
    std::atomic<uint32_t> magic;
    std::atomic<uint32_t> version;
    std::atomic<uint32_t> kick_sub_env_bits;     // float (0..1, <150 Hz kick energy)
    std::atomic<uint32_t> kick_trigger_seq;      // monotonic onset counter (<130 Hz)
    std::atomic<int64_t>  kick_updated_ns;       // CLOCK_MONOTONIC ns
    std::atomic<uint32_t> global_snapshot_seq;   // monotonic counter (Shift+Click A/B/C)
    std::atomic<uint32_t> global_snapshot_slot;  // 0='A', 1='B', 2='C'
    uint64_t              pad0[4];

    // --- Cache line 1: 3-Band Vocal Spectrum (64 bytes) ---
    std::atomic<uint32_t> vox_lowmid_env_bits;   // float (0..1, 200-800 Hz body)
    std::atomic<uint32_t> vox_pres_env_bits;     // float (0..1, 900-3800 Hz presence)
    std::atomic<uint32_t> vox_air_env_bits;      // float (0..1, 4500-10000 Hz consonants/air)
    std::atomic<uint32_t> reserved1;
    std::atomic<int64_t>  vocal_updated_ns;      // CLOCK_MONOTONIC ns
    uint64_t              pad1[5];
  };

  static_assert(sizeof(SidechainBusShm) == 128, "SidechainBusShm must be exactly 2 cache lines (128 bytes)");

  inline float bitsToFloat(uint32_t bits) noexcept {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
  }

  inline uint32_t floatToBits(float f) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(uint32_t));
    return bits;
  }

  inline float loadFloat(const std::atomic<uint32_t>& a) noexcept {
    return bitsToFloat(a.load(std::memory_order_relaxed));
  }

  inline void storeFloat(std::atomic<uint32_t>& a, float f) noexcept {
    a.store(floatToBits(f), std::memory_order_relaxed);
  }

  // Safe non-RT initialization (call in SoundEngine::init() / NovaIpcServer::start())
  SidechainBusShm* initSharedBus();

  // Lock-free, zero-syscall audio-thread accessor (returns nullptr if not yet initialized)
  SidechainBusShm* getSharedBus() noexcept;

  // Monotonic nanosecond clock (vDSO on Linux x86_64 -> zero kernel syscall)
  int64_t nowMonotonicNs() noexcept;

  // Broadcast global A/B/C snapshot switch (slot_idx: 0='A', 1='B', 2='C')
  uint32_t broadcastGlobalSnapshot(int slot_idx) noexcept;

} // namespace nova_bus
