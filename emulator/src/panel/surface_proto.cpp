#include "panel/surface_proto.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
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

sock_t connect_surface_endpoint(const std::string& endpoint) {
  ensure_wsa();
  if (endpoint.rfind("tcp:", 0) == 0 || endpoint.find(':') != std::string::npos) {
    std::string spec =
        (endpoint.rfind("tcp:", 0) == 0) ? endpoint.substr(4) : endpoint;
    auto colon = spec.rfind(':');
    if (colon == std::string::npos || colon + 1 >= spec.size()) return kBadSock;
    std::string host = (colon == 0) ? "127.0.0.1" : spec.substr(0, colon);
    std::string port = spec.substr(colon + 1);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
      return kBadSock;
    }
    sock_t fd = kBadSock;
    for (addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
      fd = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
      if (fd == kBadSock) continue;
      int one = 1;
      ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,
                   reinterpret_cast<const char*>(&one), sizeof(one));
      // Non-blocking connect with 250 ms timeout so UI/stop() never stalls.
      bool connected = false;
#ifdef _WIN32
      u_long nb = 1;
      ::ioctlsocket(fd, FIONBIO, &nb);
      int rc = ::connect(fd, rp->ai_addr, static_cast<int>(rp->ai_addrlen));
      if (rc == 0) {
        connected = true;
      } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        timeval ctv{0, 250000};
        if (::select(0, nullptr, &wfds, nullptr, &ctv) > 0) {
          int err = 0;
          int len = sizeof(err);
          if (::getsockopt(fd, SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&err), &len) == 0 && err == 0) {
            connected = true;
          }
        }
      }
      nb = 0;
      ::ioctlsocket(fd, FIONBIO, &nb);
#else
      const int fl = ::fcntl(fd, F_GETFL, 0);
      if (fl >= 0) ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
      int rc = ::connect(fd, rp->ai_addr, static_cast<socklen_t>(rp->ai_addrlen));
      if (rc == 0) {
        connected = true;
      } else if (errno == EINPROGRESS) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        timeval ctv{0, 250000};
        if (::select(fd + 1, nullptr, &wfds, nullptr, &ctv) > 0) {
          int err = 0;
          socklen_t len = sizeof(err);
          if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) {
            connected = true;
          }
        }
      }
      if (fl >= 0) ::fcntl(fd, F_SETFL, fl);
#endif
      if (connected) {
        break;
      }
      close_sock(fd);
      fd = kBadSock;
    }
    ::freeaddrinfo(res);
    return fd;
  }
#ifndef _WIN32
  sockaddr_un addr{};
  if (endpoint.empty() || endpoint.size() >= sizeof(addr.sun_path)) {
    return kBadSock;
  }
  sock_t fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return kBadSock;
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, endpoint.c_str(), sizeof(addr.sun_path) - 1);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return kBadSock;
  }
  return fd;
#else
  return kBadSock;
#endif
}

}  // namespace

std::vector<std::uint8_t> encode_uart2_frame(
    std::uint8_t board_id, std::uint8_t cmd, std::uint8_t subcmd,
    const std::uint8_t* payload, std::size_t len) {
  std::vector<std::uint8_t> out;
  out.reserve(len + 12);
  const std::uint8_t brd = board_id & 0x0Fu;
  out.push_back(0xFEu);
  out.push_back(static_cast<std::uint8_t>(0x80u | brd));

  int acc = 0xFE - brd - cmd - subcmd - static_cast<int>(len);
  auto emit_stuffed = [&](std::uint8_t b) {
    out.push_back(b);
    if (b == 0xFEu) out.push_back(0xFFu);
  };
  emit_stuffed(cmd);
  emit_stuffed(subcmd);
  for (std::size_t i = 0; i < len; ++i) {
    acc -= payload[i];
    emit_stuffed(payload[i]);
  }
  out.push_back(0xFEu);
  out.push_back(static_cast<std::uint8_t>(acc & 0x7F));
  return out;
}

