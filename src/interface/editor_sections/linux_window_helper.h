/* Dynamic X11 window control helper for Linux VST3 floating plugin windows (GPLv3).
 * Uses dlopen("libX11.so.6") so NOVASynth.so / NOVASynthFX.so add zero extra ELF deps.
 */

#pragma once

#include "JuceHeader.h"

#if JUCE_LINUX || JUCE_BSD
#include <arpa/inet.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#if JUCE_LINUX
extern "C" __attribute__((weak)) void* nova_get_juce_x11_display();
#endif

namespace nova_x11 {

  struct X11Api {
    using XWindow = unsigned long;
    using XAtom = unsigned long;

    struct XClientMessageEvent {
      int type;
      unsigned long serial;
      int send_event;
      void* display;
      XWindow window;
      XAtom message_type;
      int format;
      union {
        char b[20];
        short s[10];
        long l[5];
      } data;
    };

    union XEvent {
      int type;
      XClientMessageEvent xclient;
      long pad[24];
    };

    struct XWindowAttributes {
      int x, y;
      int width, height;
      int border_width;
      int depth;
      void* visual;
      XWindow root;
      int c_class;
      int bit_gravity;
      int win_gravity;
      int backing_store;
      unsigned long backing_planes;
      unsigned long backing_pixel;
      int save_under;
      XWindow colormap;
      int map_installed;
      int map_state;
      long all_event_masks;
      long your_event_mask;
      long do_not_propagate_mask;
      int override_redirect;
      void* screen;
    };

    void* lib = nullptr;
    void* (*XOpenDisplay)(const char*) = nullptr;
    int (*XCloseDisplay)(void*) = nullptr;
    int (*XQueryTree)(void*, XWindow, XWindow*, XWindow*, XWindow**, unsigned int*) = nullptr;
    int (*XFree)(void*) = nullptr;
    XAtom (*XInternAtom)(void*, const char*, int) = nullptr;
    int (*XGetWindowProperty)(void*, XWindow, XAtom, long, long, int, XAtom,
                              XAtom*, int*, unsigned long*, unsigned long*, unsigned char**) = nullptr;
    int (*XChangeProperty)(void*, XWindow, XAtom, XAtom, int, int, const unsigned char*, int) = nullptr;
    int (*XSendEvent)(void*, XWindow, int, long, XEvent*) = nullptr;
    int (*XUngrabPointer)(void*, unsigned long) = nullptr;
    int (*XMoveWindow)(void*, XWindow, int, int) = nullptr;
    int (*XGetWindowAttributes)(void*, XWindow, XWindowAttributes*) = nullptr;
    int (*XTranslateCoordinates)(void*, XWindow, XWindow, int, int, int*, int*, XWindow*) = nullptr;
    int (*XQueryPointer)(void*, XWindow, XWindow*, XWindow*, int*, int*, int*, int*, unsigned int*) = nullptr;
    int (*XGetInputFocus)(void*, XWindow*, int*) = nullptr;
    int (*XSetInputFocus)(void*, XWindow, int, unsigned long) = nullptr;
    using XErrorHandlerFn = int (*)(void*, void*);
    XErrorHandlerFn (*XSetErrorHandler)(XErrorHandlerFn) = nullptr;
    int (*XFlush)(void*) = nullptr;
    int (*XSync)(void*, int) = nullptr;
    bool loaded = false;

