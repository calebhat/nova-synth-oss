/* NOVA Synth Lock-Free 128-Byte 3-Band Shared-Memory Studio Sidechain Bus (GPLv3) */

#include "nova_sidechain_bus.h"

#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nova_bus {

  namespace {
    const char* kSharedBusPath = "/dev/shm/nova-sidechain-bus";
    std::atomic<SidechainBusShm*> gSharedBusPtr{nullptr};
    std::once_flag gInitOnce;

    void initSharedBusOnce() {
      int fd = open(kSharedBusPath, O_CREAT | O_RDWR, 0666);
      if (fd < 0)
        return;

      fchmod(fd, 0666);
      struct stat st;
      bool need_init = true;
      if (fstat(fd, &st) == 0 && st.st_size >= static_cast<off_t>(sizeof(SidechainBusShm)))
        need_init = false;

      if (ftruncate(fd, sizeof(SidechainBusShm)) != 0) {
        close(fd);
        return;
      }

      void* mem = mmap(nullptr, sizeof(SidechainBusShm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
      close(fd);
      if (mem == MAP_FAILED || mem == nullptr)
        return;

      SidechainBusShm* shm = reinterpret_cast<SidechainBusShm*>(mem);
      if (need_init || shm->magic.load(std::memory_order_acquire) != kBusMagic ||
          shm->version.load(std::memory_order_acquire) != kBusVersion) {
        shm->kick_sub_env_bits.store(0u, std::memory_order_relaxed);
        shm->kick_trigger_seq.store(0u, std::memory_order_relaxed);
        shm->kick_updated_ns.store(0, std::memory_order_relaxed);
        shm->global_snapshot_slot.store(0u, std::memory_order_relaxed);
        shm->global_snapshot_seq.store(0u, std::memory_order_relaxed);
        shm->vox_lowmid_env_bits.store(0u, std::memory_order_relaxed);
        shm->vox_pres_env_bits.store(0u, std::memory_order_relaxed);
        shm->vox_air_env_bits.store(0u, std::memory_order_relaxed);
        shm->reserved1.store(0u, std::memory_order_relaxed);
        shm->vocal_updated_ns.store(0, std::memory_order_relaxed);
        shm->version.store(kBusVersion, std::memory_order_relaxed);
        shm->magic.store(kBusMagic, std::memory_order_release);
      }

      gSharedBusPtr.store(shm, std::memory_order_release);
    }
  } // namespace

  SidechainBusShm* initSharedBus() {
    std::call_once(gInitOnce, initSharedBusOnce);
    return gSharedBusPtr.load(std::memory_order_acquire);
  }

  SidechainBusShm* getSharedBus() noexcept {
    return gSharedBusPtr.load(std::memory_order_acquire);
  }

  int64_t nowMonotonicNs() noexcept {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
  }

  uint32_t broadcastGlobalSnapshot(int slot_idx) noexcept {
    SidechainBusShm* shm = getSharedBus();
    if (!shm)
      shm = initSharedBus();
    if (!shm || slot_idx < 0 || slot_idx > 2)
      return 0;
    shm->global_snapshot_slot.store(static_cast<uint32_t>(slot_idx), std::memory_order_relaxed);
    return shm->global_snapshot_seq.fetch_add(1u, std::memory_order_acq_rel) + 1u;
  }

} // namespace nova_bus