std::vector<Uart2Frame> Uart2FrameParser::feed(const std::uint8_t* data,
                                               std::size_t len) {
  std::vector<Uart2Frame> out;
  for (std::size_t i = 0; i < len; ++i) {
    const std::uint8_t b = data[i];
    if (b == 0xFEu && !esc_) {
      esc_ = true;
      continue;
    }
    if (esc_) {
      esc_ = false;
      if (b == 0xFFu) {
        if (in_frame_ && buf_.size() < 512) buf_.push_back(0xFEu);
      } else if (b & 0x80u) {
        last_board_id_ = static_cast<std::uint8_t>(b & 0x0Fu);
        in_frame_ = true;
        buf_.clear();
        buf_.push_back(last_board_id_);
      } else {
        if (in_frame_ && buf_.size() >= 3) {
          const std::uint8_t brd = buf_[0];
          const std::uint8_t cmd = buf_[1];
          const std::uint8_t sub = buf_[2];
          const std::size_t plen = buf_.size() - 3;
          int acc = 0xFE - brd - cmd - sub - static_cast<int>(plen);
          for (std::size_t k = 3; k < buf_.size(); ++k) acc -= buf_[k];
          if (static_cast<std::uint8_t>(acc & 0x7F) == b) {
            Uart2Frame f;
            f.board_id = brd;
            f.cmd = cmd;
            f.subcmd = sub;
            f.payload.assign(buf_.begin() + 3, buf_.end());
            out.push_back(std::move(f));
          }
        }
        in_frame_ = false;
        buf_.clear();
      }
      continue;
    }
    if (!in_frame_ && last_board_id_ <= 0x0Fu) {
      in_frame_ = true;
      buf_.clear();
      buf_.push_back(last_board_id_);
      buf_.push_back(b);
    } else if (in_frame_) {
      if (buf_.size() < 512) buf_.push_back(b);
      else { in_frame_ = false; buf_.clear(); }
    }
  }
  return out;
}

namespace {

void decode_scribble_d(const std::vector<std::uint8_t>& pl,
                       ScribbleStrip& dst) {
  if (pl.empty()) return;
  dst.color = pl[0] & 0x0Fu;
  dst.top_text.clear();
  dst.sub_text.clear();
  dst.name_text.clear();
  if (pl.size() < 4) return;

  std::size_t pos = 4;
  while (pos + 3 <= pl.size()) {
    const std::uint8_t hdr = pl[pos];
    const std::uint8_t x = pl[pos + 1];
    const std::uint8_t y = pl[pos + 2];
    const std::size_t n = static_cast<std::size_t>(hdr & 0x1Fu);
    pos += 3;
    const std::size_t take = std::min(n, pl.size() - pos);
    std::string txt;
    txt.reserve(take);
    for (std::size_t i = 0; i < take; ++i) {
      const std::uint8_t ch = pl[pos + i];
      if (ch == 0x60u) break;  // optional secondary marker before sub_text
      if (ch >= 0x20u && ch < 0x7Fu) txt.push_back(static_cast<char>(ch));
    }
    pos += take;
    if (hdr == 0x21u && x == 0x6Du) continue;  // trailing mini meter byte
    if (x >= 0x40u && y == 0x00u) {
      dst.sub_text = txt;
    } else if (y == 0x00u && dst.top_text.empty()) {
      dst.top_text = txt;
    } else if (y == 0x15u) {
      dst.sub_text = txt;
    } else if (y >= 0x20u) {
      dst.name_text = txt;
    }
  }
}

}  // namespace

SurfaceClient::SurfaceClient(std::string sock_path)
    : sock_path_(std::move(sock_path)) {
  for (int i = 0; i < SurfaceSnapshot::kNumStrips; ++i) {
    char buf[8];
    if (i < 24) {
      snprintf(buf, sizeof(buf), "Ch%02d", i + 1);
    } else {
      snprintf(buf, sizeof(buf), "Main");
    }
    state_.scribble[i].top_text = buf;
    state_.scribble[i].color = 7;
  }
  for (int i = 0; i < 4; ++i) {
    char buf[8];
    snprintf(buf, sizeof(buf), "Assign%d", i + 1);
    state_.assign_scribble[i].top_text = buf;
    state_.assign_scribble[i].color = 0;
  }
}

SurfaceClient::~SurfaceClient() { stop(); }

void SurfaceClient::start() {
  if (th_.joinable()) return;
  stop_.store(false);
  th_ = std::thread(&SurfaceClient::run_loop, this);
}