    static X11Api& get() {
      static X11Api api;
      if (!api.loaded) {
        api.loaded = true;
        api.lib = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
        if (!api.lib)
          api.lib = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL);
        if (api.lib) {
          api.XOpenDisplay = reinterpret_cast<decltype(api.XOpenDisplay)>(dlsym(api.lib, "XOpenDisplay"));
          api.XCloseDisplay = reinterpret_cast<decltype(api.XCloseDisplay)>(dlsym(api.lib, "XCloseDisplay"));
          api.XQueryTree = reinterpret_cast<decltype(api.XQueryTree)>(dlsym(api.lib, "XQueryTree"));
          api.XFree = reinterpret_cast<decltype(api.XFree)>(dlsym(api.lib, "XFree"));
          api.XInternAtom = reinterpret_cast<decltype(api.XInternAtom)>(dlsym(api.lib, "XInternAtom"));
          api.XGetWindowProperty = reinterpret_cast<decltype(api.XGetWindowProperty)>(dlsym(api.lib, "XGetWindowProperty"));
          api.XChangeProperty = reinterpret_cast<decltype(api.XChangeProperty)>(dlsym(api.lib, "XChangeProperty"));
          api.XSendEvent = reinterpret_cast<decltype(api.XSendEvent)>(dlsym(api.lib, "XSendEvent"));
          api.XUngrabPointer = reinterpret_cast<decltype(api.XUngrabPointer)>(dlsym(api.lib, "XUngrabPointer"));
          api.XMoveWindow = reinterpret_cast<decltype(api.XMoveWindow)>(dlsym(api.lib, "XMoveWindow"));
          api.XGetWindowAttributes = reinterpret_cast<decltype(api.XGetWindowAttributes)>(dlsym(api.lib, "XGetWindowAttributes"));
          api.XTranslateCoordinates = reinterpret_cast<decltype(api.XTranslateCoordinates)>(dlsym(api.lib, "XTranslateCoordinates"));
          api.XQueryPointer = reinterpret_cast<decltype(api.XQueryPointer)>(dlsym(api.lib, "XQueryPointer"));
          api.XGetInputFocus = reinterpret_cast<decltype(api.XGetInputFocus)>(dlsym(api.lib, "XGetInputFocus"));
          api.XSetInputFocus = reinterpret_cast<decltype(api.XSetInputFocus)>(dlsym(api.lib, "XSetInputFocus"));
          api.XSetErrorHandler = reinterpret_cast<decltype(api.XSetErrorHandler)>(dlsym(api.lib, "XSetErrorHandler"));
          api.XFlush = reinterpret_cast<decltype(api.XFlush)>(dlsym(api.lib, "XFlush"));
          api.XSync = reinterpret_cast<decltype(api.XSync)>(dlsym(api.lib, "XSync"));
        }
      }
      return api;
    }

