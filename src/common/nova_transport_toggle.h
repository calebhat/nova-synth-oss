/* Non-blocking Bitwig Studio transport Play/Pause toggle for NOVA Synth & NOVA Synth FX.
 * Primary path: bitwig-agent NDJSON TCP (127.0.0.1:61172, protocol 0.5).
 * Fallback path: Agent Bridge for Bitwig UDP (127.0.0.1:50701, agent-bridge-for-bitwig/1).
 */

#pragma once

#include "JuceHeader.h"
#include "json/json.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#if JUCE_LINUX || JUCE_BSD
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace nova_transport {

  inline bool isTextInputComponent(Component* comp) {
    if (comp == nullptr)
      return false;
    if (auto* te = dynamic_cast<TextEditor*>(comp))
      return te->isShowing() && !te->isReadOnly();
    if (auto* te = dynamic_cast<TextEditor*>(comp->getParentComponent()))
      return te->isShowing() && !te->isReadOnly();
    return false;
  }

  inline bool isTextInputFocused(Component* origin) {
    if (isTextInputComponent(origin))
      return true;
    return isTextInputComponent(Component::getCurrentlyFocusedComponent());
  }

#if JUCE_LINUX || JUCE_BSD
  inline void setSocketTimeoutMs(int fd, int timeout_ms) {
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  }

  inline bool sendAll(int fd, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
      ssize_t n = ::send(fd, data + sent, len - sent, MSG_NOSIGNAL);
      if (n <= 0) {
        if (n < 0 && errno == EINTR)
          continue;
        return false;
      }
      sent += static_cast<size_t>(n);
    }
    return true;
  }

  inline bool recvLine(int fd, std::string& out, size_t max_bytes = 65536) {
    out.clear();
    char buf[4096];
    while (out.size() < max_bytes) {
      ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) {
        if (n < 0 && errno == EINTR)
          continue;
        return false;
      }
      const char* nl = static_cast<const char*>(std::memchr(buf, '\n', static_cast<size_t>(n)));
      if (nl != nullptr) {
        out.append(buf, static_cast<size_t>(nl - buf));
        return true;
      }
      out.append(buf, static_cast<size_t>(n));
    }
    return false;
  }

  inline int readEnvPort(const char* name, int fallback) {
    const char* raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0')
      return fallback;
    char* end = nullptr;
    long val = std::strtol(raw, &end, 10);
    if (end == raw || val < 1 || val > 65535)
      return fallback;
    return static_cast<int>(val);
  }

  inline std::string readEnvHost(const char* name, const char* fallback) {
    const char* raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0')
      return fallback;
    return std::string(raw);
  }

  inline bool fillIpv4Addr(struct sockaddr_in& addr, const std::string& host, int port) {
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) == 1)
      return true;
    return ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1;
  }

  inline std::string trimString(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
      return {};
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
  }

  inline std::string readBridgeToken() {
    if (const char* env_tok = std::getenv("AGENT_BRIDGE_FOR_BITWIG_TOKEN")) {
      std::string t = trimString(env_tok);
      if (!t.empty())
        return t;
    }
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0')
      return {};
    const std::string candidates[2] = {
      std::string(home) + "/.config/agent-bridge-for-bitwig/bridge-token",
      std::string(home) + "/.local/share/agent-bridge-for-bitwig/bridge-token"
    };
    for (const auto& path : candidates) {
      std::ifstream in(path);
      if (!in.is_open())
        continue;
      std::stringstream ss;
      ss << in.rdbuf();
      std::string t = trimString(ss.str());
      if (!t.empty())
        return t;
    }
    return {};
  }

  inline bool tryBitwigAgentTcpToggle(int timeout_ms = 220) {
    const std::string host = readEnvHost("BITWIG_AGENT_HOST", "127.0.0.1");
    const int port = readEnvPort("BITWIG_AGENT_PORT", 61172);

    struct sockaddr_in addr;
    if (!fillIpv4Addr(addr, host, port))
      return false;

    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
      return false;

    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
      ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    if (rc < 0) {
      if (errno != EINPROGRESS) {
        ::close(fd);
        return false;
      }
      struct pollfd pfd;
      pfd.fd = fd;
      pfd.events = POLLOUT;
      pfd.revents = 0;
      int pr = ::poll(&pfd, 1, timeout_ms);
      if (pr <= 0) {
        ::close(fd);
        return false;
      }
      int so_err = 0;
      socklen_t err_len = sizeof(so_err);
      if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &err_len) < 0 || so_err != 0) {
        ::close(fd);
        return false;
      }
    }

    if (flags >= 0)
      ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    int nodelay = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    setSocketTimeoutMs(fd, timeout_ms);

    const std::string get_req =
      "{\"id\":\"1\",\"method\":\"transport.get\",\"params\":{},\"timeoutMs\":200,\"protocol\":\"0.5\"}\n";
    if (!sendAll(fd, get_req.data(), get_req.size())) {
      ::close(fd);
      return false;
    }

    std::string line;
    if (!recvLine(fd, line)) {
      ::close(fd);
      return false;
    }

    nlohmann::json doc = nlohmann::json::parse(line, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || !doc.count("result") || !doc["result"].is_object()) {
      ::close(fd);
      return false;
    }
    const auto& res = doc["result"];
    bool playing = false;
    if (res.count("playing") && res["playing"].is_boolean())
      playing = res["playing"].get<bool>();

    nlohmann::json set_msg = {
      { "id", "2" },
      { "method", "transport.set" },
      { "params", { { "playing", !playing } } },
      { "timeoutMs", 200 },
      { "protocol", "0.5" }
    };
    const std::string set_req = set_msg.dump() + "\n";
    bool ok = sendAll(fd, set_req.data(), set_req.size());
    if (ok) {
      std::string ack;
      if (recvLine(fd, ack)) {
        nlohmann::json ack_doc = nlohmann::json::parse(ack, nullptr, false);
        if (!ack_doc.is_discarded() && ack_doc.is_object() && ack_doc.count("error") && !ack_doc["error"].is_null())
          ok = false;
      }
      else {
        ok = false;
      }
    }
    ::close(fd);
    return ok;
  }

  inline bool udpRequest(int fd, const struct sockaddr_in& target, uint16_t reply_port,
                         const std::string& token, const std::string& req_id,
                         const std::string& method, const nlohmann::json& params,
                         nlohmann::json& out_payload, int timeout_ms) {
    nlohmann::json pkt = {
      { "protocol", "agent-bridge-for-bitwig/1" },
      { "token", token },
      { "id", req_id },
      { "method", method },
      { "params", params },
      { "replyPort", reply_port },
      { "timeoutMs", timeout_ms }
    };
    std::string wire = pkt.dump();
    ssize_t sent = ::sendto(fd, wire.data(), wire.size(), 0,
                            reinterpret_cast<const struct sockaddr*>(&target), sizeof(target));
    if (sent != static_cast<ssize_t>(wire.size()))
      return false;

    const int64_t deadline_ms = Time::currentTimeMillis() + timeout_ms;
    char buf[65536];
    while (Time::currentTimeMillis() < deadline_ms) {
      ssize_t n = ::recvfrom(fd, buf, sizeof(buf) - 1, 0, nullptr, nullptr);
      if (n <= 0)
        return false;
      buf[n] = '\0';
      nlohmann::json doc = nlohmann::json::parse(buf, buf + n, nullptr, false);
      if (doc.is_discarded() || !doc.is_object())
        continue;
      if (doc.value("protocol", "") != "agent-bridge-for-bitwig/1")
        continue;
      if (doc.value("id", "") != req_id)
        continue;
      if (!doc.value("ok", false))
        return false;
      if (doc.count("payload") && doc["payload"].is_object())
        out_payload = doc["payload"];
      else
        out_payload = nlohmann::json::object();
      return true;
    }
    return false;
  }

  inline bool tryStudioBridgeUdpToggle(int timeout_ms = 220) {
    const std::string token = readBridgeToken();
    if (token.empty())
      return false;

    const std::string host = readEnvHost("AGENT_BRIDGE_FOR_BITWIG_HOST", "127.0.0.1");
    const int port = readEnvPort("AGENT_BRIDGE_FOR_BITWIG_PORT", 50701);

    struct sockaddr_in target;
    if (!fillIpv4Addr(target, host, port))
      return false;

    int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
      return false;

    setSocketTimeoutMs(fd, timeout_ms);
    struct sockaddr_in local_addr;
    std::memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sin_family = AF_INET;
    local_addr.sin_port = 0;
    ::inet_pton(AF_INET, "127.0.0.1", &local_addr.sin_addr);
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&local_addr), sizeof(local_addr)) < 0) {
      ::close(fd);
      return false;
    }

    socklen_t addr_len = sizeof(local_addr);
    if (::getsockname(fd, reinterpret_cast<struct sockaddr*>(&local_addr), &addr_len) < 0) {
      ::close(fd);
      return false;
    }
    const uint16_t reply_port = ntohs(local_addr.sin_port);

    nlohmann::json status_payload;
    if (!udpRequest(fd, target, reply_port, token, "nova-sp-1", "status",
                    nlohmann::json::object(), status_payload, timeout_ms)) {
      ::close(fd);
      return false;
    }

    bool playing = false;
    if (status_payload.count("transport") && status_payload["transport"].is_object()) {
      const auto& tr = status_payload["transport"];
      if (tr.count("playing") && tr["playing"].is_boolean())
        playing = tr["playing"].get<bool>();
    }

    nlohmann::json ack_payload;
    const nlohmann::json set_params = { { "playback", playing ? "stop" : "play" } };
    bool ok = udpRequest(fd, target, reply_port, token, "nova-sp-2", "transport",
                         set_params, ack_payload, timeout_ms);
    ::close(fd);
    return ok;
  }
#endif

  inline bool handleSpacebarToggle(const KeyPress& key, Component* origin) {
    if (key.getKeyCode() != KeyPress::spaceKey)
      return false;
    const ModifierKeys mods = key.getModifiers();
    if (mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown())
      return false;
    if (isTextInputFocused(origin))
      return false;

    static std::atomic<int64_t> last_toggle_ms{ 0 };
    static std::atomic<bool> in_flight{ false };
    const int64_t now_ms = Time::currentTimeMillis();
    int64_t prev_ms = last_toggle_ms.load(std::memory_order_relaxed);
    if (now_ms - prev_ms < 120)
      return true;
    if (!last_toggle_ms.compare_exchange_strong(prev_ms, now_ms, std::memory_order_relaxed))
      return true;

    bool expected = false;
    if (!in_flight.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
      return true;

    std::thread([]() {
      struct FlightGuard {
        std::atomic<bool>& flag;
        ~FlightGuard() { flag.store(false, std::memory_order_release); }
      } guard{ in_flight };

#if JUCE_LINUX || JUCE_BSD
      if (!tryBitwigAgentTcpToggle(220))
        tryStudioBridgeUdpToggle(220);
#endif
    }).detach();

    return true;
  }

} // namespace nova_transport
