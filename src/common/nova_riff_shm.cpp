/* NOVA Riff Zero-Latency Bitwig PPQ + Dry Mono DI POSIX Shared-Memory Tap (GPLv3) */

#include "nova_riff_shm.h"

#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nova_riff {

  namespace {
    std::atomic<NovaRiffShm*> gRiffShmPtr{nullptr};
    std::once_flag gInitOnce;
    std::mutex gChartPublishMutex;

    void copyFixedString(char* dst, size_t cap, const std::string& src) noexcept {
      if (!dst || cap == 0)
        return;
      const size_t n = std::min(src.size(), cap - 1);
      if (n > 0)
        std::memcpy(dst, src.data(), n);
      dst[n] = '\0';
      if (n + 1 < cap)
        std::memset(dst + n + 1, 0, cap - n - 1);
    }

    void initRiffShmOnce() {
      int fd = shm_open(kNovaRiffShmName, O_CREAT | O_RDWR, 0666);
      if (fd < 0)
        return;

      fchmod(fd, 0666);
      struct stat st;
      bool need_init = true;
      if (fstat(fd, &st) == 0 && st.st_size >= static_cast<off_t>(sizeof(NovaRiffShm)))
        need_init = false;

      // Only grow when smaller than sizeof(NovaRiffShm); never shrink an existing larger
      // v2+ SHM segment (e.g. NOVARiff.clap 1376640B with trailing audit_json) or mmap peers could SIGBUS!
      if (need_init) {
        if (ftruncate(fd, static_cast<off_t>(sizeof(NovaRiffShm))) != 0) {
          close(fd);
          return;
        }
      }

      void* mem = mmap(nullptr, sizeof(NovaRiffShm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
      close(fd);
      if (mem == MAP_FAILED || mem == nullptr)
        return;

      NovaRiffShm* shm = reinterpret_cast<NovaRiffShm*>(mem);
      if (need_init ||
          shm->magic.load(std::memory_order_acquire) != kNovaRiffMagic ||
          shm->version.load(std::memory_order_acquire) != kNovaRiffVersion) {
        std::memset(mem, 0, sizeof(NovaRiffShm));
        shm->version.store(kNovaRiffVersion, std::memory_order_relaxed);
        shm->magic.store(kNovaRiffMagic, std::memory_order_release);
      }

      gRiffShmPtr.store(shm, std::memory_order_release);
    }
  } // namespace

  NovaRiffShm* initRiffShm() {
    std::call_once(gInitOnce, initRiffShmOnce);
    return gRiffShmPtr.load(std::memory_order_acquire);
  }

  NovaRiffShm* getRiffShm() noexcept {
    return gRiffShmPtr.load(std::memory_order_acquire);
  }

  int64_t nowMonotonicNs() noexcept {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
  }

  uint64_t publishChart(NovaRiffShm* shm,
                        const std::string& chart_json,
                        const std::string& ipc_sock_path,
                        const std::string& track_name) {
    if (!shm)
      shm = initRiffShm();
    if (!shm)
      return 0;
    if (chart_json.size() >= kNovaRiffMaxChartBytes)
      return 0;

    std::lock_guard<std::mutex> guard(gChartPublishMutex);

    uint64_t s = shm->chart_seq.load(std::memory_order_relaxed);
    if (s & 1u)
      ++s;
    shm->chart_seq.store(s + 1u, std::memory_order_release); // odd = write in progress

    copyFixedString(shm->ipc_sock_path, sizeof(shm->ipc_sock_path), ipc_sock_path);
    copyFixedString(shm->track_name, sizeof(shm->track_name), track_name);
    shm->chart_reserved = 0u;

    if (!chart_json.empty()) {
      std::memcpy(shm->chart_json, chart_json.data(), chart_json.size());
      shm->chart_json[chart_json.size()] = '\0';
      shm->chart_len.store(static_cast<uint32_t>(chart_json.size()), std::memory_order_relaxed);
      shm->flags.fetch_or(kFlagHasChart, std::memory_order_release);
    }
    else {
      shm->chart_json[0] = '\0';
      shm->chart_len.store(0u, std::memory_order_relaxed);
      shm->flags.fetch_and(~kFlagHasChart, std::memory_order_release);
    }

    const uint64_t next_seq = s + 2u;
    shm->chart_seq.store(next_seq, std::memory_order_release); // even = stable
    return next_seq;
  }

  uint64_t updateMetadata(NovaRiffShm* shm,
                          const std::string& ipc_sock_path,
                          const std::string& track_name) {
    if (!shm)
      shm = initRiffShm();
    if (!shm)
      return 0;

    std::lock_guard<std::mutex> guard(gChartPublishMutex);

    uint64_t s = shm->chart_seq.load(std::memory_order_relaxed);
    if (s & 1u)
      ++s;
    shm->chart_seq.store(s + 1u, std::memory_order_release);

    copyFixedString(shm->ipc_sock_path, sizeof(shm->ipc_sock_path), ipc_sock_path);
    copyFixedString(shm->track_name, sizeof(shm->track_name), track_name);

    const uint64_t next_seq = s + 2u;
    shm->chart_seq.store(next_seq, std::memory_order_release);
    return next_seq;
  }

} // namespace nova_riff