    bool ready() const {
      return XOpenDisplay && XCloseDisplay && XQueryTree && XFree && XInternAtom &&
             XSendEvent && XMoveWindow && XGetWindowAttributes && XQueryPointer && XFlush;
    }
  };

  inline bool hasAtomProperty(X11Api& api, void* dpy, X11Api::XWindow win, X11Api::XAtom prop) {
    if (!api.XGetWindowProperty || prop == 0)
      return false;
    X11Api::XAtom actual_type = 0;
    int actual_fmt = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char* data = nullptr;
    int rc = api.XGetWindowProperty(dpy, win, prop, 0, 1, 0, 0 /*AnyPropertyType*/,
                                    &actual_type, &actual_fmt, &nitems, &bytes_after, &data);
    if (data)
      api.XFree(data);
    return (rc == 0 && actual_type != 0);
  }

  struct HostWindows {
    X11Api::XWindow root = 0;
    X11Api::XWindow client = 0;
    X11Api::XWindow top_frame = 0;
  };

  inline HostWindows findHostWindows(X11Api& api, void* dpy, Component* comp) {
    HostWindows out;
    if (!comp)
      return out;
    ComponentPeer* peer = comp->getPeer();
    if (!peer)
      return out;
    X11Api::XWindow cur = static_cast<X11Api::XWindow>(reinterpret_cast<uintptr_t>(peer->getNativeHandle()));
    if (!cur)
      return out;

    X11Api::XAtom wm_protocols = api.XInternAtom(dpy, "WM_PROTOCOLS", 0);
    X11Api::XAtom wm_state = api.XInternAtom(dpy, "WM_STATE", 0);
    out.client = cur;
    out.top_frame = cur;

    for (int depth = 0; depth < 16 && cur != 0; ++depth) {
      X11Api::XWindow root = 0;
      X11Api::XWindow parent = 0;
      X11Api::XWindow* children = nullptr;
      unsigned int nchildren = 0;
      int ok = api.XQueryTree(dpy, cur, &root, &parent, &children, &nchildren);
      if (children)
        api.XFree(children);
      if (!ok)
        break;
      out.root = root;
      if (hasAtomProperty(api, dpy, cur, wm_state) || hasAtomProperty(api, dpy, cur, wm_protocols))
        out.client = cur;
      if (parent == 0 || parent == root) {
        out.top_frame = cur;
        break;
      }
      cur = parent;
      out.top_frame = cur;
    }
    return out;
  }

  inline void notifyDaemonClosePluginXid(unsigned long xid) {
    if (xid == 0)
      return;
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
      return;
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 80000; // 80ms hard cap so GUI thread never blocks
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(58520);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr)) == 0) {
      char body[64];
      int blen = std::snprintf(body, sizeof(body), "{\"xid\":%lu}", xid);
      if (blen > 0 && blen < static_cast<int>(sizeof(body))) {
        char req[256];
        int rlen = std::snprintf(
            req, sizeof(req),
            "POST /api/tools/close-plugins HTTP/1.1\r\n"
            "Host: 127.0.0.1:58520\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: %d\r\n"
            "Connection: close\r\n\r\n%s",
            blen, body);
        if (rlen > 0 && rlen < static_cast<int>(sizeof(req)))
          ::send(fd, req, static_cast<size_t>(rlen), MSG_NOSIGNAL);
      }
    }
    ::close(fd);
  }

  inline bool swayKillWindowByXid(unsigned long xid) {
    if (xid == 0)
      return false;
    const char* sock_path = std::getenv("SWAYSOCK");
    if (!sock_path || !sock_path[0])
      return false;
    size_t path_len = std::strlen(sock_path);
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    if (path_len >= sizeof(addr.sun_path))
      return false;
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
      return false;
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 80000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sock_path, path_len + 1);
    bool ok = false;
    if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr)) == 0) {
      char cmd[64];
      int len = std::snprintf(cmd, sizeof(cmd), "[id=%lu] kill", xid);
      if (len > 0 && len < static_cast<int>(sizeof(cmd))) {
        uint8_t header[14];
        std::memcpy(header, "i3-ipc", 6);
        uint32_t plen = static_cast<uint32_t>(len);
        uint32_t ptype = 0U; // IPC_COMMAND
        std::memcpy(header + 6, &plen, 4);
        std::memcpy(header + 10, &ptype, 4);
        ::send(fd, header, sizeof(header), MSG_NOSIGNAL);
        ::send(fd, cmd, static_cast<size_t>(len), MSG_NOSIGNAL);
        ok = true;
      }
    }
    ::close(fd);
    return ok;
  }

  inline void* getJuceOrOpenDisplay(X11Api& api, bool& must_close);

  inline bool closePluginWindow(Component* comp) {
    X11Api& api = X11Api::get();
    if (!api.ready() || !comp)
      return false;
    bool must_close = false;
    void* dpy = getJuceOrOpenDisplay(api, must_close);
    if (!dpy)
      return false;
    HostWindows hw = findHostWindows(api, dpy, comp);
    bool sent = false;
    X11Api::XWindow target = hw.top_frame ? hw.top_frame : hw.client;
    if (target) {
      // 1. Ask NOVA daemon to cleanly toggle Bitwig's own windowOpen=False for this exact XID!
      notifyDaemonClosePluginXid(target);
      // 2. Ask Sway compositor directly to close this exact floating window
      if (swayKillWindowByXid(target))
        sent = true;
    }
    if (hw.client && hw.root) {
      X11Api::XAtom wm_protocols = api.XInternAtom(dpy, "WM_PROTOCOLS", 0);
      X11Api::XAtom wm_delete = api.XInternAtom(dpy, "WM_DELETE_WINDOW", 0);
      if (wm_protocols && wm_delete) {
        X11Api::XEvent ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.xclient.type = 33; // ClientMessage
        ev.xclient.send_event = 1;
        ev.xclient.display = dpy;
        ev.xclient.window = hw.client;
        ev.xclient.message_type = wm_protocols;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = static_cast<long>(wm_delete);
        ev.xclient.data.l[1] = 0L; // CurrentTime
        api.XSendEvent(dpy, hw.client, 0, 0L, &ev);
        sent = true;
      }

      X11Api::XAtom net_close = api.XInternAtom(dpy, "_NET_CLOSE_WINDOW", 0);
      if (net_close) {
        X11Api::XEvent ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.xclient.type = 33; // ClientMessage
        ev.xclient.send_event = 1;
        ev.xclient.display = dpy;
        ev.xclient.window = hw.client;
        ev.xclient.message_type = net_close;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = 0L; // CurrentTime
        ev.xclient.data.l[1] = 1L; // Source indication: application
        constexpr long kRootMask = (1L << 20) | (1L << 19); // SubstructureRedirectMask | SubstructureNotifyMask
        api.XSendEvent(dpy, hw.root, 0, kRootMask, &ev);
        sent = true;
      }
      if (api.XSync)
        api.XSync(dpy, 0);
      else
        api.XFlush(dpy);
    }
    if (must_close)
      api.XCloseDisplay(dpy);
    return sent;
  }

  inline void* getJuceOrOpenDisplay(X11Api& api, bool& must_close) {
    // Always use a private X11 connection (never borrow JUCE's live GLX Display*!)
    // so synchronous XQueryTree / XSync calls can NEVER race or deadlock JUCE's OpenGL render thread
    // when multiple NOVASynth / NOVASynthFX editors share one BitwigPluginHost PID.
    void* dpy = api.XOpenDisplay(nullptr);
    must_close = (dpy != nullptr);
    return dpy;
  }

  inline int openSwaySocket() {
    const char* sock_path = std::getenv("SWAYSOCK");
    if (!sock_path || !sock_path[0])
      return -1;
    size_t path_len = std::strlen(sock_path);
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    if (path_len >= sizeof(addr.sun_path))
      return -1;
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
      return -1;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sock_path, path_len + 1);
    if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr)) != 0) {
      ::close(fd);
      return -1;
    }
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
      ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
  }

  inline bool swayReadExact(int fd, void* dst, size_t n) {
    char* p = static_cast<char*>(dst);
    size_t got = 0;
    while (got < n) {
      ssize_t r = ::recv(fd, p + got, n - got, 0);
      if (r <= 0)
        return false;
      got += static_cast<size_t>(r);
    }
    return true;
  }

  inline bool parseJsonIntAfter(const std::string& s, size_t start, size_t limit, const char* key, int& out) {
    size_t pos = s.find(key, start);
    if (pos == std::string::npos || pos >= limit)
      return false;
    pos += std::strlen(key);
    while (pos < limit && (s[pos] == ' ' || s[pos] == ':' || s[pos] == '\t'))
      ++pos;
    if (pos >= limit)
      return false;
    char* endp = nullptr;
    long v = std::strtol(s.c_str() + pos, &endp, 10);
    if (endp == s.c_str() + pos)
      return false;
    out = static_cast<int>(v);
    return true;
  }

  inline bool parseJsonU64After(const std::string& s, size_t start, size_t limit, const char* key, uint64_t& out) {
    size_t pos = s.find(key, start);
    if (pos == std::string::npos || pos >= limit)
      return false;
    pos += std::strlen(key);
    while (pos < limit && (s[pos] == ' ' || s[pos] == ':' || s[pos] == '\t'))
      ++pos;
    if (pos >= limit)
      return false;
    char* endp = nullptr;
    unsigned long long v = std::strtoull(s.c_str() + pos, &endp, 10);
    if (endp == s.c_str() + pos)
      return false;
    out = static_cast<uint64_t>(v);
    return true;
  }

  inline bool querySwayWindowRect(int fd, unsigned long xid, uint64_t& con_id,
                                  int& rx, int& ry, int& rw, int& rh, int& out_w, int& out_h) {
    con_id = 0;
    out_w = 2456;
    out_h = 1416;
    if (fd < 0 || xid == 0)
      return false;

    int saved_flags = ::fcntl(fd, F_GETFL, 0);
    if (saved_flags >= 0)
      ::fcntl(fd, F_SETFL, saved_flags & ~O_NONBLOCK);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 80000; // 80ms cap so UI thread never stalls
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint8_t req[14];
    std::memcpy(req, "i3-ipc", 6);
    uint32_t plen = 0U;
    uint32_t ptype = 4U; // IPC_GET_TREE
    std::memcpy(req + 6, &plen, 4);
    std::memcpy(req + 10, &ptype, 4);

    bool found = false;
    if (::send(fd, req, sizeof(req), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(req))) {
      uint8_t hdr[14];
      if (swayReadExact(fd, hdr, sizeof(hdr)) && std::memcmp(hdr, "i3-ipc", 6) == 0) {
        uint32_t rlen = 0;
        std::memcpy(&rlen, hdr + 6, 4);
        if (rlen > 0 && rlen <= (2U << 20)) {
          std::string body(rlen, '\0');
          if (swayReadExact(fd, &body[0], rlen)) {
            size_t cm = body.find("\"current_mode\"");
            if (cm != std::string::npos) {
              size_t cm_end = std::min(body.size(), cm + 160);
              int mw = 0, mh = 0;
              if (parseJsonIntAfter(body, cm, cm_end, "\"width\"", mw) &&
                  parseJsonIntAfter(body, cm, cm_end, "\"height\"", mh) &&
                  mw >= 640 && mh >= 480) {
                out_w = mw;
                out_h = mh;
              }
            }

            char needle1[48], needle2[48];
            std::snprintf(needle1, sizeof(needle1), "\"window\": %lu", xid);
            std::snprintf(needle2, sizeof(needle2), "\"window\":%lu", xid);
            size_t pos = body.find(needle1);
            if (pos == std::string::npos)
              pos = body.find(needle2);
            if (pos != std::string::npos) {
              // Find enclosing container object '{'
              int depth = 0;
              size_t obj_start = pos;
              while (obj_start > 0) {
                char c = body[obj_start];
                if (c == '}') ++depth;
                else if (c == '{') {
                  if (depth == 0) break;
                  --depth;
                }
                --obj_start;
              }
              size_t search_end = std::min(body.size(), obj_start + 2048);
              parseJsonU64After(body, obj_start, std::min(search_end, obj_start + 128), "\"id\"", con_id);
              size_t rpos = body.find("\"rect\"", obj_start);
              if (rpos != std::string::npos && rpos < search_end) {
                size_t rend = std::min(body.size(), rpos + 160);
                int tx = 0, ty = 0, tw = 0, th = 0;
                if (parseJsonIntAfter(body, rpos, rend, "\"x\"", tx) &&
                    parseJsonIntAfter(body, rpos, rend, "\"y\"", ty) &&
                    parseJsonIntAfter(body, rpos, rend, "\"width\"", tw) &&
                    parseJsonIntAfter(body, rpos, rend, "\"height\"", th)) {
                  int deco_h = 0;
                  size_t dpos = body.find("\"deco_rect\"", obj_start);
                  if (dpos != std::string::npos && dpos < search_end) {
                    int dh = 0;
                    if (parseJsonIntAfter(body, dpos, std::min(body.size(), dpos + 160), "\"height\"", dh) && dh > 0 && dh < 120)
                      deco_h = dh;
                  }
                  rx = tx;
                  ry = ty - deco_h;
                  rw = tw;
                  rh = th + deco_h;
                  found = true;
                }
              }
            }
          }
        }
      }
    }

    if (saved_flags >= 0)
      ::fcntl(fd, F_SETFL, saved_flags | O_NONBLOCK);
    return found;
  }

  inline void swayMoveFloating(int fd, uint64_t con_id, unsigned long xid, int x, int y) {
    if (fd < 0 || (con_id == 0 && xid == 0))
      return;
    char drain[1024];
    while (::recv(fd, drain, sizeof(drain), MSG_DONTWAIT) > 0) {}

    char cmd[128];
    int len = (con_id != 0)
      ? std::snprintf(cmd, sizeof(cmd), "[con_id=%llu] move position %d px %d px",
                      static_cast<unsigned long long>(con_id), x, y)
      : std::snprintf(cmd, sizeof(cmd), "[id=%lu] move position %d px %d px", xid, x, y);
    if (len <= 0 || len >= static_cast<int>(sizeof(cmd)))
      return;

    uint8_t header[14];
    std::memcpy(header, "i3-ipc", 6);
    uint32_t plen = static_cast<uint32_t>(len);
    uint32_t ptype = 0U; // IPC_COMMAND
    std::memcpy(header + 6, &plen, 4);
    std::memcpy(header + 10, &ptype, 4);

    ::send(fd, header, sizeof(header), MSG_NOSIGNAL);
    ::send(fd, cmd, static_cast<size_t>(len), MSG_NOSIGNAL);
  }

  struct DragState {
    bool active = false;
    bool moved = false;
    bool sent_ewmh_move = false;
    int sway_fd = -1;
    uint64_t sway_con_id = 0;
    int post_release_ticks = 0;
    int last_sent_x = -999999;
    int last_sent_y = -999999;
    int64_t start_ms = 0;
    X11Api::XWindow root = 0;
    X11Api::XWindow client = 0;
    X11Api::XWindow top_frame = 0;
    int start_root_x = 0;
    int start_root_y = 0;
    int start_win_x = 0;
    int start_win_y = 0;
    int win_w = 1120;
    int win_h = 680;
    int out_w = 2456;
    int out_h = 1416;
  };

  inline void beginWindowDrag(Component* comp, const MouseEvent&, DragState& st) {
    if (st.sway_fd >= 0) {
      ::close(st.sway_fd);
      st.sway_fd = -1;
    }
    st = DragState{};
    X11Api& api = X11Api::get();
    if (!api.ready() || !comp)
      return;
    bool must_close = false;
    void* dpy = getJuceOrOpenDisplay(api, must_close);
    if (!dpy)
      return;
    HostWindows hw = findHostWindows(api, dpy, comp);
    X11Api::XWindow target = hw.client ? hw.client : hw.top_frame;
    if (target && hw.root) {
      st.root = hw.root;
      st.client = hw.client;
      st.top_frame = hw.top_frame;
      st.start_ms = Time::currentTimeMillis();
      X11Api::XWindow rret = 0, cret = 0;
      int rx = 0, ry = 0, wx = 0, wy = 0;
      unsigned int mask = 0;
      api.XQueryPointer(dpy, hw.root, &rret, &cret, &rx, &ry, &wx, &wy, &mask);
      st.start_root_x = rx;
      st.start_root_y = ry;

      st.sway_fd = openSwaySocket();
      X11Api::XWindow sway_xid = hw.top_frame ? hw.top_frame : target;
      bool got_sway_rect = false;
      if (st.sway_fd >= 0) {
        got_sway_rect = querySwayWindowRect(
            st.sway_fd, sway_xid, st.sway_con_id,
            st.start_win_x, st.start_win_y, st.win_w, st.win_h, st.out_w, st.out_h);
      }
      if (!got_sway_rect) {
        int tx = 0, ty = 0;
        X11Api::XWindow child = 0;
        if (api.XTranslateCoordinates && api.XTranslateCoordinates(dpy, target, hw.root, 0, 0, &tx, &ty, &child)) {
          st.start_win_x = tx;
          st.start_win_y = ty;
        }
        else {
          X11Api::XWindowAttributes attrs;
          std::memset(&attrs, 0, sizeof(attrs));
          if (api.XGetWindowAttributes(dpy, target, &attrs)) {
            st.start_win_x = attrs.x;
            st.start_win_y = attrs.y;
            st.win_w = std::max(320, attrs.width);
            st.win_h = std::max(240, attrs.height);
          }
        }
      }
      st.active = true;
    }
    if (must_close)
      api.XCloseDisplay(dpy);
  }

  inline void endWindowDrag(DragState& st) {
    if (st.sway_fd >= 0) {
      ::close(st.sway_fd);
      st.sway_fd = -1;
    }
    st.active = false;
    st.moved = false;
    st.sent_ewmh_move = false;
    st.sway_con_id = 0;
    st.post_release_ticks = 0;
    st.last_sent_x = -999999;
    st.last_sent_y = -999999;
    st.start_ms = 0;
  }

  inline void continueWindowDrag(Component* comp, DragState& st) {
    if (!st.active || !comp || !st.root)
      return;
    if (Time::currentTimeMillis() - st.start_ms > 15000) {
      endWindowDrag(st);
      return;
    }
    X11Api& api = X11Api::get();
    if (!api.ready())
      return;
    X11Api::XWindow target = st.client ? st.client : st.top_frame;
    if (!target)
      return;
    bool must_close = false;
    void* dpy = getJuceOrOpenDisplay(api, must_close);
    if (!dpy)
      return;
    X11Api::XWindow rret = 0, cret = 0;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (api.XQueryPointer(dpy, st.root, &rret, &cret, &rx, &ry, &wx, &wy, &mask)) {
      // Stop immediately if left mouse button is no longer held (prevents runaway drag loops)
      if ((mask & (1u << 8)) == 0 && (Time::currentTimeMillis() - st.start_ms > 80)) {
        endWindowDrag(st);
        if (must_close)
          api.XCloseDisplay(dpy);
        return;
      }
      int dx = rx - st.start_root_x;
      int dy = ry - st.start_root_y;
      if (st.moved || (std::abs(dx) + std::abs(dy) >= 3)) {
        st.moved = true;
        if (st.sway_fd >= 0) {
          int min_x = -(std::max(0, st.win_w - 180));
          int max_x = std::max(0, st.out_w - 180);
          int min_y = 0;
          int max_y = std::max(0, st.out_h - 80);
          int nx = std::clamp(st.start_win_x + dx, min_x, max_x);
          int ny = std::clamp(st.start_win_y + dy, min_y, max_y);
          if (nx != st.last_sent_x || ny != st.last_sent_y) {
            st.last_sent_x = nx;
            st.last_sent_y = ny;
            X11Api::XWindow sway_xid = st.top_frame ? st.top_frame : target;
            swayMoveFloating(st.sway_fd, st.sway_con_id, sway_xid, nx, ny);
          }
        }
        else {
          if (!st.sent_ewmh_move) {
            st.sent_ewmh_move = true;
            if (api.XUngrabPointer)
              api.XUngrabPointer(dpy, 0UL /*CurrentTime*/);
            X11Api::XAtom net_mr = api.XInternAtom(dpy, "_NET_WM_MOVERESIZE", 0);
            if (net_mr) {
              X11Api::XEvent ev;
              std::memset(&ev, 0, sizeof(ev));
              ev.xclient.type = 33; // ClientMessage
              ev.xclient.send_event = 1;
              ev.xclient.display = dpy;
              ev.xclient.window = target;
              ev.xclient.message_type = net_mr;
              ev.xclient.format = 32;
              ev.xclient.data.l[0] = static_cast<long>(rx);
              ev.xclient.data.l[1] = static_cast<long>(ry);
              ev.xclient.data.l[2] = 8L; // _NET_WM_MOVERESIZE_MOVE
              ev.xclient.data.l[3] = 1L; // Button1
              ev.xclient.data.l[4] = 1L; // Source indication: app
              constexpr long kRootMask = (1L << 20) | (1L << 19);
              api.XSendEvent(dpy, st.root, 0, kRootMask, &ev);
            }
          }
          api.XFlush(dpy);
        }
      }
    }
    if (must_close)
      api.XCloseDisplay(dpy);
  }

  inline void releaseWindowDrag(Component* comp, DragState& st) {
    continueWindowDrag(comp, st);
    endWindowDrag(st);
  }

  inline void continueWindowDrag(Component* comp, const MouseEvent&, DragState& st) {
    continueWindowDrag(comp, st);
  }

  inline bool setWindowTitle(Component* comp, const String& title) {
    X11Api& api = X11Api::get();
    if (!api.ready() || !api.XChangeProperty || !comp)
      return false;
    bool must_close = false;
    void* dpy = getJuceOrOpenDisplay(api, must_close);
    if (!dpy)
      return false;

    HostWindows hw = findHostWindows(api, dpy, comp);
    bool ok = false;
    std::string utf8 = title.toStdString();
    std::string ascii;
    ascii.reserve(utf8.size());
    for (unsigned char ch : utf8) {
      if (ch >= 0x20u && ch <= 0x7Eu)
        ascii.push_back(static_cast<char>(ch));
    }

    X11Api::XAtom net_wm_name = api.XInternAtom(dpy, "_NET_WM_NAME", 0);
    X11Api::XAtom utf8_string = api.XInternAtom(dpy, "UTF8_STRING", 0);
    X11Api::XAtom wm_name = api.XInternAtom(dpy, "WM_NAME", 0);
    X11Api::XAtom xa_string = api.XInternAtom(dpy, "STRING", 0);

    auto applyToWindow = [&](X11Api::XWindow win) {
      if (!win)
        return;
      if (net_wm_name && utf8_string) {
        api.XChangeProperty(dpy, win, net_wm_name, utf8_string, 8, 0 /*PropModeReplace*/,
                            reinterpret_cast<const unsigned char*>(utf8.c_str()),
                            static_cast<int>(utf8.size()));
        ok = true;
      }
      if (wm_name && xa_string) {
        api.XChangeProperty(dpy, win, wm_name, xa_string, 8, 0 /*PropModeReplace*/,
                            reinterpret_cast<const unsigned char*>(ascii.c_str()),
                            static_cast<int>(ascii.size()));
        ok = true;
      }
    };

    applyToWindow(hw.client);
    if (hw.top_frame && hw.top_frame != hw.client)
      applyToWindow(hw.top_frame);

    if (ok)
      api.XFlush(dpy);
    if (must_close)
      api.XCloseDisplay(dpy);
    return ok;
  }

  inline int quietFocusErrorHandler(void*, void*) { return 0; }

  inline HostWindows findHostWindowsCached(X11Api& api, void* dpy, Component* comp, X11Api::XWindow juce_xid) {
    static std::mutex cache_mu;
    static std::unordered_map<X11Api::XWindow, HostWindows> cache;
    {
      std::lock_guard<std::mutex> lock(cache_mu);
      auto it = cache.find(juce_xid);
      if (it != cache.end())
        return it->second;
    }
    HostWindows hw = findHostWindows(api, dpy, comp);
    if (hw.client || hw.top_frame) {
      std::lock_guard<std::mutex> lock(cache_mu);
      if (cache.size() > 64)
        cache.clear();
      cache[juce_xid] = hw;
    }
    return hw;
  }

  inline bool claimFocusFromHostWrapper(Component* comp) {
    if (!comp || !comp->isShowing())
      return false;
    X11Api& api = X11Api::get();
    if (!api.ready() || !api.XGetInputFocus || !api.XSetInputFocus)
      return false;
    ComponentPeer* peer = comp->getPeer();
    if (!peer)
      return false;
    X11Api::XWindow juce_xid = static_cast<X11Api::XWindow>(reinterpret_cast<uintptr_t>(peer->getNativeHandle()));
    if (!juce_xid)
      return false;

    bool must_close = false;
    void* dpy = getJuceOrOpenDisplay(api, must_close);
    if (!dpy)
      return false;

    HostWindows hw = findHostWindowsCached(api, dpy, comp, juce_xid);
    X11Api::XWindow focused = 0;
    int revert = 0;
    api.XGetInputFocus(dpy, &focused, &revert);
    bool claimed = false;
    if (focused != 0 && focused != juce_xid && (focused == hw.client || focused == hw.top_frame)) {
      X11Api::XWindowAttributes attrs;
      std::memset(&attrs, 0, sizeof(attrs));
      if (api.XGetWindowAttributes(dpy, juce_xid, &attrs) && attrs.map_state == 2 /*IsViewable*/) {
        X11Api::XErrorHandlerFn prev_handler = nullptr;
        if (api.XSetErrorHandler)
          prev_handler = api.XSetErrorHandler(&quietFocusErrorHandler);
        api.XSetInputFocus(dpy, juce_xid, 2 /*RevertToParent*/, 0UL /*CurrentTime*/);
        api.XFlush(dpy);
        if (api.XSetErrorHandler)
          api.XSetErrorHandler(prev_handler);
        claimed = true;
      }
    }
    if (must_close)
      api.XCloseDisplay(dpy);
    return claimed;
  }

} // namespace nova_x11

#else
#if JUCE_LINUX
extern "C" __attribute__((weak)) void* nova_get_juce_x11_display();
#endif

namespace nova_x11 {
  struct DragState { bool active = false; bool moved = false; int post_release_ticks = 0; int64_t start_ms = 0; };
  inline bool closePluginWindow(Component*) { return false; }
  inline bool setWindowTitle(Component*, const String&) { return false; }
  inline bool claimFocusFromHostWrapper(Component*) { return false; }
  inline void beginWindowDrag(Component*, const MouseEvent&, DragState&) {}
  inline void continueWindowDrag(Component*, DragState&) {}
  inline void continueWindowDrag(Component*, const MouseEvent&, DragState&) {}
  inline void releaseWindowDrag(Component*, DragState&) {}
  inline void endWindowDrag(DragState&) {}
} // namespace nova_x11
#endif
