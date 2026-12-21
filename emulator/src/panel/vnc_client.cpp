#include "panel/vnc_client.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

namespace x32 {

namespace {

#ifdef _WIN32
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
struct WsaGuard {
  WsaGuard() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
  }
};
inline void ensure_wsa() {
  static WsaGuard guard;
  (void)guard;
}
inline std::intptr_t to_fd(SOCKET s) {
  return (s == INVALID_SOCKET) ? -1 : static_cast<std::intptr_t>(s);
}
inline SOCKET from_fd(std::intptr_t fd) {
  return (fd < 0) ? INVALID_SOCKET : static_cast<SOCKET>(fd);
}
inline void close_sock(SOCKET s) { ::closesocket(s); }
inline void shutdown_sock(SOCKET s) { ::shutdown(s, SD_BOTH); }
inline bool is_wouldblock_or_intr() {
  const int e = WSAGetLastError();
  return e == WSAEWOULDBLOCK || e == WSAETIMEDOUT || e == WSAEINTR;
}
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline void ensure_wsa() {}
inline std::intptr_t to_fd(int s) { return static_cast<std::intptr_t>(s); }
inline int from_fd(std::intptr_t fd) { return static_cast<int>(fd); }
inline void close_sock(int s) { ::close(s); }
inline void shutdown_sock(int s) { ::shutdown(s, SHUT_RDWR); }
inline bool is_wouldblock_or_intr() {
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
#endif

bool read_exact(sock_t fd, void* dst, std::size_t n, const std::atomic<bool>& stop) {
  auto* p = static_cast<std::uint8_t*>(dst);
  std::size_t got = 0;
  while (got < n && !stop.load()) {
#ifdef _WIN32
    int r = ::recv(fd, reinterpret_cast<char*>(p + got), static_cast<int>(n - got), 0);
#else
    ssize_t r = ::recv(fd, p + got, n - got, 0);
#endif
    if (r > 0) {
      got += static_cast<std::size_t>(r);
    } else if (r == 0) {
      return false;
    } else if (is_wouldblock_or_intr()) {
      continue;
    } else {
      return false;
    }
  }
  return got == n;
}

bool write_all(sock_t fd, const void* src, std::size_t n) {
  const auto* p = static_cast<const std::uint8_t*>(src);
  std::size_t sent = 0;
  while (sent < n) {
#ifdef _WIN32
    int w = ::send(fd, reinterpret_cast<const char*>(p + sent),
                   static_cast<int>(n - sent), 0);
#else
    ssize_t w = ::send(fd, p + sent, n - sent,
#ifdef MSG_NOSIGNAL
                       MSG_NOSIGNAL
#else
                       0
#endif
    );
#endif
    if (w <= 0) return false;
    sent += static_cast<std::size_t>(w);
  }
  return true;
}

inline std::uint16_t be16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}

inline std::int32_t bes32(const std::uint8_t* p) {
  const std::uint32_t u = (static_cast<std::uint32_t>(p[0]) << 24) |
                          (static_cast<std::uint32_t>(p[1]) << 16) |
                          (static_cast<std::uint32_t>(p[2]) << 8) |
                          static_cast<std::uint32_t>(p[3]);
  return static_cast<std::int32_t>(u);
}

inline std::uint32_t be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
         static_cast<std::uint32_t>(p[3]);
}

sock_t connect_tcp(const std::string& host, int port) {
  ensure_wsa();
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  const std::string port_str = std::to_string(port);
  addrinfo* res = nullptr;
  if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0) {
    return kBadSock;
  }
  sock_t fd = kBadSock;
  for (addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
    fd = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (fd == kBadSock) continue;
    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,
                 reinterpret_cast<const char*>(&one), sizeof(one));
#ifdef _WIN32
    u_long nb = 1;
    ::ioctlsocket(fd, FIONBIO, &nb);
#else
    int fl = ::fcntl(fd, F_GETFL, 0);
    if (fl >= 0) ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
#endif
    int rc = ::connect(fd, rp->ai_addr, static_cast<int>(rp->ai_addrlen));
    bool ok = (rc == 0);
    if (!ok) {
#ifdef _WIN32
      const bool in_prog = (::WSAGetLastError() == WSAEWOULDBLOCK ||
                            ::WSAGetLastError() == WSAEINPROGRESS);
#else
      const bool in_prog = (errno == EINPROGRESS);
#endif
      if (in_prog) {
        fd_set wset;
        FD_ZERO(&wset);
        FD_SET(fd, &wset);
        timeval ctv{};
        ctv.tv_sec = 0;
        ctv.tv_usec = 250000;
        if (::select(static_cast<int>(fd) + 1, nullptr, &wset, nullptr, &ctv) > 0) {
          int so_err = 0;
          socklen_t len = sizeof(so_err);
          if (::getsockopt(fd, SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&so_err), &len) == 0 &&
              so_err == 0) {
            ok = true;
          }
        }
      }
    }
    if (ok) {
#ifdef _WIN32
      u_long b = 0;
      ::ioctlsocket(fd, FIONBIO, &b);
#else
      if (fl >= 0) ::fcntl(fd, F_SETFL, fl);
#endif
      break;
    }
    close_sock(fd);
    fd = kBadSock;
  }
  ::freeaddrinfo(res);
  return fd;
}

}  // namespace

