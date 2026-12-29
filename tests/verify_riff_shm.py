#!/usr/bin/env python3
"""Verify NOVA Riff SHM tap (/dev/shm/nova-riff-sync) & VST3 .bwproject persistence.

Checks:
  1. Exact binary layout: sizeof(NovaRiffShm) == 1311104 and all cache-line offsets.
  2. 48 kHz dry pass-through via real NOVASynthFX.vst3 with ★ NOVA Riff Pre-Amp Tap.novasynthfx
     has max_abs_diff == 0.0 (bit-transparent).
  3. SHM magic ("NVRF"), version (2), seqlock (even seq > 0), flags (TapActive|IsPlaying|IsLooping|IsRecording),
     PPQ, BPM, loop start/end, host_sample_pos, fresh monotonic timestamp, and sample-exact 4096-sample
     ringbuffer match on channel-0 dry mono DI.
  4. Full cross-process state round-trip:
       - Process A: set_track_meta -> set_riff_chart -> get_info/get_riff_chart/SHM verify
                    -> tone-swap load_patch (without nova_riff_chart) preserves chart
                    -> save VST3 IComponent::getState() blob to file
       - Clear SHM chart bytes to prove hydration comes strictly from VST3 state
       - Process B: fresh instance IComponent::setState() -> get_riff_chart & SHM chart_json byte-identical
                    + ipc_sock_path updated + oversized chart rejected + null chart clears kFlagHasChart
                    + clear_riff_chart: true clears chart on load_patch.
  5. Optional check with nova-synth-fx-headless dry pass-through (if present).
"""

import json
import math
import mmap
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
VST3_SO = Path.home() / ".vst3" / "NOVASynthFX.vst3" / "Contents" / "x86_64-linux" / "NOVASynthFX.so"
VST3_SDK = REPO_ROOT / "tools" / "nova-synth" / "third_party" / "VST_SDK" / "VST3_SDK"
COMMON_DIR = REPO_ROOT / "tools" / "nova-synth" / "src" / "common"
TAP_PRESET = REPO_ROOT / "presets" / "NOVA-User" / "08-Guitar-Bass-Tap" / "★ NOVA Riff Pre-Amp Tap.novasynthfx"
ALT_PRESET = REPO_ROOT / "presets" / "NOVA-User" / "NOVA-Synth-FX" / "quarter-pump-rack.novasynthfx"
FX_HEADLESS = Path(os.environ.get("NOVA_SYNTH_FX_HEADLESS", "nova-synth-fx-headless"))
SHM_PATH = Path("/dev/shm/nova-riff-sync")

NOVA_RIFF_MAGIC = 0x4E565246
NOVA_RIFF_VERSION = 2
NOVA_RIFF_SIZE = 1311104
RING_SAMPLES = 262144
RING_MASK = 0x3FFFF
MAX_CHART_BYTES = 262144
STALE_NS = 250_000_000

FLAG_IS_PLAYING = 1 << 0
FLAG_IS_LOOPING = 1 << 1
FLAG_IS_RECORDING = 1 << 2
FLAG_TAP_ACTIVE = 1 << 3
FLAG_HAS_CHART = 1 << 4

