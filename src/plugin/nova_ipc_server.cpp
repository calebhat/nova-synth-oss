/* NOVA Synth Live Bidirectional Local JSON IPC Server (GPLv3) */

#include "nova_ipc_server.h"
#if NOVA_FX_PLUGIN
#include "nova_neural_timbre.h"
#endif

#include "JuceHeader.h"
#if !HEADLESS
#include "linux_window_helper.h"
#endif
#include "load_save.h"
#include "nova_session_key.h"
#include "nova_sidechain_bus.h"
#include "nova_spectral_morph.h"
#include "nova_studio_fx.h"
#include "sample_source.h"
#include "sound_engine.h"
#include "synth_gui_interface.h"
#include "synth_parameters.h"
#include "synth_plugin.h"

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <future>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
  const char* kRegistryPath = "/tmp/nova-synth-instances.json";
  const char* kRegistryLockPath = "/tmp/nova-synth-instances.lock";
  std::atomic<int> gInstanceCounter{0};

  std::string getStateIpcDir() {
    const char* home = std::getenv("HOME");
    if (!home || !home[0])
      return "";
    return std::string(home) + "/.local/state/nova/synth-ipc";
  }

  void ensureDirRecursive(const std::string& path) {
    if (path.empty())
      return;
    std::string cur;
    size_t pos = 0;
    if (path[0] == '/') {
      cur = "/";
      pos = 1;
    }
    while (pos <= path.size()) {
      size_t next = path.find('/', pos);
      std::string part = (next == std::string::npos) ? path.substr(pos) : path.substr(pos, next - pos);
      if (!part.empty()) {
        if (cur.size() > 1 || (cur.size() == 1 && cur[0] != '/'))
          cur += "/";
        cur += part;
        mkdir(cur.c_str(), 0755);
      }
      if (next == std::string::npos)
        break;
      pos = next + 1;
    }
  }

  bool isPidAlive(int pid) {
    if (pid <= 0)
      return false;
    return (kill(pid, 0) == 0 || errno == EPERM);
  }

  std::string normalizeTrackKey(const std::string& raw) {
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start])))
      ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1])))
      --end;
    std::string out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i)
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i]))));
    return out;
  }

  bool writeAll(int fd, const std::string& data) {
    const char* ptr = data.data();
    size_t remaining = data.size();
    while (remaining > 0) {
      ssize_t n = send(fd, ptr, remaining, MSG_NOSIGNAL);
      if (n <= 0) {
        if (errno == EINTR)
          continue;
        return false;
      }
      ptr += n;
      remaining -= static_cast<size_t>(n);
    }
    return true;
  }
} // namespace

NovaIpcServer::NovaIpcServer(SynthPlugin* plugin)
    : plugin_(plugin),
      instance_index_(0),
      server_fd_(-1),
      running_(false),
      registry_dirty_(false),
      alive_flag_(std::make_shared<std::atomic<bool>>(true)),
      created_at_(static_cast<int64_t>(std::time(nullptr))),
      last_prune_ts_(0),
      last_session_key_ts_(0.0),
      last_global_snapshot_seq_(0u) {
  int idx = ++gInstanceCounter;
  instance_index_ = idx;
  int pid = static_cast<int>(getpid());
#if NOVA_FX_PLUGIN
  instance_id_ = "nova-fx-" + std::to_string(pid) + "-" + std::to_string(idx);
  socket_path_ = "/tmp/nova-synth-fx-" + std::to_string(pid) + "-" + std::to_string(idx) + ".sock";
#else
  instance_id_ = "nova-" + std::to_string(pid) + "-" + std::to_string(idx);
  socket_path_ = "/tmp/nova-synth-" + std::to_string(pid) + "-" + std::to_string(idx) + ".sock";
#endif
  nova_key::SessionContext ctx;
  if (nova_key::readSessionContext(ctx) && ctx.valid)
    last_session_key_ts_ = ctx.updated_at;
  if (nova_bus::SidechainBusShm* shm = nova_bus::initSharedBus())
    last_global_snapshot_seq_ = shm->global_snapshot_seq.load(std::memory_order_acquire);
}

NovaIpcServer::~NovaIpcServer() {
  stop();
}

void NovaIpcServer::start() {
  if (running_.exchange(true))
    return;

  unlink(socket_path_.c_str());

  server_fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
  if (server_fd_ < 0) {
    running_.store(false);
    return;
  }

  int flags = fcntl(server_fd_, F_GETFL, 0);
  if (flags >= 0)
    fcntl(server_fd_, F_SETFL, flags | O_NONBLOCK);

  struct sockaddr_un addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, socket_path_.c_str(), sizeof(addr.sun_path) - 1);

  if (bind(server_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0 ||
      listen(server_fd_, 8) < 0) {
    close(server_fd_);
    server_fd_ = -1;
    unlink(socket_path_.c_str());
    running_.store(false);
    return;
  }

  chmod(socket_path_.c_str(), 0660);
  registry_dirty_.store(true, std::memory_order_release);

  worker_thread_ = std::thread(&NovaIpcServer::serverLoop, this);
}

void NovaIpcServer::stop() {
  alive_flag_->store(false);
  if (!running_.exchange(false))
    return;

  if (worker_thread_.joinable())
    worker_thread_.join();

  if (server_fd_ >= 0) {
    close(server_fd_);
    server_fd_ = -1;
  }
  unlink(socket_path_.c_str());
  writeRegistryLocked(true);
}

void NovaIpcServer::updateRegistry() {
  if (running_.load(std::memory_order_relaxed))
    registry_dirty_.store(true, std::memory_order_release);
}

void NovaIpcServer::notifyHostParamsAsync(std::vector<std::pair<std::string, float>> updates) {
  if (updates.empty() || !plugin_)
    return;
  if (MessageManager::getInstanceWithoutCreating() == nullptr)
    return;
  auto alive = alive_flag_;
  SynthPlugin* p = plugin_;
  MessageManager::callAsync([p, alive, items = std::move(updates)]() {
    if (!alive->load() || p == nullptr)
      return;
    for (const auto& kv : items)
      p->setValueNotifyHost(kv.first, kv.second);
  });
}

bool NovaIpcServer::isTrackNameClaimedByOther(const std::string& track_name) const {
  std::string target = normalizeTrackKey(track_name);
  if (target.empty())
    return false;

#if NOVA_FX_PLUGIN
  const std::string self_type = "fx";
#else
  const std::string self_type = "synth";
#endif

  std::ifstream in(kRegistryPath);
  if (!in.good())
    return false;
  try {
    json parsed = json::parse(in);
    if (!parsed.is_object() || !parsed.count("instances") || !parsed["instances"].is_object())
      return false;
    for (auto it = parsed["instances"].begin(); it != parsed["instances"].end(); ++it) {
      if (it.key() == instance_id_)
        continue;
      const json& item = it.value();
      if (!item.is_object())
        continue;
      if (item.value("type", std::string("synth")) != self_type)
        continue;
      int pid = item.value("pid", 0);
      std::string sock = item.value("socket", "");
      if (!isPidAlive(pid) || sock.empty() || access(sock.c_str(), F_OK) != 0)
        continue;
      if (normalizeTrackKey(item.value("track", "")) == target)
        return true;
    }
  }
  catch (...) {
    return false;
  }
  return false;
}