void SurfaceClient::stop() {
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

SurfaceSnapshot SurfaceClient::snapshot() const {
  std::lock_guard<std::mutex> lk(state_mu_);
  return state_;
}

bool SurfaceClient::send_raw_frame(std::uint8_t board_id, std::uint8_t cmd,
                                   std::uint8_t subcmd,
                                   const std::uint8_t* payload,
                                   std::size_t len) {
  auto pkt = encode_uart2_frame(board_id, cmd, subcmd, payload, len);
  std::lock_guard<std::mutex> tlk(tx_mu_);
  sock_t s = kBadSock;
  {
    std::lock_guard<std::mutex> lk(fd_mu_);
    s = from_fd(fd_);
  }
  if (s == kBadSock) return false;
  std::size_t sent = 0;
  while (sent < pkt.size()) {
#ifdef _WIN32
    int n = ::send(s, reinterpret_cast<const char*>(pkt.data() + sent),
                   static_cast<int>(pkt.size() - sent), 0);
#else
    ssize_t n = ::send(s, pkt.data() + sent, pkt.size() - sent,
#ifdef MSG_NOSIGNAL
                       MSG_NOSIGNAL
#else
                       0
#endif
    );
#endif
    if (n <= 0) return false;
    sent += static_cast<std::size_t>(n);
  }
  std::lock_guard<std::mutex> slk(state_mu_);
  state_.tx_frames++;
  return true;
}

bool SurfaceClient::send_fader(int strip, std::uint16_t adc12) {
  std::uint8_t brd = 0, slot = 0;
  if (!strip_to_board_slot(strip, brd, slot)) return false;
  adc12 = static_cast<std::uint16_t>(std::min<std::uint16_t>(adc12, 4095u) & 0x0FFFu);
  {
    std::lock_guard<std::mutex> lk(state_mu_);
    state_.fader[strip] = adc12;
  }
  const std::uint8_t pl[2] = {
      static_cast<std::uint8_t>(adc12 & 0xFFu),
      static_cast<std::uint8_t>((adc12 >> 8) & 0xFFu),
  };
  return send_raw_frame(brd, 'f', slot, pl, sizeof(pl));
}

bool SurfaceClient::send_fader_touch(int strip, bool touched) {
  return send_strip_button(strip, 0x50u, touched);
}

bool SurfaceClient::send_button(std::uint8_t board_id, std::uint8_t code,
                                bool pressed) {
  const std::uint8_t b =
      static_cast<std::uint8_t>((pressed ? 0x80u : 0x00u) | (code & 0x7Fu));
  return send_raw_frame(board_id, 'b', 0x80u, &b, 1);
}

bool SurfaceClient::send_strip_button(int strip, std::uint8_t row_base,
                                      bool pressed) {
  std::uint8_t brd = 0, slot = 0;
  if (!strip_to_board_slot(strip, brd, slot)) return false;
  if (slot >= 8 && !(brd == 8 && slot == 8)) return false;
  // Row bases for strips 0..7 are 0x20 (SEL), 0x30 (SOLO), 0x40 (MUTE).
  // Note slot 8 on board 8 (Main LR) follows the same offset (+8).
  const std::uint8_t code = static_cast<std::uint8_t>(row_base + slot);
  return send_button(brd, code, pressed);
}

bool SurfaceClient::send_encoder(std::uint8_t board_id, std::uint8_t subcmd,
                                 std::int8_t delta) {
  const std::uint8_t b = static_cast<std::uint8_t>(delta);
  return send_raw_frame(board_id, 'e', subcmd, &b, 1);
}

void SurfaceClient::apply_frame_locked(const Uart2Frame& f) {
  state_.rx_frames++;
  switch (f.cmd) {
    case 'F': {
      state_.rx_F++;
      const std::size_t count = f.payload.size() / 2;
      for (std::size_t i = 0; i < count; ++i) {
        const int strip = board_slot_to_strip(
            f.board_id, static_cast<std::uint8_t>(f.subcmd + i));
        if (strip >= 0) {
          const std::uint16_t v = static_cast<std::uint16_t>(
              f.payload[i * 2] | (f.payload[i * 2 + 1] << 8));
          state_.fader[strip] = v & 0x0FFFu;
          state_.fader_seq[strip]++;
        }
      }
      break;
    }
    case 'L': {
      state_.rx_L++;
      if (f.subcmd == 0x80u) {
        for (std::uint8_t b : f.payload) {
          const bool on = (b & 0x80u) != 0;
          const std::uint8_t code = b & 0x7Fu;
          if (f.board_id < 16) {
            state_.led_map[f.board_id][code] = on;
          }
          if (f.board_id == 4 || f.board_id == 5 || f.board_id == 8) {
            const std::uint8_t row = code & 0xF0u;
            const std::uint8_t slot = code & 0x0Fu;
            // On strip boards, strip 0..7 LEDs use codes 0x20..0x27, 0x30..0x37,
            // 0x40..0x47 (and Main LR slot 8 uses 0x28/0x38/0x48 or 0x48).
            const int strip = board_slot_to_strip(f.board_id, slot);
            if (strip >= 0) {
              if (row == 0x20u) state_.sel_led[strip] = on;
              else if (row == 0x30u) state_.solo_led[strip] = on;
              else if (row == 0x40u) state_.mute_led[strip] = on;
            }
          }
        }
      }
      break;
    }
    case 'M': {
      state_.rx_M++;
      if (f.board_id == 1 && f.subcmd == 0 && f.payload.size() >= 14) {
        state_.ch_in_meter = f.payload[0];
        state_.ch_gr_meter = f.payload[1];
        state_.main_l_bits = static_cast<std::uint32_t>(f.payload[2]) |
                             (static_cast<std::uint32_t>(f.payload[3]) << 8) |
                             (static_cast<std::uint32_t>(f.payload[4]) << 16);
        state_.main_r_bits = static_cast<std::uint32_t>(f.payload[6]) |
                             (static_cast<std::uint32_t>(f.payload[7]) << 8) |
                             (static_cast<std::uint32_t>(f.payload[8]) << 16);
        state_.solo_bits = static_cast<std::uint32_t>(f.payload[10]) |
                           (static_cast<std::uint32_t>(f.payload[11]) << 8) |
                           (static_cast<std::uint32_t>(f.payload[12]) << 16);
      } else {
        for (std::size_t i = 0; i < f.payload.size(); ++i) {
          const int strip = board_slot_to_strip(
              f.board_id, static_cast<std::uint8_t>(f.subcmd + i));
          if (strip >= 0) {
            state_.strip_meter[strip] = f.payload[i];
          }
        }
      }
      break;
    }
    case 'D': {
      state_.rx_D++;
      if (f.board_id == 0 && f.subcmd < 4) {
        decode_scribble_d(f.payload, state_.assign_scribble[f.subcmd]);
      } else {
        const int strip = board_slot_to_strip(f.board_id, f.subcmd);
        if (strip >= 0) {
          decode_scribble_d(f.payload, state_.scribble[strip]);
        }
      }
      break;
    }
    case 'C': {
      state_.rx_C++;
      if (!f.payload.empty()) {
        if (f.subcmd == 0x42u) state_.brightness = f.payload[0];
        else if (f.subcmd == 0x43u) state_.contrast = f.payload[0];
      }
      break;
    }
    case 'R': {
      state_.rx_R++;
      if (f.board_id < 2 && f.subcmd < 32 && f.payload.size() >= 2) {
        state_.enc_ring[f.board_id][f.subcmd] = static_cast<std::uint16_t>(
            f.payload[0] | (f.payload[1] << 8));
      }
      break;
    }
    default:
      break;
  }
}

void SurfaceClient::run_loop() {
  std::uint8_t buf[4096];

  while (!stop_.load()) {
    Uart2FrameParser parser;
    sock_t fd = connect_surface_endpoint(sock_path_);
    if (fd == kBadSock) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }

#ifdef _WIN32
    DWORD tv_ms = 100;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&tv_ms), sizeof(tv_ms));
    DWORD snd_ms = 200;
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&snd_ms), sizeof(snd_ms));
#else
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 100000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    timeval stv{};
    stv.tv_sec = 0;
    stv.tv_usec = 200000;
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
#endif

    {
      std::lock_guard<std::mutex> lk(fd_mu_);
      fd_ = to_fd(fd);
    }
    {
      std::lock_guard<std::mutex> lk(state_mu_);
      state_.connected = true;
    }

    while (!stop_.load()) {
#ifdef _WIN32
      int n = ::recv(fd, reinterpret_cast<char*>(buf), static_cast<int>(sizeof(buf)), 0);
#else
      ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
      if (n > 0) {
        auto frames = parser.feed(buf, static_cast<std::size_t>(n));
        std::lock_guard<std::mutex> lk(state_mu_);
        state_.rx_bytes += static_cast<std::uint64_t>(n);
        for (const auto& f : frames) apply_frame_locked(f);
      } else if (n == 0) {
        break;
      } else {
        if (is_wouldblock_or_intr()) continue;
        break;
      }
    }

    {
      std::lock_guard<std::mutex> tlk(tx_mu_);
      std::lock_guard<std::mutex> lk(fd_mu_);
      if (from_fd(fd_) == fd) fd_ = -1;
      close_sock(fd);
    }
    {
      std::lock_guard<std::mutex> lk(state_mu_);
      state_.connected = false;
    }
    if (!stop_.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }
}

}  // namespace x32