HOST_CPP = r"""
#include "nova_riff_shm.h"

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace Steinberg { namespace Vst {
  DEF_CLASS_IID(IComponent)
  DEF_CLASS_IID(IAudioProcessor)
  DEF_CLASS_IID(IHostApplication)
} }

class StubHost : public IHostApplication {
  public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
      if (FUnknownPrivate::iidEqual(iid, FUnknown::iid) ||
          FUnknownPrivate::iidEqual(iid, IHostApplication::iid)) {
        addRef();
        *obj = static_cast<IHostApplication*>(this);
        return kResultOk;
      }
      *obj = nullptr;
      return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API getName(String128 name) override {
      const char* s = "NovaVerifyHost";
      for (int i = 0; s[i]; ++i) name[i] = static_cast<char16>(s[i]);
      name[14] = 0;
      return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID, TUID, void** obj) override {
      *obj = nullptr;
      return kNotImplemented;
    }
};

static_assert(sizeof(nova_riff::NovaRiffShm) == 1311104, "sizeof mismatch");

class MemoryStream : public IBStream {
  public:
    MemoryStream() = default;
    explicit MemoryStream(std::vector<uint8_t> init) : data_(std::move(init)) {}
    const std::vector<uint8_t>& bytes() const { return data_; }

    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
      if (FUnknownPrivate::iidEqual(iid, FUnknown::iid) ||
          FUnknownPrivate::iidEqual(iid, IBStream::iid)) {
        addRef();
        *obj = static_cast<IBStream*>(this);
        return kResultOk;
      }
      *obj = nullptr;
      return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override {
      uint32 r = --refs_;
      if (r == 0) delete this;
      return r;
    }

    tresult PLUGIN_API read(void* buffer, int32 numBytes, int32* numBytesRead) override {
      if (pos_ < 0) pos_ = 0;
      size_t avail = (static_cast<size_t>(pos_) < data_.size()) ? (data_.size() - static_cast<size_t>(pos_)) : 0;
      size_t n = std::min<size_t>(avail, static_cast<size_t>(std::max<int32>(0, numBytes)));
      if (n > 0) std::memcpy(buffer, data_.data() + pos_, n);
      pos_ += static_cast<int64>(n);
      if (numBytesRead) *numBytesRead = static_cast<int32>(n);
      return kResultOk;
    }

    tresult PLUGIN_API write(void* buffer, int32 numBytes, int32* numBytesWritten) override {
      int32 n = std::max<int32>(0, numBytes);
      size_t end = static_cast<size_t>(pos_) + static_cast<size_t>(n);
      if (end > data_.size()) data_.resize(end);
      if (n > 0) std::memcpy(data_.data() + pos_, buffer, static_cast<size_t>(n));
      pos_ += n;
      if (numBytesWritten) *numBytesWritten = n;
      return kResultOk;
    }

    tresult PLUGIN_API seek(int64 pos, int32 mode, int64* result) override {
      int64 next = pos_;
      if (mode == kIBSeekSet) next = pos;
      else if (mode == kIBSeekCur) next += pos;
      else if (mode == kIBSeekEnd) next = static_cast<int64>(data_.size()) + pos;
      if (next < 0) return kResultFalse;
      pos_ = next;
      if (result) *result = pos_;
      return kResultOk;
    }

    tresult PLUGIN_API tell(int64* pos) override {
      if (pos) *pos = pos_;
      return kResultOk;
    }

  private:
    uint32 refs_{1};
    std::vector<uint8_t> data_;
    int64 pos_{0};
};

static std::string findOurSocket() {
  int pid = static_cast<int>(getpid());
  std::string prefix = "/tmp/nova-synth-fx-" + std::to_string(pid) + "-";
  for (int i = 1; i <= 32; ++i) {
    std::string p = prefix + std::to_string(i) + ".sock";
    if (access(p.c_str(), F_OK) == 0)
      return p;
  }
  return "";
}

static std::string sendIpc(const std::string& sock_path, const std::string& line) {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return "";
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);
  if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    close(fd);
    return "";
  }
  std::string payload = line + "\n";
  if (send(fd, payload.data(), payload.size(), MSG_NOSIGNAL) < 0) {
    close(fd);
    return "";
  }
  std::string out;
  char buf[4096];
  ssize_t n;
  while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
    out.append(buf, static_cast<size_t>(n));
    if (out.find('\n') != std::string::npos) break;
  }
  close(fd);
  return out;
}

static std::string readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static bool writeFile(const std::string& path, const std::vector<uint8_t>& data) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f.good()) return false;
  f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  return f.good();
}

static std::vector<uint8_t> readBinFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: host <so_path> <mode: dry_and_save|load_and_check> ...\n";
    return 2;
  }
  std::string so_path = argv[1];
  std::string mode = argv[2];

  if (mode == "layout") {
    std::cout << "{\"sizeof\":" << sizeof(nova_riff::NovaRiffShm)
              << ",\"magic\":" << offsetof(nova_riff::NovaRiffShm, magic)
              << ",\"flags\":" << offsetof(nova_riff::NovaRiffShm, flags)
              << ",\"chart_seq\":" << offsetof(nova_riff::NovaRiffShm, chart_seq)
              << ",\"ipc_sock_path\":" << offsetof(nova_riff::NovaRiffShm, ipc_sock_path)
              << ",\"track_name\":" << offsetof(nova_riff::NovaRiffShm, track_name)
              << ",\"di_ring\":" << offsetof(nova_riff::NovaRiffShm, di_ring)
              << ",\"chart_json\":" << offsetof(nova_riff::NovaRiffShm, chart_json)
              << "}\n";
    return 0;
  }

  void* lib = dlopen(so_path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    std::cerr << "dlopen failed: " << dlerror() << "\n";
    return 3;
  }

  using ModuleEntryFn = bool (*)(void*);
  using GetFactoryFn = IPluginFactory* (*)();
  using ModuleExitFn = bool (*)();

  auto moduleEntry = reinterpret_cast<ModuleEntryFn>(dlsym(lib, "ModuleEntry"));
  auto getFactory = reinterpret_cast<GetFactoryFn>(dlsym(lib, "GetPluginFactory"));
  auto moduleExit = reinterpret_cast<ModuleExitFn>(dlsym(lib, "ModuleExit"));
  if (!getFactory) {
    std::cerr << "GetPluginFactory missing\n";
    return 4;
  }
  if (moduleEntry) moduleEntry(lib);

  IPluginFactory* factory = getFactory();
  if (!factory) {
    std::cerr << "null factory\n";
    return 5;
  }

  PClassInfo ci{};
  bool found = false;
  for (int32 i = 0; i < factory->countClasses(); ++i) {
    if (factory->getClassInfo(i, &ci) == kResultOk && std::strcmp(ci.category, kVstAudioEffectClass) == 0) {
      found = true;
      break;
    }
  }
  if (!found) {
    std::cerr << "no kVstAudioEffectClass\n";
    return 6;
  }

  IComponent* comp = nullptr;
  if (factory->createInstance(ci.cid, IComponent::iid, reinterpret_cast<void**>(&comp)) != kResultOk || !comp) {
    std::cerr << "createInstance failed\n";
    return 7;
  }
  StubHost host;
  if (comp->initialize(&host) != kResultOk) {
    std::cerr << "initialize failed\n";
    return 8;
  }

  IAudioProcessor* proc = nullptr;
  if (comp->queryInterface(IAudioProcessor::iid, reinterpret_cast<void**>(&proc)) != kResultOk || !proc) {
    std::cerr << "IAudioProcessor query failed\n";
    return 9;
  }

  // Enable Main Bus 0 stereo input & output
  comp->activateBus(kAudio, kInput, 0, true);
  comp->activateBus(kAudio, kOutput, 0, true);

  ProcessSetup setup{};
  setup.processMode = kRealtime;
  setup.symbolicSampleSize = kSample32;
  setup.maxSamplesPerBlock = 256;
  setup.sampleRate = 48000.0;
  if (proc->setupProcessing(setup) != kResultOk) {
    std::cerr << "setupProcessing failed\n";
    return 10;
  }
  comp->setActive(true);
  proc->setProcessing(true);

  std::string sock = findOurSocket();
  if (sock.empty()) {
    std::cerr << "IPC socket not found for PID " << getpid() << "\n";
    return 11;
  }

  if (mode == "dry_and_save") {
    std::string tap_preset = argv[3];
    std::string alt_preset = argv[4];
    std::string chart_path = argv[5];
    std::string state_out = argv[6];
    std::string di_out = argv[7];

    std::string r_load = sendIpc(sock, std::string("{\"cmd\":\"load_patch\",\"path\":\"") + tap_preset + "\"}");
    if (r_load.find("\"ok\":true") == std::string::npos) {
      std::cerr << "load tap preset failed: " << r_load << "\n";
      return 12;
    }

    // Run 16 blocks of 256 samples = 4096 samples at 48 kHz
    const int block_sz = 256;
    const int num_blocks = 16;
    const int total = block_sz * num_blocks;
    std::vector<float> in_l(total), in_r(total), out_l(total), out_r(total);
    for (int i = 0; i < total; ++i) {
      double t = static_cast<double>(i) / 48000.0;
      double s_l = 0.35 * std::sin(2.0 * M_PI * 110.0 * t) + 0.18 * std::sin(2.0 * M_PI * 440.0 * t);
      double s_r = 0.25 * std::sin(2.0 * M_PI * 220.0 * t) - 0.12 * std::cos(2.0 * M_PI * 660.0 * t);
      if (i % 512 == 0) { s_l += 0.30; s_r -= 0.25; }
      in_l[i] = static_cast<float>(s_l);
      in_r[i] = static_cast<float>(s_r);
    }

    nova_riff::NovaRiffShm* rshm = nova_riff::initRiffShm();
    uint64_t w_start = rshm ? rshm->write_count.load(std::memory_order_acquire) : 0;

    double max_abs_diff = 0.0;
    const double bpm = 128.0;
    const double ppq_base = 8.25;
    double last_ppq = ppq_base;
    int64_t last_sample_pos = 0;

    for (int b = 0; b < num_blocks; ++b) {
      int off = b * block_sz;
      float* in_ptrs[2] = { in_l.data() + off, in_r.data() + off };
      float* out_ptrs[2] = { out_l.data() + off, out_r.data() + off };
      AudioBusBuffers in_bus;
      in_bus.numChannels = 2;
      in_bus.silenceFlags = 0;
      in_bus.channelBuffers32 = in_ptrs;
      AudioBusBuffers out_bus;
      out_bus.numChannels = 2;
      out_bus.silenceFlags = 0;
      out_bus.channelBuffers32 = out_ptrs;

      ProcessContext ctx{};
      ctx.state = ProcessContext::kPlaying | ProcessContext::kCycleActive |
                  ProcessContext::kRecording | ProcessContext::kTempoValid |
                  ProcessContext::kProjectTimeMusicValid | ProcessContext::kCycleValid;
      ctx.sampleRate = 48000.0;
      ctx.projectTimeSamples = 192000 + off;
      ctx.tempo = bpm;
      ctx.projectTimeMusic = ppq_base + (static_cast<double>(off) / 48000.0) * (bpm / 60.0);
      ctx.cycleStartMusic = 4.0;
      ctx.cycleEndMusic = 20.0;
      last_ppq = ctx.projectTimeMusic;
      last_sample_pos = ctx.projectTimeSamples;

      ProcessData data{};
      data.processMode = kRealtime;
      data.symbolicSampleSize = kSample32;
      data.numSamples = block_sz;
      data.numInputs = 1;
      data.numOutputs = 1;
      data.inputs = &in_bus;
      data.outputs = &out_bus;
      data.processContext = &ctx;

      if (proc->process(data) != kResultOk) {
        std::cerr << "process failed at block " << b << "\n";
        return 13;
      }

      for (int i = 0; i < block_sz; ++i) {
        double dl = std::fabs(static_cast<double>(out_l[off + i]) - static_cast<double>(in_l[off + i]));
        double dr = std::fabs(static_cast<double>(out_r[off + i]) - static_cast<double>(in_r[off + i]));
        if (dl > max_abs_diff) max_abs_diff = dl;
        if (dr > max_abs_diff) max_abs_diff = dr;
      }
    }

    // Save raw channel-0 DI float32 bytes
    std::ofstream dof(di_out, std::ios::binary | std::ios::trunc);
    dof.write(reinterpret_cast<const char*>(in_l.data()), static_cast<std::streamsize>(total * sizeof(float)));
    dof.close();

    // Set track meta & chart
    std::string r_meta = sendIpc(sock, "{\"cmd\":\"set_track_meta\",\"track\":\"Live Guitar\",\"color\":\"#22C55E\"}");
    std::string chart_json = readFile(chart_path);
    std::string r_set_chart = sendIpc(sock, std::string("{\"cmd\":\"set_riff_chart\",\"chart\":") + chart_json + "}");
    std::string r_info = sendIpc(sock, "{\"cmd\":\"get_info\"}");
    std::string r_get_chart = sendIpc(sock, "{\"cmd\":\"get_riff_chart\"}");

    // Tone-swap safety: load another preset without nova_riff_chart
    std::string r_swap = sendIpc(sock, std::string("{\"cmd\":\"load_patch\",\"path\":\"") + alt_preset + "\"}");
    std::string r_after_swap = sendIpc(sock, "{\"cmd\":\"get_riff_chart\"}");

    // Save VST3 state via IComponent::getState()
    MemoryStream* ms = new MemoryStream();
    tresult st_rc = comp->getState(ms);
    if (st_rc != kResultOk) {
      std::cerr << "getState failed\n";
      return 14;
    }
    writeFile(state_out, ms->bytes());
    size_t state_bytes = ms->bytes().size();
    ms->release();

    // Trim trailing newlines
    auto trim = [](std::string s) {
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
      return s;
    };

    std::cout << std::setprecision(17)
              << "{\"sock\":" << "\"" << sock << "\""
              << ",\"pid\":" << getpid()
              << ",\"max_abs_diff\":" << max_abs_diff
              << ",\"w_start\":" << w_start
              << ",\"total_samples\":" << total
              << ",\"last_ppq\":" << last_ppq
              << ",\"last_sample_pos\":" << last_sample_pos
              << ",\"state_bytes\":" << state_bytes
              << ",\"r_meta\":" << trim(r_meta)
              << ",\"r_set_chart\":" << trim(r_set_chart)
              << ",\"r_info\":" << trim(r_info)
              << ",\"r_get_chart\":" << trim(r_get_chart)
              << ",\"r_swap\":" << trim(r_swap)
              << ",\"r_after_swap\":" << trim(r_after_swap)
              << "}\n";
  }
  else if (mode == "hydrate_only") {
    std::string state_in = argv[3];
    auto blob = readBinFile(state_in);
    MemoryStream* ms = new MemoryStream(blob);
    tresult st_rc = comp->setState(ms);
    ms->release();
    if (st_rc != kResultOk) {
      std::cerr << "setState failed\n";
      return 16;
    }
    auto trim = [](std::string s) {
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
      return s;
    };
    std::string r_hydrated = trim(sendIpc(sock, "{\"cmd\":\"get_riff_chart\"}"));
    std::cout << "{\"sock\":\"" << sock << "\",\"r_hydrated\":" << r_hydrated << "}\n";
  }
  else if (mode == "load_and_check") {
    std::string state_in = argv[3];
    std::string alt_preset = argv[4];
    auto blob = readBinFile(state_in);
    MemoryStream* ms = new MemoryStream(blob);
    tresult st_rc = comp->setState(ms);
    ms->release();
    if (st_rc != kResultOk) {
      std::cerr << "setState failed\n";
      return 15;
    }

    auto trim = [](std::string s) {
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
      return s;
    };

    std::string r_hydrated = trim(sendIpc(sock, "{\"cmd\":\"get_riff_chart\"}"));
    std::string r_info = trim(sendIpc(sock, "{\"cmd\":\"get_info\"}"));

    // Oversized chart must fail without corrupting existing chart
    std::string huge_str(262200, 'x');
    std::string r_huge = trim(sendIpc(sock, std::string("{\"cmd\":\"set_riff_chart\",\"chart\":\"") + huge_str + "\"}"));
    std::string r_after_huge = trim(sendIpc(sock, "{\"cmd\":\"get_riff_chart\"}"));

    // Clear with clear_riff_chart: true on load_patch
    std::string r_clear_swap = trim(sendIpc(sock, std::string("{\"cmd\":\"load_patch\",\"path\":\"") + alt_preset + "\",\"clear_riff_chart\":true}"));
    std::string r_after_clear = trim(sendIpc(sock, "{\"cmd\":\"get_riff_chart\"}"));

    std::cout << "{\"sock\":\"" << sock << "\""
              << ",\"r_hydrated\":" << r_hydrated
              << ",\"r_info\":" << r_info
              << ",\"r_huge\":" << r_huge
              << ",\"r_after_huge\":" << r_after_huge
              << ",\"r_clear_swap\":" << r_clear_swap
              << ",\"r_after_clear\":" << r_after_clear
              << "}\n";
  }

  std::cout << std::flush;
  proc->setProcessing(false);
  comp->setActive(false);
  proc->release();
  comp->terminate();
  comp->release();
  // Note: NOVASynth spawns a detached warmPresetMetaCacheAsync() thread; avoid
  // dlclose() racing that detached thread at process teardown.
  _exit(0);
}
"""