void NovaIpcServer::writeRegistryLocked(bool remove_self) {
  int lock_fd = open(kRegistryLockPath, O_CREAT | O_RDWR, 0666);
  if (lock_fd < 0)
    return;
  flock(lock_fd, LOCK_EX);

  json root = json::object();
  root["instances"] = json::object();

  {
    std::ifstream in(kRegistryPath);
    if (in.good()) {
      try {
        json parsed = json::parse(in);
        if (parsed.is_object() && parsed.count("instances") && parsed["instances"].is_object())
          root = parsed;
      }
      catch (...) {
        root["instances"] = json::object();
      }
    }
  }

  // Prune dead PIDs or missing sockets
  json cleaned = json::object();
  for (auto it = root["instances"].begin(); it != root["instances"].end(); ++it) {
    const json& item = it.value();
    int pid = item.value("pid", 0);
    std::string sock = item.value("socket", "");
    if (it.key() == instance_id_)
      continue;
    if (isPidAlive(pid) && !sock.empty() && access(sock.c_str(), F_OK) == 0)
      cleaned[it.key()] = item;
  }

  json self_entry;
  if (!remove_self) {
    json entry = json::object();
    entry["id"] = instance_id_;
#if NOVA_FX_PLUGIN
    entry["type"] = "fx";
#else
    entry["type"] = "synth";
#endif
    entry["role"] = plugin_ ? plugin_->inferRole() : "synth";
    entry["track"] = plugin_ ? plugin_->getTrackName() : "";
    entry["track_color"] = plugin_ ? plugin_->getTrackColor() : "";
    entry["track_source"] = plugin_ ? plugin_->getTrackSource() : "";
    entry["instance_index"] = instance_index_;
    entry["ui_view"] = plugin_ ? plugin_->getUiView() : "design";
    entry["pid"] = static_cast<int>(getpid());
    entry["socket"] = socket_path_;
    entry["preset_name"] = plugin_ ? plugin_->getPresetName().toStdString() : "";
    entry["preset_style"] = plugin_ ? LoadSave::normalizeStyleName(plugin_->getStyle(), plugin_->getPresetName()).toStdString() : "";
    entry["section"] = plugin_ ? plugin_->getSection().toStdString() : "any";
    entry["sample_rate"] = plugin_ ? plugin_->SynthBase::getSampleRate() : 48000;
    entry["created_at"] = created_at_;
    entry["updated_at"] = static_cast<int64_t>(std::time(nullptr));
    if (plugin_) {
      entry["active_snapshot"] = plugin_->getActiveSnapshot();
      json slots = json::array();
      for (const auto& s : plugin_->getSnapshotSlots())
        slots.push_back(s);
      entry["snapshots"] = slots;
    }
    self_entry = entry;
    cleaned[instance_id_] = entry;
  }

  root["instances"] = cleaned;

  std::string tmp_path = std::string(kRegistryPath) + ".tmp." + std::to_string(getpid());
  {
    std::ofstream out(tmp_path, std::ios::trunc);
    if (out.good()) {
      out << root.dump(2) << "\n";
      out.flush();
    }
  }
  std::rename(tmp_path.c_str(), kRegistryPath);
  chmod(kRegistryPath, 0666);

  // Mirror per-instance state JSON into ~/.local/state/nova/synth-ipc/<id>.json (v1.6)
  std::string state_dir = getStateIpcDir();
  if (!state_dir.empty()) {
    ensureDirRecursive(state_dir);
    std::string self_path = state_dir + "/" + instance_id_ + ".json";
    if (remove_self) {
      unlink(self_path.c_str());
    }
    else {
      std::string state_tmp = self_path + ".tmp." + std::to_string(getpid());
      {
        std::ofstream sout(state_tmp, std::ios::trunc);
        if (sout.good()) {
          sout << self_entry.dump(2) << "\n";
          sout.flush();
        }
      }
      std::rename(state_tmp.c_str(), self_path.c_str());
    }
    // Prune dead-PID per-instance files in ~/.local/state/nova/synth-ipc/ at most every 10s
    const int64_t now_ts = static_cast<int64_t>(std::time(nullptr));
    if (remove_self || (now_ts - last_prune_ts_) >= 10) {
      last_prune_ts_ = now_ts;
      if (DIR* dir = opendir(state_dir.c_str())) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
          std::string fname = ent->d_name;
          if (fname.size() <= 5 || fname.substr(fname.size() - 5) != ".json")
            continue;
          if (fname == instance_id_ + ".json")
            continue;
          std::string fpath = state_dir + "/" + fname;
          bool alive = false;
          {
            std::ifstream fin(fpath);
            if (fin.good()) {
              try {
                json item = json::parse(fin);
                int pid = item.value("pid", 0);
                std::string sock = item.value("socket", "");
                alive = isPidAlive(pid) && !sock.empty() && access(sock.c_str(), F_OK) == 0;
              }
              catch (...) {
                alive = false;
              }
            }
          }
          if (!alive)
            unlink(fpath.c_str());
        }
        closedir(dir);
      }
    }
  }

  flock(lock_fd, LOCK_UN);
  close(lock_fd);
}

void NovaIpcServer::pollSessionKey() {
  if (!plugin_)
    return;
  nova_key::SessionContext ctx;
  if (!nova_key::readSessionContext(ctx) || !ctx.valid)
    return;
  if (ctx.updated_at <= last_session_key_ts_ + 1e-6)
    return;

  last_session_key_ts_ = ctx.updated_at;
  std::vector<std::string> changed_keys;
  {
    const ScopedLock lock(plugin_->getCriticalSection());
    auto& controls = plugin_->getControls();
    if (controls.count("nova_key_root")) {
      controls["nova_key_root"]->set(static_cast<vital::mono_float>(ctx.key_root));
      changed_keys.push_back("nova_key_root");
    }
    if (controls.count("nova_key_scale")) {
      controls["nova_key_scale"]->set(static_cast<vital::mono_float>(ctx.scale_id));
      changed_keys.push_back("nova_key_scale");
    }
    if (controls.count("sample_transpose_quantize")) {
      vital::mono_float qmask = static_cast<vital::mono_float>(
          nova_key::vitalTransposeQuantizeMask(ctx.key_root, ctx.scale_id));
      controls["sample_transpose_quantize"]->set(qmask);
      changed_keys.push_back("sample_transpose_quantize");
    }
  }
  plugin_->publishRealtimeInfoSnapshot();
  if (!changed_keys.empty())
    plugin_->notifyHostParametersChanged(changed_keys);

  if (MessageManager::getInstanceWithoutCreating() != nullptr) {
    auto alive = alive_flag_;
    SynthPlugin* p = plugin_;
    MessageManager::callAsync([p, alive]() {
      if (!alive->load() || p == nullptr)
        return;
      SynthGuiInterface* gui = p->getGuiInterface();
      if (gui)
        gui->updateFullGui();
    });
  }
}

void NovaIpcServer::pollGlobalSnapshot() {
  if (!plugin_)
    return;
  nova_bus::SidechainBusShm* shm = nova_bus::getSharedBus();
  if (!shm)
    return;
  uint32_t seq = shm->global_snapshot_seq.load(std::memory_order_acquire);
  if (seq == last_global_snapshot_seq_)
    return;
  last_global_snapshot_seq_ = seq;

  uint32_t slot_idx = shm->global_snapshot_slot.load(std::memory_order_relaxed);
  static const char* kSlots[3] = { "A", "B", "C" };
  if (slot_idx > 2)
    return;
  std::string slot(kSlots[slot_idx]);

  bool recalled = false;
  if (plugin_->hasSnapshot(slot) && plugin_->getActiveSnapshot() != slot)
    recalled = plugin_->recallSnapshot(slot);
  if (!recalled)
    return;

  plugin_->publishRealtimeInfoSnapshot();
  registry_dirty_.store(true, std::memory_order_release);

  if (MessageManager::getInstanceWithoutCreating() != nullptr) {
    auto alive = alive_flag_;
    SynthPlugin* p = plugin_;
    MessageManager::callAsync([p, alive]() {
      if (!alive->load() || p == nullptr)
        return;
      SynthGuiInterface* gui = p->getGuiInterface();
      if (gui) {
        gui->updateFullGui();
        gui->notifyFresh();
      }
    });
  }
}