VncClient::VncClient(std::string host, int port)
    : host_(std::move(host)), port_(port) {}

VncClient::~VncClient() { stop(); }

void VncClient::start() {
  if (th_.joinable()) return;
  stop_.store(false);
  th_ = std::thread(&VncClient::run_loop, this);
}

void VncClient::stop() {
  stop_.store(true);
  {
    std::lock_guard<std::mutex> lk(fd_mu_);
    sock_t s = from_fd(fd_);
    if (s != kBadSock) {
      shutdown_sock(s);
    }
  }
  if (th_.joinable()) th_.join();
}

VncSnapshot VncClient::snapshot(bool skip_pixels) const {
  std::lock_guard<std::mutex> lk(fb_mu_);
  VncSnapshot out;
  out.width = fb_.width;
  out.height = fb_.height;
  out.frame_count = fb_.frame_count;
  out.non_black_pixels = fb_.non_black_pixels;
  out.connected = fb_.connected;
  if (!skip_pixels) out.rgba = fb_.rgba;
  return out;
}

void VncClient::send_pointer_event(std::uint8_t button_mask, std::uint16_t x,
                                   std::uint16_t y) {
  std::uint8_t msg[6] = {
      5,
      button_mask,
      static_cast<std::uint8_t>(x >> 8),
      static_cast<std::uint8_t>(x & 0xFFu),
      static_cast<std::uint8_t>(y >> 8),
      static_cast<std::uint8_t>(y & 0xFFu),
  };
  std::lock_guard<std::mutex> lk(fd_mu_);
  sock_t s = from_fd(fd_);
  if (s != kBadSock) write_all(s, msg, sizeof(msg));
}

void VncClient::send_key_event(bool down, std::uint32_t keysym) {
  std::uint8_t msg[8] = {
      4,
      static_cast<std::uint8_t>(down ? 1 : 0),
      0,
      0,
      static_cast<std::uint8_t>((keysym >> 24) & 0xFFu),
      static_cast<std::uint8_t>((keysym >> 16) & 0xFFu),
      static_cast<std::uint8_t>((keysym >> 8) & 0xFFu),
      static_cast<std::uint8_t>(keysym & 0xFFu),
  };
  std::lock_guard<std::mutex> lk(fd_mu_);
  sock_t s = from_fd(fd_);
  if (s != kBadSock) write_all(s, msg, sizeof(msg));
}

void VncClient::run_loop() {
  while (!stop_.load()) {
    sock_t fd = connect_tcp(host_, port_);
    if (fd == kBadSock) {
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      continue;
    }

#ifdef _WIN32
    DWORD tv_ms = 200;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&tv_ms), sizeof(tv_ms));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&tv_ms), sizeof(tv_ms));