def read_shm_snapshot(mm):
    # Cache Line 0 (offset 0, 64B)
    for _ in range(16):
        magic, version, seq1 = struct.unpack_from("<IIQ", mm, 0)
        if seq1 & 1:
            continue
        ppq_pos, bpm, loop_start, loop_end, host_sample_pos, updated_ns = struct.unpack_from("<ddddqq", mm, 16)
        _, _, seq2 = struct.unpack_from("<IIQ", mm, 0)
        if seq1 == seq2:
            break
    else:
        raise RuntimeError("Seqlock CL0 unstable")

    # Cache Line 1 (offset 64, 64B)
    flags, sr, block_sz, writer_pid, write_count, peak_bits = struct.unpack_from("<IIIIQI", mm, 64)
    input_peak = struct.unpack("<f", struct.pack("<I", peak_bits))[0]

    # Cache Lines 2..5 (offset 128, 256B) + chart_json (offset 1048960)
    for _ in range(16):
        cseq1, chart_len, chart_res = struct.unpack_from("<QII", mm, 128)
        if cseq1 & 1:
            continue
        sock_raw = mm[144:256].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        track_raw = mm[256:384].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        chart_bytes = mm[1048960 : 1048960 + chart_len] if chart_len <= MAX_CHART_BYTES else b""
        cseq2 = struct.unpack_from("<Q", mm, 128)[0]
        if cseq1 == cseq2:
            break
    else:
        raise RuntimeError("Seqlock chart unstable")

    return {
        "magic": magic,
        "version": version,
        "seq": seq1,
        "ppq_position": ppq_pos,
        "bpm": bpm,
        "ppq_loop_start": loop_start,
        "ppq_loop_end": loop_end,
        "host_sample_pos": host_sample_pos,
        "updated_monotonic_ns": updated_ns,
        "flags": flags,
        "sample_rate": sr,
        "block_size": block_sz,
        "writer_pid": writer_pid,
        "write_count": write_count,
        "input_peak": input_peak,
        "chart_seq": cseq1,
        "chart_len": chart_len,
        "ipc_sock_path": sock_raw,
        "track_name": track_raw,
        "chart_bytes": chart_bytes,
    }