void NovaIpcServer::serverLoop() {
  int poll_ticks = 0;
  // Write initial registry entry on the background IPC thread so Bitwig's plugin-load thread never blocks on flock.
  if (registry_dirty_.exchange(false, std::memory_order_acq_rel))
    writeRegistryLocked(false);

  while (running_.load()) {
    struct pollfd pfd;
    pfd.fd = server_fd_;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 20);
    pollGlobalSnapshot();
    if (registry_dirty_.exchange(false, std::memory_order_acq_rel))
      writeRegistryLocked(false);
    if (++poll_ticks >= 50) {
      poll_ticks = 0;
      pollSessionKey();
    }
    if (ret <= 0)
      continue;

    if (pfd.revents & POLLIN) {
      int client_fd = accept(server_fd_, nullptr, nullptr);
      if (client_fd >= 0) {
        handleClient(client_fd);
        close(client_fd);
        if (registry_dirty_.exchange(false, std::memory_order_acq_rel))
          writeRegistryLocked(false);
      }
    }
  }
}

void NovaIpcServer::handleClient(int client_fd) {
  struct timeval tv;
  tv.tv_sec = 5;
  tv.tv_usec = 0;
  setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  std::string buffer;
  buffer.reserve(4096);
  char chunk[4096];

  while (running_.load()) {
    ssize_t n = recv(client_fd, chunk, sizeof(chunk), 0);
    if (n <= 0)
      break;
    buffer.append(chunk, static_cast<size_t>(n));
    if (buffer.find('\n') != std::string::npos || buffer.size() > 16 * 1024 * 1024)
      break;
  }

  if (buffer.empty())
    return;

  size_t nl = buffer.find('\n');
  std::string line = (nl == std::string::npos) ? buffer : buffer.substr(0, nl);

  json resp;
  try {
    json req = json::parse(line);
    resp = dispatchCommand(req);
  }
  catch (const std::exception& e) {
    resp = json::object({{"ok", false}, {"error", std::string("invalid_json: ") + e.what()}});
  }

  writeAll(client_fd, resp.dump() + "\n");
}