#else
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

    auto close_conn = [&]() {
      {
        std::lock_guard<std::mutex> lk(fd_mu_);
        if (from_fd(fd_) == fd) fd_ = -1;
      }
      close_sock(fd);
      {
        std::lock_guard<std::mutex> lk(fb_mu_);
        fb_.connected = false;
      }
    };

    // 1. Version handshake
    char ver[12]{};
    if (!read_exact(fd, ver, 12, stop_)) {
      close_conn();
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      continue;
    }
    const char* reply_ver = (std::memcmp(ver, "RFB 003.008", 11) == 0)
                                ? "RFB 003.008\n"
                                : "RFB 003.003\n";
    if (!write_all(fd, reply_ver, 12)) {
      close_conn();
      continue;
    }

    // 2. Security handshake (Security None = 1)
    if (reply_ver[10] == '8') {
      std::uint8_t nsec = 0;
      if (!read_exact(fd, &nsec, 1, stop_) || nsec == 0) {
        close_conn();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        continue;
      }
      std::vector<std::uint8_t> sec_types(nsec);
      if (!read_exact(fd, sec_types.data(), nsec, stop_)) {
        close_conn();
        continue;
      }
      bool has_none = false;
      for (auto t : sec_types) {
        if (t == 1) has_none = true;
      }
      if (!has_none) {
        close_conn();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        continue;
      }
      const std::uint8_t sel = 1;
      if (!write_all(fd, &sel, 1)) {
        close_conn();
        continue;
      }
      std::uint8_t sec_res[4]{};
      if (!read_exact(fd, sec_res, 4, stop_) || be32(sec_res) != 0) {
        close_conn();
        continue;
      }
    } else {
      std::uint8_t sec_type[4]{};
      if (!read_exact(fd, sec_type, 4, stop_) || be32(sec_type) != 1) {
        close_conn();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        continue;
      }
    }

    // 3. ClientInit (shared = 1) & ServerInit (24 bytes + name)
    const std::uint8_t shared = 1;
    if (!write_all(fd, &shared, 1)) {
      close_conn();
      continue;
    }
    std::uint8_t sinit[24]{};
    if (!read_exact(fd, sinit, 24, stop_)) {
      close_conn();
      continue;
    }
    const int fb_w = be16(sinit);
    const int fb_h = be16(sinit + 2);
    const std::uint32_t name_len = be32(sinit + 20);
    if (name_len > 65536u) {
      close_conn();
      if (!stop_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }
    if (name_len > 0) {
      std::uint32_t rem = name_len;
      std::uint8_t sink[4096];
      bool read_ok = true;
      while (rem > 0) {
        std::size_t chunk = std::min<std::size_t>(rem, sizeof(sink));
        if (!read_exact(fd, sink, chunk, stop_)) {
          read_ok = false;
          break;
        }
        rem -= static_cast<std::uint32_t>(chunk);
      }
      if (!read_ok) {
        close_conn();
        if (!stop_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        continue;
      }
    }
    if (fb_w <= 0 || fb_h <= 0 || fb_w > 4096 || fb_h > 4096) {
      close_conn();
      if (!stop_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }

    // 4. SetPixelFormat (20 bytes -> RGBA8888 little-endian: R@0, G@8, B@16)
    const std::uint8_t set_pf[20] = {
        0,   0, 0, 0,    // msg 0 + 3 pad
        32,  24, 0, 1,   // bpp=32, depth=24, be=0, truecolor=1
        0,   255,        // r_max = 255
        0,   255,        // g_max = 255
        0,   255,        // b_max = 255
        0,   8, 16,      // r_shift=0, g_shift=8, b_shift=16
        0,   0, 0,       // pad
    };
    if (!write_all(fd, set_pf, sizeof(set_pf))) {
      close_conn();
      continue;
    }

    // 5. SetEncodings [0 (Raw)]
    const std::uint8_t set_enc[8] = {2, 0, 0, 1, 0, 0, 0, 0};
    if (!write_all(fd, set_enc, sizeof(set_enc))) {
      close_conn();
      continue;
    }

    {
      std::lock_guard<std::mutex> lk(fd_mu_);
      fd_ = to_fd(fd);
    }
    {
      std::lock_guard<std::mutex> lk(fb_mu_);
      fb_.width = fb_w;
      fb_.height = fb_h;
      fb_.rgba.assign(static_cast<std::size_t>(fb_w) * fb_h * 4u, 0u);
      fb_.rgba.shrink_to_fit();
      // Keep alpha opaque at 255
      for (std::size_t i = 3; i < fb_.rgba.size(); i += 4) fb_.rgba[i] = 255;
      fb_.connected = true;
    }

    std::vector<std::uint8_t> staging(
        static_cast<std::size_t>(fb_w) * fb_h * 4u, 0u);
    for (std::size_t i = 3; i < staging.size(); i += 4) staging[i] = 255;
    std::vector<std::uint8_t> rect_buf;

    bool first_req = true;
    while (!stop_.load()) {
      const std::uint8_t req[10] = {
          3,
          static_cast<std::uint8_t>(first_req ? 0 : 1),
          0,
          0,
          0,
          0,
          static_cast<std::uint8_t>(fb_w >> 8),
          static_cast<std::uint8_t>(fb_w & 0xFFu),
          static_cast<std::uint8_t>(fb_h >> 8),
          static_cast<std::uint8_t>(fb_h & 0xFFu),
      };
      first_req = false;
      {
        std::lock_guard<std::mutex> lk(fd_mu_);
        sock_t s = from_fd(fd_);
        if (s == kBadSock || !write_all(s, req, sizeof(req))) break;
      }

      // Read server message(s) until FramebufferUpdate is received.
      bool got_update = false;
      while (!got_update && !stop_.load()) {
        std::uint8_t msg_type = 0;
        if (!read_exact(fd, &msg_type, 1, stop_)) {
          got_update = false;
          goto disconnected;
        }
        if (msg_type == 0) {
          std::uint8_t hdr[3]{};
          if (!read_exact(fd, hdr, 3, stop_)) goto disconnected;
          const std::uint16_t nrects = be16(hdr + 1);
          struct DirtyRect { int x0, y0, x1, y1; };
          std::vector<DirtyRect> dirty;
          dirty.reserve(nrects);
          for (std::uint16_t r = 0; r < nrects; ++r) {
            std::uint8_t rhdr[12]{};
            if (!read_exact(fd, rhdr, 12, stop_)) goto disconnected;
            const int rx = be16(rhdr);
            const int ry = be16(rhdr + 2);
            const int rw = be16(rhdr + 4);
            const int rh = be16(rhdr + 6);
            const std::int32_t enc = bes32(rhdr + 8);
            if (enc != 0) goto disconnected;  // only requested Raw
            if (rx < 0 || ry < 0 || rw < 0 || rh < 0 ||
                rx + rw > fb_w || ry + rh > fb_h) {
              goto disconnected;
            }
            const std::size_t nbytes =
                static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh) * 4u;
            if (nbytes > static_cast<std::size_t>(fb_w) * static_cast<std::size_t>(fb_h) * 4u) {
              goto disconnected;
            }
            if (nbytes > 0) {
              rect_buf.resize(nbytes);
              if (!read_exact(fd, rect_buf.data(), nbytes, stop_)) {
                goto disconnected;
              }
              const int x0 = std::max(0, rx);
              const int x1 = std::min(fb_w, rx + rw);
              const int y0 = std::max(0, ry);
              const int y1 = std::min(fb_h, ry + rh);
              if (x1 > x0 && y1 > y0) {
                const std::size_t copy_px = static_cast<std::size_t>(x1 - x0);
                const std::size_t copy_bytes = copy_px * 4u;
                const int src_x_off = x0 - rx;
                for (int dy = y0; dy < y1; ++dy) {
                  const int sy = dy - ry;
                  const std::size_t si =
                      (static_cast<std::size_t>(sy) * rw + src_x_off) * 4u;
                  const std::size_t di =
                      (static_cast<std::size_t>(dy) * fb_w + x0) * 4u;
                  std::memcpy(staging.data() + di, rect_buf.data() + si, copy_bytes);
                  auto* px32 = reinterpret_cast<std::uint32_t*>(staging.data() + di);
                  for (std::size_t px = 0; px < copy_px; ++px) {
                    px32[px] |= 0xFF000000u;
                  }
                }
                dirty.push_back({x0, y0, x1, y1});
              }
            }
          }
          std::size_t non_black = 0;
          const bool do_count = count_non_black_.load(std::memory_order_relaxed);
          if (do_count) {
            const std::size_t total_px =
                static_cast<std::size_t>(fb_w) * static_cast<std::size_t>(fb_h);
            const auto* all32 = reinterpret_cast<const std::uint32_t*>(staging.data());
            for (std::size_t i = 0; i < total_px; ++i) {
              if ((all32[i] & 0x00FFFFFFu) != 0u) ++non_black;
            }
          }
          {
            std::lock_guard<std::mutex> lk(fb_mu_);
            if (fb_.rgba.size() != staging.size()) {
              fb_.rgba = staging;
            } else {
              for (const auto& dr : dirty) {
                const std::size_t copy_bytes = static_cast<std::size_t>(dr.x1 - dr.x0) * 4u;
                for (int dy = dr.y0; dy < dr.y1; ++dy) {
                  const std::size_t off =
                      (static_cast<std::size_t>(dy) * fb_w + dr.x0) * 4u;
                  std::memcpy(fb_.rgba.data() + off, staging.data() + off, copy_bytes);
                }
              }
            }
            fb_.frame_count++;
            if (do_count) fb_.non_black_pixels = non_black;
          }
          frame_seq_.fetch_add(1, std::memory_order_release);
          got_update = true;
        } else if (msg_type == 1) {
          std::uint8_t cm[5]{};
          if (!read_exact(fd, cm, 5, stop_)) goto disconnected;
          const std::size_t ncol = be16(cm + 3);
          if (ncol > 0) {
            std::vector<std::uint8_t> skip(ncol * 6u);
            if (!read_exact(fd, skip.data(), skip.size(), stop_)) goto disconnected;
          }
        } else if (msg_type == 2) {
          // Bell (no payload)
        } else if (msg_type == 3) {
          std::uint8_t ct[7]{};
          if (!read_exact(fd, ct, 7, stop_)) goto disconnected;
          const std::uint32_t clen = be32(ct + 3);
          if (clen > 0) {
            std::uint32_t rem = clen;
            std::uint8_t sink[4096];
            while (rem > 0) {
              std::size_t chunk = std::min<std::size_t>(rem, sizeof(sink));
              if (!read_exact(fd, sink, chunk, stop_)) goto disconnected;
              rem -= static_cast<std::uint32_t>(chunk);
            }
          }
        } else {
          goto disconnected;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

  disconnected:
    close_conn();
    if (!stop_.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
  }
}

}  // namespace x32