def main():
    assert VST3_SO.is_file(), f"Missing VST3 binary: {VST3_SO}"
    assert TAP_PRESET.is_file(), f"Missing tap preset: {TAP_PRESET}"
    assert ALT_PRESET.is_file(), f"Missing alt preset: {ALT_PRESET}"

    # Backup existing SHM if present so we leave /dev/shm clean
    shm_backup = SHM_PATH.read_bytes() if SHM_PATH.exists() else None
    shm_existed = SHM_PATH.exists()

    with tempfile.TemporaryDirectory(prefix="nova_riff_shm_test_") as td:
        td_path = Path(td)
        host_src = td_path / "host.cpp"
        host_bin = td_path / "host"
        host_src.write_text(HOST_CPP, encoding="utf-8")

        compile_cmd = [
            "g++", "-std=c++17", "-O2",
            f"-I{COMMON_DIR}",
            f"-I{VST3_SDK}",
            str(host_src),
            str(COMMON_DIR / "nova_riff_shm.cpp"),
            str(VST3_SDK / "pluginterfaces" / "base" / "coreiids.cpp"),
            str(VST3_SDK / "pluginterfaces" / "base" / "funknown.cpp"),
            str(VST3_SDK / "pluginterfaces" / "base" / "ustring.cpp"),
            "-ldl", "-lrt", "-pthread",
            "-o", str(host_bin),
        ]
        subprocess.run(compile_cmd, check=True)

        # (1) Layout check
        layout = json.loads(subprocess.check_output([str(host_bin), str(VST3_SO), "layout"], text=True))
        expected_layout = {
            "sizeof": 1311104,
            "magic": 0,
            "flags": 64,
            "chart_seq": 128,
            "ipc_sock_path": 144,
            "track_name": 256,
            "di_ring": 384,
            "chart_json": 1048960,
        }
        assert layout == expected_layout, f"Layout mismatch: {layout} != {expected_layout}"
        print(f"[PASS] 1. Binary layout exact: sizeof(NovaRiffShm) == {layout['sizeof']}, offsets={layout}")

        # Test chart payload
        test_chart = {
            "version": 1,
            "title": "Verify Riff Chart",
            "key": "G",
            "scale": "major",
            "bpm": 128,
            "tuning": "EADGBE",
            "notes": [
                {"bar": 1, "beat": 0.0, "string": 0, "fret": 3, "midi": 43, "dur": 1.0},
                {"bar": 1, "beat": 1.0, "string": 1, "fret": 2, "midi": 47, "dur": 1.0},
                {"bar": 2, "beat": 0.0, "string": 2, "fret": 0, "midi": 50, "dur": 2.0},
            ],
        }
        chart_canonical = json.dumps(test_chart, separators=(",", ":"), sort_keys=True)
        chart_file = td_path / "chart.json"
        chart_file.write_text(chart_canonical, encoding="utf-8")
        state_file = td_path / "state.bin"
        di_file = td_path / "di.f32"

        try:
            # (2) & (3) Process A: 48 kHz dry pass-through + SHM transport/DI + chart save + tone-swap preserve
            res_a = json.loads(subprocess.check_output(
                [str(host_bin), str(VST3_SO), "dry_and_save",
                 str(TAP_PRESET), str(ALT_PRESET), str(chart_file), str(state_file), str(di_file)],
                text=True,
            ))

            assert res_a["max_abs_diff"] == 0.0, f"Dry pass-through NOT bit-transparent: diff={res_a['max_abs_diff']}"
            print(f"[PASS] 2. 48 kHz dry pass-through (NOVASynthFX.vst3): max_abs_diff == {res_a['max_abs_diff']:.1f}")

            with open(SHM_PATH, "r+b") as sf:
                mm = mmap.mmap(sf.fileno(), NOVA_RIFF_SIZE, access=mmap.ACCESS_READ)
                try:
                    snap = read_shm_snapshot(mm)
                    assert snap["magic"] == NOVA_RIFF_MAGIC, f"Bad magic: {hex(snap['magic'])}"
                    assert snap["version"] == NOVA_RIFF_VERSION, f"Bad version: {snap['version']}"
                    assert snap["seq"] > 0 and (snap["seq"] & 1) == 0, f"Bad seqlock seq: {snap['seq']}"
                    want_flags = FLAG_TAP_ACTIVE | FLAG_IS_PLAYING | FLAG_IS_LOOPING | FLAG_IS_RECORDING | FLAG_HAS_CHART
                    assert (snap["flags"] & want_flags) == want_flags, f"Missing flags: {bin(snap['flags'])} vs {bin(want_flags)}"
                    assert snap["sample_rate"] == 48000, f"Bad SR: {snap['sample_rate']}"
                    assert snap["block_size"] == 256, f"Bad block_size: {snap['block_size']}"
                    assert snap["writer_pid"] == res_a["pid"], f"Bad writer_pid: {snap['writer_pid']} != {res_a['pid']}"
                    assert abs(snap["bpm"] - 128.0) < 1e-9, f"Bad bpm: {snap['bpm']}"
                    assert abs(snap["ppq_loop_start"] - 4.0) < 1e-9, f"Bad loop_start: {snap['ppq_loop_start']}"
                    assert abs(snap["ppq_loop_end"] - 20.0) < 1e-9, f"Bad loop_end: {snap['ppq_loop_end']}"
                    assert abs(snap["ppq_position"] - res_a["last_ppq"]) < 1e-9, f"Bad ppq: {snap['ppq_position']} != {res_a['last_ppq']}"
                    assert snap["host_sample_pos"] == res_a["last_sample_pos"], f"Bad host_sample_pos"
                    age_ns = time.monotonic_ns() - snap["updated_monotonic_ns"]
                    assert 0 <= age_ns < STALE_NS, f"Stale timestamp age_ns={age_ns}"
                    assert snap["track_name"] == "Live Guitar", f"Bad track_name: {snap['track_name']}"
                    assert snap["ipc_sock_path"] == res_a["sock"], f"Bad sock: {snap['ipc_sock_path']} != {res_a['sock']}"

                    # Verify sample-exact ringbuffer match on all 4096 channel-0 dry DI samples
                    di_expected = struct.unpack(f"<{res_a['total_samples']}f", di_file.read_bytes())
                    w_start = res_a["w_start"]
                    assert snap["write_count"] == w_start + res_a["total_samples"], (
                        f"write_count mismatch: {snap['write_count']} != {w_start + res_a['total_samples']}"
                    )
                    mismatches = 0
                    for i, exp_val in enumerate(di_expected):
                        idx = (w_start + i) & RING_MASK
                        got_val = struct.unpack_from("<f", mm, 384 + idx * 4)[0]
                        if got_val != exp_val:
                            mismatches += 1
                    assert mismatches == 0, f"Ringbuffer sample mismatches: {mismatches}"
                    assert snap["chart_bytes"].decode("utf-8") == chart_canonical, "Process A SHM chart bytes mismatch"
                    print(
                        f"[PASS] 3. SHM verify: magic=0x{snap['magic']:08X} v={snap['version']} "
                        f"seq={snap['seq']} flags=0x{snap['flags']:X} ppq={snap['ppq_position']:.6f} "
                        f"bpm={snap['bpm']:.1f} age_ms={age_ns/1e6:.2f} di_ring_mismatches=0/4096"
                    )
                finally:
                    mm.close()

            # Check Process A IPC responses & tone-swap preservation
            assert res_a["r_set_chart"]["ok"] is True and res_a["r_set_chart"]["has_chart"] is True
            assert res_a["r_info"]["has_riff_chart"] is True
            assert res_a["r_info"]["riff_chart_bytes"] == len(chart_canonical)
            assert res_a["r_get_chart"]["chart"] == test_chart
            assert res_a["r_swap"]["ok"] is True and res_a["r_swap"]["has_riff_chart"] is True
            assert res_a["r_after_swap"]["has_chart"] is True and res_a["r_after_swap"]["chart"] == test_chart

            # Clear SHM chart region before spawning Process B to prove hydration comes ONLY from VST3 state!
            with open(SHM_PATH, "r+b") as sf:
                mm = mmap.mmap(sf.fileno(), NOVA_RIFF_SIZE, access=mmap.ACCESS_WRITE)
                try:
                    # Zero chart_len, clear kFlagHasChart, zero chart_json[0..1024]
                    cur_f = struct.unpack_from("<I", mm, 64)[0]
                    struct.pack_into("<I", mm, 64, cur_f & ~FLAG_HAS_CHART)
                    struct.pack_into("<I", mm, 136, 0)
                    mm[1048960 : 1048960 + 1024] = b"\x00" * 1024
                finally:
                    mm.close()

            # (4) Process B: fresh instance load VST3 state -> verify IPC + SHM hydration + guards
            res_b = json.loads(subprocess.check_output(
                [str(host_bin), str(VST3_SO), "load_and_check", str(state_file), str(ALT_PRESET)],
                text=True,
            ))

            assert res_b["r_hydrated"]["ok"] is True and res_b["r_hydrated"]["has_chart"] is True
            assert res_b["r_hydrated"]["chart"] == test_chart, "Hydrated IPC chart mismatch"
            assert res_b["r_info"]["has_riff_chart"] is True
            assert res_b["r_huge"]["ok"] is False, "Oversized chart should be rejected"
            assert res_b["r_after_huge"]["chart"] == test_chart, "Existing chart corrupted after oversized reject"

            # Verify SHM was hydrated by Process B! Wait: Process B cleared chart at the end via
            # clear_riff_chart: true, so verify r_after_clear cleared both IPC and SHM!
            assert res_b["r_clear_swap"]["ok"] is True and res_b["r_clear_swap"]["has_riff_chart"] is False
            assert res_b["r_after_clear"]["has_chart"] is False and res_b["r_after_clear"]["chart"] is None

            # Do one quick hydrate-only check on SHM bytes directly before clearing
            with open(SHM_PATH, "r+b") as sf:
                mm = mmap.mmap(sf.fileno(), NOVA_RIFF_SIZE, access=mmap.ACCESS_READ)
                try:
                    snap_cleared = read_shm_snapshot(mm)
                    assert (snap_cleared["flags"] & FLAG_HAS_CHART) == 0, "kFlagHasChart not cleared!"
                    assert snap_cleared["chart_len"] == 0, "chart_len not zero after clear!"
                finally:
                    mm.close()

            # Separate Process C purely to inspect hydrated SHM bytes byte-for-byte after setState()
            with open(SHM_PATH, "r+b") as sf:
                mm = mmap.mmap(sf.fileno(), NOVA_RIFF_SIZE, access=mmap.ACCESS_WRITE)
                try:
                    cur_f = struct.unpack_from("<I", mm, 64)[0]
                    struct.pack_into("<I", mm, 64, cur_f & ~FLAG_HAS_CHART)
                    struct.pack_into("<I", mm, 136, 0)
                    mm[1048960 : 1048960 + 1024] = b"\x00" * 1024
                finally:
                    mm.close()

            res_c = json.loads(subprocess.check_output(
                [str(host_bin), str(VST3_SO), "hydrate_only", str(state_file)],
                text=True,
            ))
            assert res_c["r_hydrated"]["has_chart"] is True and res_c["r_hydrated"]["chart"] == test_chart
            with open(SHM_PATH, "r+b") as sf:
                mm = mmap.mmap(sf.fileno(), NOVA_RIFF_SIZE, access=mmap.ACCESS_READ)
                try:
                    snap_c = read_shm_snapshot(mm)
                    assert (snap_c["flags"] & FLAG_HAS_CHART) == FLAG_HAS_CHART, "SHM kFlagHasChart missing after fresh setState!"
                    assert snap_c["chart_seq"] > 0 and (snap_c["chart_seq"] & 1) == 0, f"Bad chart_seq: {snap_c['chart_seq']}"
                    assert snap_c["chart_bytes"].decode("utf-8") == chart_canonical, "Fresh-process SHM chart bytes not byte-identical!"
                    assert snap_c["ipc_sock_path"] == res_c["sock"], f"SHM ipc_sock_path not updated: {snap_c['ipc_sock_path']}"
                finally:
                    mm.close()
            print(
                f"[PASS] 4. VST3 state round-trip: state={res_a['state_bytes']}B, tone-swap preserved=True, "
                f"fresh-process IPC+SHM byte-identical=True (chart_len={snap_c['chart_len']}, chart_seq={snap_c['chart_seq']}), "
                f"oversized rejected=True, clear_riff_chart=True"
            )

            # (5) Verify headless FX dry pass-through on ★ NOVA Riff Pre-Amp Tap.novasynthfx
            if FX_HEADLESS.is_file():
                in_wav = td_path / "in.wav"
                out_wav = td_path / "out.wav"
                # Copy preset to ASCII filename because headless CLI parses argv via Latin-1 String
                ascii_preset = td_path / "nova_riff_tap.novasynthfx"
                shutil.copy2(TAP_PRESET, ascii_preset)
                n_frames = 4096
                with wave.open(str(in_wav), "wb") as wf:
                    wf.setnchannels(2)
                    wf.setsampwidth(2)
                    wf.setframerate(48000)
                    frames = bytearray()
                    for i in range(n_frames):
                        t = i / 48000.0
                        l = int(round(12000 * math.sin(2 * math.pi * 110.0 * t)))
                        r = int(round(10000 * math.sin(2 * math.pi * 220.0 * t)))
                        frames += struct.pack("<hh", l, r)
                    wf.writeframes(frames)
                subprocess.run(
                    [str(FX_HEADLESS), "--patch", str(ascii_preset), "--audio-in", str(in_wav),
                     "-o", str(out_wav), "--sr", "48000", "--bpm", "128"],
                    check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                )
                with wave.open(str(in_wav), "rb") as w1, wave.open(str(out_wav), "rb") as w2:
                    d1 = [v / 32768.0 for v in struct.unpack(f"<{n_frames*2}h", w1.readframes(n_frames))]
                    raw2 = w2.readframes(w2.getnframes())
                    sw = w2.getsampwidth()
                    if sw == 3:
                        d2 = [int.from_bytes(raw2[i : i + 3], "little", signed=True) / 8388608.0 for i in range(0, len(raw2), 3)]
                    elif sw == 2:
                        d2 = [v / 32768.0 for v in struct.unpack(f"<{len(raw2)//2}h", raw2)]
                    else:
                        raise AssertionError(f"Unexpected headless WAV sample width: {sw}")
                    assert len(d1) == len(d2), f"Headless frame count mismatch: {len(d1)} != {len(d2)}"
                    max_abs_diff = max(abs(a - b) for a, b in zip(d1, d2))
                assert max_abs_diff == 0.0, f"Headless FX dry diff != 0.0: {max_abs_diff}"
                print(f"[PASS] 5. nova-synth-fx-headless dry pass-through: max_abs_diff == {max_abs_diff:.1f}")

        finally:
            if shm_existed and shm_backup is not None:
                SHM_PATH.write_bytes(shm_backup)
            elif not shm_existed and SHM_PATH.exists():
                SHM_PATH.unlink()

    print("ALL VERIFY_RIFF_SHM CHECKS PASSED")


if __name__ == "__main__":
    main()