json NovaIpcServer::dispatchCommand(const json& req) {
  std::string cmd = req.value("cmd", "");
  if (cmd == "ping") {
    json slots = json::array();
    std::string active_snap;
    if (plugin_) {
      active_snap = plugin_->getActiveSnapshot();
      for (const auto& s : plugin_->getSnapshotSlots())
        slots.push_back(s);
    }
    static const char* kModeNames[4] = { "idle", "midi", "audio", "midi+audio" };
    int dmode = std::clamp(plugin_ ? plugin_->getDetectedMode() : 0, 0, 3);
    return json::object({
      {"ok", true},
      {"id", instance_id_},
#if NOVA_FX_PLUGIN
      {"type", "fx"},
#else
      {"type", "synth"},
#endif
      {"detected_mode", kModeNames[dmode]},
      {"role", plugin_ ? plugin_->inferRole() : "synth"},
      {"track", plugin_ ? plugin_->getTrackName() : ""},
      {"track_color", plugin_ ? plugin_->getTrackColor() : ""},
      {"track_source", plugin_ ? plugin_->getTrackSource() : ""},
      {"instance_index", instance_index_},
      {"ui_view", plugin_ ? plugin_->getUiView() : "design"},
      {"preset_name", plugin_ ? plugin_->getPresetName().toStdString() : ""},
      {"pid", static_cast<int>(getpid())},
      {"socket", socket_path_},
      {"version", ProjectInfo::versionString},
      {"active_snapshot", active_snap},
      {"snapshots", slots},
      {"has_riff_chart", plugin_ ? plugin_->hasRiffChartLockFree() : false},
      {"riff_chart_bytes", plugin_ ? plugin_->getRiffChartBytesLockFree() : 0u}
    });
  }

  if (cmd == "midi_notes") {
    if (!plugin_)
      return json::object({{"ok", false}, {"error", "no_plugin"}});
    bool is_on = req.value("on", true);
    int velocity = std::clamp(req.value("velocity", is_on ? 96 : 0), 0, 127);
    int channel = std::clamp(req.value("channel", 1), 1, 16);
    uint8_t ev_type = (is_on && velocity > 0) ? 1u : 0u;
    int queued = 0;
    if (req.count("notes") && req["notes"].is_array()) {
      for (const auto& item : req["notes"]) {
        if (!item.is_number())
          continue;
        int n = std::clamp(item.get<int>(), 0, 127);
        if (plugin_->enqueueIpcMidi(ev_type, static_cast<uint8_t>(n),
                                    static_cast<uint8_t>(velocity),
                                    static_cast<uint8_t>(channel)))
          ++queued;
      }
    }
    else if (req.count("note") && req["note"].is_number()) {
      int n = std::clamp(req["note"].get<int>(), 0, 127);
      if (plugin_->enqueueIpcMidi(ev_type, static_cast<uint8_t>(n),
                                  static_cast<uint8_t>(velocity),
                                  static_cast<uint8_t>(channel)))
        ++queued;
    }
    return json::object({
      {"ok", true},
      {"queued", queued},
      {"on", ev_type == 1u},
      {"channel", channel}
    });
  }

  if (cmd == "all_notes_off" || cmd == "panic") {
    if (!plugin_)
      return json::object({{"ok", false}, {"error", "no_plugin"}});
    int channel = std::clamp(req.value("channel", 0), 0, 16);
    plugin_->enqueueIpcAllNotesOff(static_cast<uint8_t>(channel));
    bool clear_stutter = (cmd == "panic") || req.value("clear_stutter", false);
    if (clear_stutter) {
      std::vector<std::string> host_notify;
      {
        const ScopedLock lock(plugin_->getCriticalSection());
        auto& ctrl_map = plugin_->getControls();
        if (ctrl_map.count("nova_stutter_mode")) {
          plugin_->valueChanged("nova_stutter_mode", 0.0f);
          host_notify.push_back("nova_stutter_mode");
        }
        if (plugin_->getEngine())
          plugin_->getEngine()->allSoundsOff();
      }
      if (!host_notify.empty())
        plugin_->notifyHostParametersChanged(host_notify);
      plugin_->publishRealtimeInfoSnapshot();
    }
    return json::object({
      {"ok", true},
      {"all_notes_off", true},
      {"panic", clear_stutter},
      {"channel", channel}
    });
  }

  // Lock-free <0.08ms atomic get_info fast-path (ZERO CriticalSection lock!)
  if (cmd == "get_info") {
    if (!plugin_)
      return json::object({{"ok", false}, {"error", "no_plugin"}});

    const NovaRealtimeInfoSnapshot& snap = plugin_->getRealtimeInfoSnapshot();
    const int kroot = snap.key_root.load(std::memory_order_relaxed);
    const int kscale = snap.key_scale.load(std::memory_order_relaxed);
    const int dmode = std::clamp(snap.detected_mode.load(std::memory_order_relaxed), 0, 3);
    const float pitch_snap_val = snap.nova_pitch_snap.load(std::memory_order_relaxed);
    const float pitch_speed_val = snap.nova_pitch_speed.load(std::memory_order_relaxed);
    const float pitch_smooth_val = snap.nova_pitch_smooth.load(std::memory_order_relaxed);
    const float pitch_humanize_val = snap.nova_pitch_humanize.load(std::memory_order_relaxed);
    const int pitch_note_mask_val = snap.nova_pitch_note_mask.load(std::memory_order_relaxed);
    const float pitch_mix_val = snap.nova_pitch_mix.load(std::memory_order_relaxed);
    const float formant_val = snap.nova_formant_shift.load(std::memory_order_relaxed);
    const float vocal_dbl_val = snap.nova_vocal_double.load(std::memory_order_relaxed);
    const float harmony_mix_val = snap.nova_harmony_mix.load(std::memory_order_relaxed);
    const int harmony_mode_val = snap.nova_harmony_mode.load(std::memory_order_relaxed);
    const float vocoder_mix_val = snap.nova_vocoder_mix.load(std::memory_order_relaxed);
    const int vocoder_mode_val = snap.nova_vocoder_mode.load(std::memory_order_relaxed);
    const float midi_vocal_mix_val = snap.nova_midi_vocal_mix.load(std::memory_order_relaxed);
    const float midi_vocal_formant_val = snap.nova_midi_vocal_formant.load(std::memory_order_relaxed);
    const float neural_timbre_mix_val = snap.nova_neural_timbre_mix.load(std::memory_order_relaxed);
    const float neural_timbre_formant_val = snap.nova_neural_timbre_formant.load(std::memory_order_relaxed);
    const float neural_timbre_preserve_val = snap.nova_neural_timbre_preserve.load(std::memory_order_relaxed);

    json macros = json::object();
    for (int i = 0; i < vital::kNumTotalMacros; ++i) {
      macros[std::to_string(i + 1)] = json::object({
        {"name", plugin_->getMacroName(i).toStdString()},
        {"value", snap.macros[static_cast<size_t>(i)].load(std::memory_order_relaxed)}
      });
    }

    const float pump_shape_val = snap.nova_pump_shape.load(std::memory_order_relaxed);
    const int stutter_clean_val = snap.nova_stutter_clean.load(std::memory_order_relaxed);
    const int comp_stereo_link_val = snap.nova_comp_stereo_link.load(std::memory_order_relaxed);
    const float comp_sc_hpf_hz_val = snap.nova_comp_sc_hpf_hz.load(std::memory_order_relaxed);

    json producer_bus = json::object({
      {"nova_sub_mono_hz", snap.nova_sub_mono_hz.load(std::memory_order_relaxed)},
      {"nova_pocket_hpf_hz", snap.nova_pocket_hpf_hz.load(std::memory_order_relaxed)},
      {"nova_pump_depth", snap.nova_pump_depth.load(std::memory_order_relaxed)},
      {"nova_pump_rate", snap.nova_pump_rate.load(std::memory_order_relaxed)},
      {"nova_pump_shape", pump_shape_val},
      {"nova_output_trim_db", snap.nova_output_trim_db.load(std::memory_order_relaxed)}
    });

    json pitch_fx = json::object({
      {"nova_pitch_snap", pitch_snap_val},
      {"nova_pitch_speed", pitch_speed_val},
      {"nova_pitch_smooth", pitch_smooth_val},
      {"nova_pitch_humanize", pitch_humanize_val},
      {"nova_pitch_note_mask", static_cast<float>(pitch_note_mask_val)},
      {"nova_formant_shift", formant_val},
      {"nova_pitch_mix", pitch_mix_val},
      {"nova_vocal_double", vocal_dbl_val},
      {"nova_harmony_mix", harmony_mix_val},
      {"nova_harmony_mode", static_cast<float>(harmony_mode_val)},
      {"nova_vocoder_mix", vocoder_mix_val},
      {"nova_vocoder_mode", static_cast<float>(vocoder_mode_val)},
      {"nova_midi_vocal_mix", midi_vocal_mix_val},
      {"nova_midi_vocal_formant", midi_vocal_formant_val},
      {"nova_neural_timbre_mix", neural_timbre_mix_val},
      {"nova_neural_timbre_formant", neural_timbre_formant_val},
      {"nova_neural_timbre_preserve", neural_timbre_preserve_val},
      {"nova_key_root", static_cast<float>(kroot)},
      {"nova_key_scale", static_cast<float>(kscale)}
    });

    json slots = json::array();
    std::string active_snap = plugin_->getActiveSnapshot();
    for (const auto& s : plugin_->getSnapshotSlots())
      slots.push_back(s);

    json beat_flip = json::object();
    {
      auto& ctrl_ref = plugin_->getControls();
      uint16_t fmask = ctrl_ref.count("nova_flip_mask")
          ? static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(ctrl_ref["nova_flip_mask"]->value())), 0, 65535))
          : static_cast<uint16_t>(0xFFFFu);
      float frand = ctrl_ref.count("nova_flip_random") ? ctrl_ref["nova_flip_random"]->value() : 0.45f;
      auto smap = vital::NovaStudioFxProcessor::computeBeatFlipMap(fmask, frand);
      json smap_j = json::array();
      for (int s : smap) smap_j.push_back(s);
      beat_flip["enabled"] = ctrl_ref.count("nova_stutter_mode") &&
          (static_cast<int>(std::lround(ctrl_ref["nova_stutter_mode"]->value())) == vital::NovaStudioFxProcessor::kModeBeatFlip);
      beat_flip["bars"] = ctrl_ref.count("nova_flip_bars") ? static_cast<int>(std::lround(ctrl_ref["nova_flip_bars"]->value())) : 0;
      beat_flip["random"] = frand;
      beat_flip["swing"] = ctrl_ref.count("nova_flip_swing") ? ctrl_ref["nova_flip_swing"]->value() : 0.0f;
      beat_flip["choke"] = ctrl_ref.count("nova_flip_choke") ? ctrl_ref["nova_flip_choke"]->value() : 0.0f;
      beat_flip["mask"] = static_cast<int>(fmask);
      beat_flip["slice_map"] = smap_j;
    }

    static const char* kModeNames[4] = { "idle", "midi", "audio", "midi+audio" };
    return json::object({
      {"ok", true},
      {"id", instance_id_},
#if NOVA_FX_PLUGIN
      {"type", "fx"},
#else
      {"type", "synth"},
#endif
      {"detected_mode", kModeNames[dmode]},
      {"role", plugin_->inferRole()},
      {"track", plugin_->getTrackName()},
      {"track_color", plugin_->getTrackColor()},
      {"track_source", plugin_->getTrackSource()},
      {"instance_index", instance_index_},
      {"ui_view", plugin_->getUiView()},
      {"pid", static_cast<int>(getpid())},
      {"socket", socket_path_},
      {"preset_name", plugin_->getPresetName().toStdString()},
      {"sample_rate", snap.sample_rate.load(std::memory_order_relaxed)},
      {"active_voices", snap.active_voices.load(std::memory_order_relaxed)},
      {"bpm", snap.bpm.load(std::memory_order_relaxed)},
      {"key_root", kroot},
      {"key_name", nova_key::rootName(kroot)},
      {"scale", nova_key::scaleJsonName(kscale)},
      {"scale_id", kscale},
      {"nova_pitch_mix", pitch_mix_val},
      {"nova_vocoder_mix", vocoder_mix_val},
      {"nova_vocoder_mode", vocoder_mode_val},
      {"nova_midi_vocal_mix", midi_vocal_mix_val},
      {"nova_midi_vocal_formant", midi_vocal_formant_val},
      {"nova_neural_timbre_mix", neural_timbre_mix_val},
      {"nova_neural_timbre_formant", neural_timbre_formant_val},
      {"nova_neural_timbre_preserve", neural_timbre_preserve_val},
      {"nova_pump_shape", pump_shape_val},
      {"nova_stutter_clean", stutter_clean_val},
      {"nova_comp_stereo_link", comp_stereo_link_val},
      {"nova_comp_sc_hpf_hz", comp_sc_hpf_hz_val},
      {"attack_ms", snap.attack_ms.load(std::memory_order_relaxed)},
      {"decay_ms", snap.decay_ms.load(std::memory_order_relaxed)},
      {"space_ms", snap.space_ms.load(std::memory_order_relaxed)},
      {"macros", std::move(macros)},
      {"producer_bus", std::move(producer_bus)},
      {"pitch_fx", std::move(pitch_fx)},
      {"beat_flip", std::move(beat_flip)},
      {"active_snapshot", active_snap},
      {"snapshots", slots},
      {"has_riff_chart", plugin_->hasRiffChartLockFree()},
      {"riff_chart_bytes", plugin_->getRiffChartBytesLockFree()}
    });
  }

  // Execute state reads/writes directly on the IPC thread (zero blocking wait on JUCE
  // MessageManager, which can stall when multiple VST3 editors share one Linux host PID).
  // GUI repaints are scheduled asynchronously via fire-and-forget MessageManager::callAsync.
  return executeOnMessageThread(req);
}

