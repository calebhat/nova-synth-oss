/* NOVA Synth Live Bidirectional Local JSON IPC Server (GPLv3)
 *
 * Non-blocking UNIX domain stream socket per plugin instance, registered in
 * /tmp/nova-synth-instances.json (flock-protected, stale-PID pruned).
 * Dispatches state mutations safely via juce::MessageManager::callAsync so
 * Caleb's open OpenGL wavetable GUI animates live at 60fps.
 *
 * Supported JSON commands (newline-delimited JSON request -> JSON response):
 *   - ping
 *   - get_info
 *   - get_patch
 *   - set_params
 *   - set_modulations
 *   - load_patch
 *   - save_patch
 *   - snapshot_save   (slot: "A" | "B" | "C")
 *   - snapshot_recall (slot: "A" | "B" | "C")
 *   - set_role        (role: "bass" | "chords" | "lead" | "pad" | "pluck" | "vocal" | ...)
 *   - set_track_meta  (track: "Chords", color: "#8B5CF6", optional role)
 *   - ui_view         (mode: "design" | "perform", optional persist: true)
 */

#pragma once

#include "json/json.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using json = nlohmann::json;

class SynthPlugin;

class NovaIpcServer {
  public:
    explicit NovaIpcServer(SynthPlugin* plugin);
    ~NovaIpcServer();

    void start();
    void stop();
    void updateRegistry();
    bool isTrackNameClaimedByOther(const std::string& track_name) const;
    const std::string& instanceId() const { return instance_id_; }
    const std::string& socketPath() const { return socket_path_; }
    int instanceIndex() const { return instance_index_; }

  private:
    void serverLoop();
    void pollSessionKey();
    void pollGlobalSnapshot();
    void handleClient(int client_fd);
    json dispatchCommand(const json& req);
    json executeOnMessageThread(const json& req);
    void writeRegistryLocked(bool remove_self);
    void notifyHostParamsAsync(std::vector<std::pair<std::string, float>> updates);

    SynthPlugin* plugin_;
    int instance_index_;
    std::string instance_id_;
    std::string socket_path_;
    int server_fd_;
    std::atomic<bool> running_;
    std::atomic<bool> registry_dirty_;
    std::shared_ptr<std::atomic<bool>> alive_flag_;
    std::thread worker_thread_;

    std::mutex snapshot_mutex_;
    std::map<std::string, json> snapshots_;
    std::string active_snapshot_;
    int64_t created_at_;
    int64_t last_prune_ts_;
    double last_session_key_ts_;
    uint32_t last_global_snapshot_seq_;
};