json NovaIpcServer::executeOnMessageThread(const json& req) {
  std::string cmd = req.value("cmd", "");
  if (!plugin_)
    return json::object({{"ok", false}, {"error", "no_plugin"}});

  auto scheduleGuiRefresh = [this](bool notify_fresh) {
    if (MessageManager::getInstanceWithoutCreating() == nullptr)
      return;
    auto alive = alive_flag_;
    SynthPlugin* p = plugin_;
    MessageManager::callAsync([p, alive, notify_fresh]() {
      if (!alive->load() || p == nullptr)
        return;
      SynthGuiInterface* gui = p->getGuiInterface();
      if (gui) {
        gui->updateFullGui();
        if (notify_fresh)
          gui->notifyFresh();
      }
    });
  };

  auto& controls = plugin_->getControls();

  auto getProducerBus = [&]() {
    json bus = json::object();
    const char* keys[] = {
      "nova_sub_mono_hz", "nova_pocket_hpf_hz",
      "nova_pump_depth", "nova_pump_rate", "nova_output_trim_db"
    };
    for (const char* k : keys) {
      if (controls.count(k))
        bus[k] = controls[k]->value();
    }
    return bus;
  };

  auto getMacros = [&]() {
    json macros = json::object();
    for (int i = 0; i < vital::kNumTotalMacros; ++i) {
      std::string key = "macro_control_" + std::to_string(i + 1);
      json m = json::object();
      m["name"] = plugin_->getMacroName(i).toStdString();
      m["value"] = controls.count(key) ? controls[key]->value() : 0.0f;
      macros[std::to_string(i + 1)] = m;
    }
    return macros;
  };

  if (cmd == "close_window") {
    bool had_editor = (plugin_ && plugin_->getActiveEditor() != nullptr);
    if (had_editor && MessageManager::getInstanceWithoutCreating() != nullptr) {
      auto alive = alive_flag_;
      SynthPlugin* p = plugin_;
      MessageManager::callAsync([p, alive]() {
        if (!alive->load() || p == nullptr)
          return;
#if !HEADLESS
        if (AudioProcessorEditor* ed = p->getActiveEditor())
          nova_x11::closePluginWindow(ed);
#endif
      });
    }
    return json::object({
      {"ok", true},
      {"id", instance_id_},
      {"closed", had_editor}
    });
  }

  if (cmd == "set_flip_pads") {
    uint16_t mask = controls.count("nova_flip_mask")
        ? static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(controls["nova_flip_mask"]->value())), 0, 65535))
        : static_cast<uint16_t>(0xFFFFu);
    if (req.count("mask") && req["mask"].is_number()) {
      mask = static_cast<uint16_t>(std::clamp(req["mask"].get<int>(), 0, 65535));
    }
    else if (req.count("pads") && req["pads"].is_array()) {
      mask = 0u;
      for (const auto& item : req["pads"]) {
        if (item.is_number()) {
          int idx = item.get<int>();
          if (idx >= 0 && idx < 16)
            mask |= static_cast<uint16_t>(1u << idx);
        }
      }
    }
    if (req.count("toggle") && req["toggle"].is_number()) {
      int idx = req["toggle"].get<int>();
      if (idx >= 0 && idx < 16)
        mask ^= static_cast<uint16_t>(1u << idx);
    }
    if (controls.count("nova_flip_mask")) {
      const ScopedLock lock(plugin_->getCriticalSection());
      plugin_->valueChangedInternal("nova_flip_mask", static_cast<vital::mono_float>(mask));
    }
    if (req.value("enable", false) && controls.count("nova_stutter_mode")) {
      const ScopedLock lock(plugin_->getCriticalSection());
      plugin_->valueChangedInternal("nova_stutter_mode",
                                    static_cast<vital::mono_float>(vital::NovaStudioFxProcessor::kModeBeatFlip));
    }
    float frand = controls.count("nova_flip_random") ? controls["nova_flip_random"]->value() : 0.45f;
    auto smap = vital::NovaStudioFxProcessor::computeBeatFlipMap(mask, frand);
    json smap_j = json::array();
    for (int s : smap) smap_j.push_back(s);
    return json::object({
      {"ok", true},
      {"mask", static_cast<int>(mask)},
      {"slice_map", smap_j}
    });
  }

  if (cmd == "set_key") {
    int kroot = req.value("key_root", 0);
    if (req.count("key_name") && req["key_name"].is_string())
      kroot = nova_key::parseRootName(req["key_name"].get<std::string>());
    int kscale = req.value("scale_id", 0);
    if (req.count("scale") && req["scale"].is_string())
      kscale = nova_key::parseScaleId(req["scale"].get<std::string>());
    bool broadcast = req.value("broadcast", true);

    std::vector<std::string> changed_keys;
    {
      const ScopedLock lock(plugin_->getCriticalSection());
      if (controls.count("nova_key_root")) {
        controls["nova_key_root"]->set(static_cast<vital::mono_float>(kroot));
        changed_keys.push_back("nova_key_root");
      }
      if (controls.count("nova_key_scale")) {
        controls["nova_key_scale"]->set(static_cast<vital::mono_float>(kscale));
        changed_keys.push_back("nova_key_scale");
      }
      if (controls.count("sample_transpose_quantize")) {
        vital::mono_float qmask = static_cast<vital::mono_float>(
            nova_key::vitalTransposeQuantizeMask(kroot, kscale));
        controls["sample_transpose_quantize"]->set(qmask);
        changed_keys.push_back("sample_transpose_quantize");
      }
    }
    plugin_->publishRealtimeInfoSnapshot();
    if (!changed_keys.empty())
      plugin_->notifyHostParametersChanged(changed_keys);
    if (broadcast) {
      nova_key::writeSessionContextAtomic(kroot, kscale, "nova-synth-ipc");
      nova_key::SessionContext ctx;
      if (nova_key::readSessionContext(ctx) && ctx.valid)
        last_session_key_ts_ = ctx.updated_at;
    }
    scheduleGuiRefresh(false);
    return json::object({
      {"ok", true},
      {"key_root", kroot},
      {"key_name", nova_key::rootName(kroot)},
      {"scale", nova_key::scaleJsonName(kscale)},
      {"scale_id", kscale}
    });
  }

  if (cmd == "set_role") {
    std::string role = req.value("role", "");
    plugin_->setRole(role);
    registry_dirty_.store(false, std::memory_order_release);
    writeRegistryLocked(false);
    return json::object({
      {"ok", true},
      {"id", instance_id_},
      {"role", plugin_->inferRole()},
      {"preset_name", plugin_->getPresetName().toStdString()}
    });
  }

  if (cmd == "set_track_meta") {
    std::string track = req.value("track", req.value("track_name", ""));
    std::string color = req.value("color", req.value("track_color", ""));
    bool force = req.value("force", false);
    if (req.count("role") && req["role"].is_string())
      plugin_->setRole(req["role"].get<std::string>());
    bool host_locked = plugin_->hasHostTrackMeta() && !force;
    if (host_locked) {
      // Preserve Bitwig's authoritative VST3 track name from updateTrackProperties().
      std::string kept_name = plugin_->getTrackName();
      std::string kept_color = plugin_->getTrackColor().empty() ? color : plugin_->getTrackColor();
      plugin_->setTrackMeta(kept_name, kept_color, "host");
      track = kept_name;
    }
    else {
      plugin_->setTrackMeta(track, color, "ipc");
    }
    plugin_->publishRiffMetadata();
    registry_dirty_.store(false, std::memory_order_release);
    writeRegistryLocked(false);

    if (MessageManager::getInstanceWithoutCreating() != nullptr) {
      auto alive = alive_flag_;
      SynthPlugin* p = plugin_;
      MessageManager::callAsync([p, alive, track]() {
        if (!alive->load() || p == nullptr)
          return;
#if !HEADLESS
#if NOVA_FX_PLUGIN
        String base_title = "NOVA Synth FX";
#else
        String base_title = "NOVA Synth";
#endif
        String win_title = track.empty()
                               ? base_title
                               : (base_title + " - " + String::fromUTF8(track.c_str()));
        if (AudioProcessorEditor* ed = p->getActiveEditor()) {
          ed->setName(win_title);
          nova_x11::setWindowTitle(ed, win_title);
        }
#endif
        if (SynthGuiInterface* gui = p->getGuiInterface())
          gui->updateFullGui();
      });
    }

    return json::object({
      {"ok", true},
      {"id", instance_id_},
      {"track", plugin_->getTrackName()},
      {"track_color", plugin_->getTrackColor()},
      {"track_source", plugin_->getTrackSource()},
      {"host_locked", host_locked},
      {"role", plugin_->inferRole()}
    });
  }

  if (cmd == "ui_view") {
    std::string mode = req.value("mode", req.value("view", "design"));
    bool persist = req.value("persist", true);
    plugin_->setUiView(mode, persist);
    updateRegistry();

    if (MessageManager::getInstanceWithoutCreating() != nullptr) {
      auto alive = alive_flag_;
      SynthPlugin* p = plugin_;
      MessageManager::callAsync([p, alive]() {
        if (!alive->load() || p == nullptr)
          return;
        p->notifyUiViewChanged();
        if (SynthGuiInterface* gui = p->getGuiInterface())
          gui->updateFullGui();
      });
    }

    return json::object({
      {"ok", true},
      {"id", instance_id_},
      {"ui_view", plugin_->getUiView()}
    });
  }

  if (cmd == "get_patch") {
    json patch;
    {
      const ScopedLock lock(plugin_->getCriticalSection());
      patch = plugin_->savePatchJson();
    }
    return json::object({
      {"ok", true},
      {"id", instance_id_},
      {"role", plugin_->inferRole()},
      {"preset_name", plugin_->getPresetName().toStdString()},
      {"macros", getMacros()},
      {"producer_bus", getProducerBus()},
      {"patch", patch}
    });
  }

  if (cmd == "set_params") {
    json applied = json::array();
    json unknown = json::array();
    json prev = json::object();
    std::vector<std::pair<std::string, float>> gui_updates;
    std::vector<std::string> host_notify;
    bool meta_changed = false;

    if (req.count("params") && req["params"].is_object()) {
      for (auto it = req["params"].begin(); it != req["params"].end(); ++it) {
        const std::string name = it.key();
        if (controls.count(name) == 0) {
          unknown.push_back(name);
          continue;
        }
        prev[name] = controls[name]->value();
        float val = it.value().get<float>();
        if (vital::Parameters::isParameter(name)) {
          const vital::ValueDetails& details = vital::Parameters::getDetails(name);
          val = std::clamp(val, details.min, details.max);
        }
        plugin_->valueChanged(name, val);
        host_notify.push_back(name);
        if (req.value("hw_touch", false) && name.size() == 15 && name.compare(0, 14, "macro_control_") == 0) {
          int midx = static_cast<int>(name[14] - '1');
          if (midx >= 0 && midx < vital::kNumTotalMacros)
            plugin_->notifyHardwareMacroTouch(midx);
        }
        gui_updates.emplace_back(name, val);
        applied.push_back(name);
      }
    }
    if (req.value("notify_host", true) && !host_notify.empty())
      plugin_->notifyHostParametersChanged(host_notify);

    if (req.count("macro_names") && req["macro_names"].is_object()) {
      for (auto it = req["macro_names"].begin(); it != req["macro_names"].end(); ++it) {
        int idx = std::atoi(it.key().c_str()) - 1;
        if (idx >= 0 && idx < vital::kNumTotalMacros && it.value().is_string()) {
          plugin_->setMacroName(idx, String(it.value().get<std::string>()));
          meta_changed = true;
        }
      }
    }

    if (req.count("preset_name") && req["preset_name"].is_string()) {
      plugin_->setPresetName(String(req["preset_name"].get<std::string>()));
      meta_changed = true;
    }

    plugin_->publishRealtimeInfoSnapshot();
    if (meta_changed) {
      scheduleGuiRefresh(false);
      updateRegistry();
    }
    else if (!gui_updates.empty() && MessageManager::getInstanceWithoutCreating() != nullptr) {
      auto alive = alive_flag_;
      SynthPlugin* p = plugin_;
      MessageManager::callAsync([p, alive, updates = std::move(gui_updates)]() {
        if (!alive->load() || p == nullptr)
          return;
        SynthGuiInterface* gui = p->getGuiInterface();
        if (gui) {
          for (const auto& kv : updates)
            gui->updateGuiControl(kv.first, kv.second);
        }
      });
    }

    return json::object({
      {"ok", true},
      {"applied", applied},
      {"unknown", unknown},
      {"prev", prev},
      {"producer_bus", getProducerBus()}
    });
  }

  if (cmd == "set_modulations") {
    bool clear_first = req.value("clear", false);
    if (clear_first) {
      plugin_->pauseProcessing(true);
      plugin_->clearModulations();
      plugin_->pauseProcessing(false);
    }

    json connected = json::array();
    json skipped = json::array();
    std::vector<std::string> mod_notify;
    if (req.count("modulations") && req["modulations"].is_array()) {
      for (const json& mod : req["modulations"]) {
        std::string src = mod.value("source", "");
        std::string dst = mod.value("destination", "");
        if (src.empty() || dst.empty() ||
            plugin_->getEngine()->getModulationSource(src) == nullptr ||
            plugin_->getEngine()->getMonoModulationDestination(dst) == nullptr) {
          skipped.push_back(src + "->" + dst);
          continue;
        }

        plugin_->connectModulation(src, dst);
        int idx = plugin_->getConnectionIndex(src, dst);
        if (idx >= 0) {
          std::string prefix = "modulation_" + std::to_string(idx + 1) + "_";
          if (mod.count("amount")) {
            float amt = mod["amount"].get<float>();
            plugin_->valueChangedExternal(prefix + "amount", amt);
            mod_notify.push_back(prefix + "amount");
          }
          if (mod.count("bipolar")) {
            float bip = mod["bipolar"].get<float>();
            plugin_->valueChangedExternal(prefix + "bipolar", bip);
            mod_notify.push_back(prefix + "bipolar");
          }
          if (mod.count("power")) {
            float pwr = mod["power"].get<float>();
            plugin_->valueChangedExternal(prefix + "power", pwr);
            mod_notify.push_back(prefix + "power");
          }
          if (mod.count("stereo")) {
            float st = mod["stereo"].get<float>();
            plugin_->valueChangedExternal(prefix + "stereo", st);
            mod_notify.push_back(prefix + "stereo");
          }
          connected.push_back(src + "->" + dst);
        }
      }
    }
    if (!mod_notify.empty())
      plugin_->notifyHostParametersChanged(mod_notify);

    scheduleGuiRefresh(false);

    return json::object({{"ok", true}, {"connected", connected}, {"skipped", skipped}});
  }

  if (cmd == "set_riff_chart") {
    std::string chart_str;
    if (req.count("chart") && !req["chart"].is_null()) {
      if (req["chart"].is_string()) {
        chart_str = req["chart"].get<std::string>();
      }
      else if (req["chart"].is_object() || req["chart"].is_array()) {
        chart_str = req["chart"].dump();
      }
      else {
        return json::object({{"ok", false}, {"error", "chart_must_be_object_or_string"}});
      }
    }

    std::string err;
    bool ok = plugin_->setRiffChartJson(chart_str, &err);
    if (!ok)
      return json::object({{"ok", false}, {"error", err}});

    if (MessageManager::getInstanceWithoutCreating() != nullptr) {
      auto alive = alive_flag_;
      SynthPlugin* p = plugin_;
      MessageManager::callAsync([p, alive]() {
        if (!alive->load() || p == nullptr)
          return;
        p->markHostChartStateDirtyNow();
      });
    }

    return json::object({
      {"ok", true},
      {"has_chart", plugin_->hasRiffChartLockFree()},
      {"chart_seq", plugin_->getRiffChartSeq()},
      {"riff_chart_bytes", plugin_->getRiffChartBytesLockFree()}
    });
  }

  if (cmd == "get_riff_chart") {
    std::string raw = plugin_->getRiffChartJson();
    bool has_chart = !raw.empty();
    json chart_val = nullptr;
    if (has_chart) {
      try {
        chart_val = json::parse(raw);
      }
      catch (...) {
        chart_val = raw;
      }
    }
    return json::object({
      {"ok", true},
      {"has_chart", has_chart},
      {"chart_seq", plugin_->getRiffChartSeq()},
      {"chart", chart_val}
    });
  }

  if (cmd == "load_patch") {
    bool ok = false;
    std::string err;
    const bool clear_chart = req.value("clear_riff_chart", false);
    const std::string preserved_chart = clear_chart ? std::string() : plugin_->getRiffChartJson();

    auto applyLoadedChart = [&](const json& parsed) {
      if (parsed.count("nova_riff_chart") && !parsed["nova_riff_chart"].is_null()) {
        std::string chart_str = parsed["nova_riff_chart"].is_string()
                                    ? parsed["nova_riff_chart"].get<std::string>()
                                    : parsed["nova_riff_chart"].dump();
        plugin_->setRiffChartJson(chart_str);
      }
      else if (clear_chart) {
        plugin_->setRiffChartJson("");
      }
      else if (!preserved_chart.empty() && plugin_->getRiffChartJson().empty()) {
        plugin_->setRiffChartJson(preserved_chart);
      }
    };

    if (req.count("path") && req["path"].is_string()) {
      File f(String(req["path"].get<std::string>()));
      if (!f.existsAsFile()) {
        ok = false;
        err = "file_not_found";
      }
      else {
        try {
          json parsed = json::parse(f.loadFileAsString().toStdString(), nullptr);
          ok = plugin_->loadPatchJson(parsed);
          if (ok) {
            applyLoadedChart(parsed);
            if (plugin_->getPresetName().isEmpty())
              plugin_->setPresetName(f.getFileNameWithoutExtension());
            scheduleGuiRefresh(true);
          }
          else {
            err = "version_mismatch";
          }
        }
        catch (const std::exception& e) {
          ok = false;
          err = e.what();
        }
      }
    }
    else if (req.count("patch") && req["patch"].is_object()) {
      try {
        ok = plugin_->loadPatchJson(req["patch"]);
        if (ok) {
          applyLoadedChart(req["patch"]);
          scheduleGuiRefresh(true);
        }
        else {
          err = "version_mismatch";
        }
      }
      catch (const std::exception& e) {
        ok = false;
        err = e.what();
      }
    }
    else {
      err = "missing_path_or_patch";
    }

    updateRegistry();
    return json::object({
      {"ok", ok},
      {"error", err},
      {"role", plugin_->inferRole()},
      {"preset_name", plugin_->getPresetName().toStdString()},
      {"active_snapshot", plugin_->getActiveSnapshot()},
      {"has_riff_chart", plugin_->hasRiffChartLockFree()}
    });
  }

  if (cmd == "save_patch") {
    std::string path = req.value("path", "");
    if (path.empty())
      return json::object({{"ok", false}, {"error", "missing_path"}});

    File target{String(path)};
    File parent = target.getParentDirectory();
    if (!parent.exists())
      parent.createDirectory();

    if (req.count("preset_name") && req["preset_name"].is_string())
      plugin_->setPresetName(String(req["preset_name"].get<std::string>()));
    else if (plugin_->getPresetName().isEmpty())
      plugin_->setPresetName(target.getFileNameWithoutExtension());

    json patch;
    {
      const ScopedLock lock(plugin_->getCriticalSection());
      patch = plugin_->savePatchJson();
    }
    bool ok = target.replaceWithText(patch.dump(2));
    updateRegistry();
    return json::object({{"ok", ok}, {"path", target.getFullPathName().toStdString()}});
  }

  if (cmd == "snapshot_save") {
    std::string slot = req.value("slot", "A");
    bool ok = false;
    {
      const ScopedLock lock(plugin_->getCriticalSection());
      ok = plugin_->saveSnapshot(slot);
    }
    if (!ok)
      return json::object({{"ok", false}, {"error", "slot_must_be_A_B_or_C"}});

    scheduleGuiRefresh(false);
    updateRegistry();
    return json::object({{"ok", true}, {"slot", slot}, {"preset_name", plugin_->getPresetName().toStdString()}});
  }

  if (cmd == "snapshot_recall") {
    std::string slot = req.value("slot", "A");
    if (!plugin_->hasSnapshot(slot))
      return json::object({{"ok", false}, {"error", "snapshot_empty"}, {"slot", slot}});

    bool ok = plugin_->recallSnapshot(slot);
    plugin_->publishRealtimeInfoSnapshot();
    scheduleGuiRefresh(true);
    updateRegistry();
    return json::object({
      {"ok", ok},
      {"slot", slot},
      {"preset_name", plugin_->getPresetName().toStdString()}
    });
  }

  if (cmd == "load_sample") {
    std::string path = req.value("path", "");
    if (path.empty())
      return json::object({{"ok", false}, {"error", "missing_path"}});

    File f{String(path)};
    if (!f.existsAsFile())
      return json::object({{"ok", false}, {"error", "file_not_found: " + path}});

    vital::Sample* sample = plugin_->getSample();
    if (!sample)
      return json::object({{"ok", false}, {"error", "no_sample_module"}});

    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(f));
    if (!reader)
      return json::object({{"ok", false}, {"error", "unsupported_audio_format"}});

    static constexpr int kMaxSamples = 1764000;
    int num_samples = static_cast<int>(std::min<long long>(reader->lengthInSamples, kMaxSamples));
    AudioSampleBuffer buf(static_cast<int>(reader->numChannels), num_samples);
    reader->read(&buf, 0, num_samples, 0, true, true);
    int sr = static_cast<int>(reader->sampleRate);

    if (buf.getNumChannels() > 1)
      sample->loadSample(buf.getReadPointer(0), buf.getReadPointer(1), num_samples, sr);
    else
      sample->loadSample(buf.getReadPointer(0), num_samples, sr);
    sample->setName(f.getFileNameWithoutExtension().toStdString());
    sample->setLastBrowsedFile(f.getFullPathName().toStdString());

    int chop_mode = req.value("chop_mode", 0);
    int slice_root = req.value("root", 36);
    int slice_count = req.value("slice_count", 16);

    if (req.count("slices") && req["slices"].is_array() && !req["slices"].empty()) {
      std::vector<vital::Sample::Slice> parsed;
      for (const json& item : req["slices"]) {
        if (!item.is_object())
          continue;
        vital::Sample::Slice s;
        s.midi_note = item.value("midi", item.value("midi_note", slice_root));
        s.start_sample = item.value("start", item.value("start_sample", 0));
        s.end_sample = item.value("end", item.value("end_sample", num_samples));
        s.pitch_st = item.value("pitch_st", 0.0f);
        s.gain_db = item.value("gain_db", 0.0f);
        s.reverse = item.value("reverse", false);
        parsed.push_back(s);
      }
      sample->setSlices(parsed, slice_root);
      if (chop_mode == 0 || chop_mode == 2)
        chop_mode = 3;
    }
    else if (chop_mode == 1) {
      sample->autoSliceTransients(slice_count, slice_root);
    }
    else if (chop_mode == 2) {
      sample->autoSliceEqual(slice_count, slice_root);
    }
    else {
      sample->clearSlices();
    }

    plugin_->valueChangedExternal("sample_on", 1.0f);
    plugin_->valueChangedExternal("nova_chop_mode", static_cast<vital::mono_float>(std::clamp(chop_mode, 0, 3)));
    plugin_->notifyHostParametersChanged({"sample_on", "nova_chop_mode"});

    scheduleGuiRefresh(true);
    updateRegistry();
    return json::object({
      {"ok", true},
      {"name", sample->getName()},
      {"length", num_samples},
      {"sample_rate", sr},
      {"chop_mode", chop_mode},
      {"num_slices", static_cast<int>(sample->getSlices().size())},
      {"num_transients", static_cast<int>(sample->getTransients().size())}
    });
  }

  if (cmd == "set_slices") {
    vital::Sample* sample = plugin_->getSample();
    if (!sample)
      return json::object({{"ok", false}, {"error", "no_sample_module"}});

    int slice_root = req.value("root", 36);
    int chop_mode = req.value("chop_mode", 3);
    int max_len = sample->originalLength();
    std::vector<vital::Sample::Slice> parsed;
    if (req.count("slices") && req["slices"].is_array()) {
      for (const json& item : req["slices"]) {
        if (!item.is_object())
          continue;
        vital::Sample::Slice s;
        s.midi_note = item.value("midi", item.value("midi_note", slice_root));
        s.start_sample = item.value("start", item.value("start_sample", 0));
        s.end_sample = item.value("end", item.value("end_sample", max_len));
        s.pitch_st = item.value("pitch_st", 0.0f);
        s.gain_db = item.value("gain_db", 0.0f);
        s.reverse = item.value("reverse", false);
        parsed.push_back(s);
      }
    }
    sample->setSlices(parsed, slice_root);
    plugin_->valueChangedExternal("sample_on", 1.0f);
    plugin_->valueChangedExternal("nova_chop_mode", static_cast<vital::mono_float>(std::clamp(chop_mode, 0, 3)));
    plugin_->notifyHostParametersChanged({"sample_on", "nova_chop_mode"});

    scheduleGuiRefresh(true);
    return json::object({
      {"ok", true},
      {"chop_mode", chop_mode},
      {"num_slices", static_cast<int>(sample->getSlices().size())}
    });
  }

  if (cmd == "morph_freeze") {
    vital::SoundEngine* eng = plugin_->getEngine();
    vital::NovaSpectralMorphProcessor* morph = eng ? eng->getNovaSpectralMorph() : nullptr;
    if (!morph)
      return json::object({{"ok", false}, {"error", "no_morph_processor"}});
    morph->triggerFreezeCapture();
    if (req.value("enable", true)) {
      plugin_->valueChangedExternal("nova_morph_source", 3.0f);
      plugin_->setValueNotifyHost("nova_morph_source", 3.0f);
      if (plugin_->getControls().count("nova_morph_amount") &&
          plugin_->getControls()["nova_morph_amount"]->value() < 0.05f) {
        plugin_->valueChangedExternal("nova_morph_amount", 0.75f);
        plugin_->setValueNotifyHost("nova_morph_amount", 0.75f);
      }
    }
    scheduleGuiRefresh(false);
    return json::object({{"ok", true}, {"source", "freeze"}});
  }

  if (cmd == "load_neural_model") {
#if NOVA_FX_PLUGIN
    vital::SoundEngine* eng = plugin_->getEngine();
    vital::NovaNeuralTimbreProcessor* neural = eng ? eng->getNovaNeuralTimbre() : nullptr;
    if (!neural)
      return json::object({{"ok", false}, {"error", "no_neural_timbre_processor"}});
    std::string mpath = req.value("path", std::string(""));
    std::string err;
    if (!neural->loadModelFile(mpath, &err))
      return json::object({{"ok", false}, {"error", err}});
    if (req.count("mix") && req["mix"].is_number()) {
      float mv = std::clamp(req["mix"].get<float>(), 0.0f, 1.0f);
      plugin_->valueChangedExternal("nova_neural_timbre_mix", mv);
      plugin_->setValueNotifyHost("nova_neural_timbre_mix", mv);
    }
    auto info = neural->getModelInfo();
    return json::object({
      {"ok", true},
      {"loaded", info.loaded},
      {"path", info.path},
      {"name", info.name},
      {"num_layers", info.num_layers},
      {"input_dim", info.input_dim},
      {"output_dim", info.output_dim},
      {"has_stateful_layers", info.has_stateful_layers}
    });
#else
    return json::object({{"ok", false}, {"error", "fx_only"}});
#endif
  }

  if (cmd == "clear_neural_model") {
#if NOVA_FX_PLUGIN
    vital::SoundEngine* eng = plugin_->getEngine();
    vital::NovaNeuralTimbreProcessor* neural = eng ? eng->getNovaNeuralTimbre() : nullptr;
    if (neural)
      neural->clearModel();
    return json::object({{"ok", true}, {"loaded", false}});
#else
    return json::object({{"ok", false}, {"error", "fx_only"}});
#endif
  }

  if (cmd == "get_neural_model_status") {
#if NOVA_FX_PLUGIN
    vital::SoundEngine* eng = plugin_->getEngine();
    vital::NovaNeuralTimbreProcessor* neural = eng ? eng->getNovaNeuralTimbre() : nullptr;
    if (!neural)
      return json::object({{"ok", false}, {"loaded", false}});
    auto info = neural->getModelInfo();
    return json::object({
      {"ok", true},
      {"loaded", info.loaded},
      {"path", info.path},
      {"name", info.name},
      {"num_layers", info.num_layers},
      {"input_dim", info.input_dim},
      {"output_dim", info.output_dim},
      {"has_stateful_layers", info.has_stateful_layers}
    });
#else
    return json::object({{"ok", true}, {"loaded", false}, {"fx_only", true}});
#endif
  }

  return json::object({{"ok", false}, {"error", "unknown_cmd: " + cmd}});
}
