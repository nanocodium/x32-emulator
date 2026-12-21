#include "stagebox/aes50_link.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SockLen = int;
static bool g_wsa_ready = [] {
    WSADATA w{};
    return WSAStartup(MAKEWORD(2, 2), &w) == 0;
}();
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using SockLen = socklen_t;
#endif

namespace x32::stagebox {

namespace {

#ifdef _WIN32
constexpr intptr_t kBadSock = static_cast<intptr_t>(INVALID_SOCKET);
int last_sock_error() { return WSAGetLastError(); }
bool would_block(int err) { return err == WSAEWOULDBLOCK; }
#else
constexpr intptr_t kBadSock = -1;
int last_sock_error() { return errno; }
bool would_block(int err) { return err == EAGAIN || err == EWOULDBLOCK; }
#endif

void put_u16le(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
}
void put_u32le(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
    p[2] = static_cast<std::uint8_t>(v >> 16);
    p[3] = static_cast<std::uint8_t>(v >> 24);
}
std::uint16_t get_u16le(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (static_cast<unsigned>(p[1]) << 8));
}
std::uint32_t get_u32le(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

constexpr std::size_t kHdrBytes = 32;
constexpr std::size_t kAudioBytes = Aes50Link::kFrameSamples * Aes50Link::kChannels * sizeof(std::int32_t);
constexpr std::size_t kMaxAux = 96;
constexpr std::size_t kMaxPacket = kHdrBytes + kAudioBytes + kMaxAux;

std::int32_t float_to_q31(float v) {
    if (!std::isfinite(v)) return 0;
    v = std::max(-1.0f, std::min(1.0f, v));
    // AES50 carries 24-bit audio.  Keeping the low eight bits zero avoids
    // inventing resolution the link cannot carry.
    const std::int32_t q = static_cast<std::int32_t>(std::lrint(static_cast<double>(v) * 2147483648.0));
    return q & static_cast<std::int32_t>(0xffffff00u);
}

float q31_to_float(std::int32_t v) {
    return static_cast<float>(static_cast<double>(v) / 2147483648.0);
}

} // namespace

void Aes50Link::RxRing::reset() {
    rd.store(wr.load(std::memory_order_acquire), std::memory_order_release);
    prefilled = false;
}

std::size_t Aes50Link::RxRing::size() const {
    const std::size_t w = wr.load(std::memory_order_acquire);
    const std::size_t r = rd.load(std::memory_order_acquire);
    return w >= r ? w - r : 0;
}

void Aes50Link::RxRing::push_frames(const float* src, std::size_t n) {
    if (!src || n == 0) return;
    std::size_t w = wr.load(std::memory_order_relaxed);
    const std::size_t r = rd.load(std::memory_order_acquire);
    const std::size_t used = w - r;
    if (used + n > kCapFrames) {
        // Drop the oldest data, preserving the newest tail.  The normal cap
        // logic in pop_frames keeps this far below the physical capacity.
        rd.store(r + (used + n - kCapFrames), std::memory_order_release);
    }
    for (std::size_t i = 0; i < n; ++i) {
        std::memcpy(&data[((w + i) % kCapFrames) * kChannels], &src[i * kChannels],
                    kChannels * sizeof(float));
    }
    wr.store(w + n, std::memory_order_release);
}

std::size_t Aes50Link::RxRing::pop_frames(float* out, std::size_t n,
                                           std::atomic<std::uint64_t>& underruns) {
    if (!out || n == 0) return 0;
    std::size_t r = rd.load(std::memory_order_relaxed);
    const std::size_t w = wr.load(std::memory_order_acquire);
    std::size_t fill = w >= r ? w - r : 0;

    // The two ends are separate processes on an ordinary desktop scheduler, next to a game: wakeups
    // slip by several milliseconds.  Less buffer than that breaks the audio up continuously.
    constexpr std::size_t kPrefill = 480;    // 10 ms at 48 kHz
    constexpr std::size_t kHighWater = 1920; // 40 ms
    if (!prefilled) {
        if (fill < kPrefill) {
            std::memset(out, 0, n * kChannels * sizeof(float));
            return 0;
        }
        prefilled = true;
    }
    if (fill > kHighWater) {
        // Back to the target in one step.  Staying at the limit would cut a piece out on every read.
        r = w - kPrefill;
        fill = kPrefill;
    }
    const std::size_t got = std::min(n, fill);
    for (std::size_t i = 0; i < got; ++i) {
        std::memcpy(&out[i * kChannels], &data[((r + i) % kCapFrames) * kChannels],
                    kChannels * sizeof(float));
    }
    if (got < n) {
        underruns.fetch_add(1, std::memory_order_relaxed);
        std::memset(&out[got * kChannels], 0, (n - got) * kChannels * sizeof(float));
        prefilled = false;
    }
    rd.store(r + got, std::memory_order_release);
    return got;
}

Aes50Link::~Aes50Link() {
    close();
}

bool Aes50Link::parse_tcp_spec(const std::string& spec_in, std::string& host, int& port) {
    std::string s = spec_in;
    if (s.rfind("tcp://", 0) == 0) s = s.substr(6);
    else if (s.rfind("tcp:", 0) == 0) s = s.substr(4);
    const auto colon = s.rfind(':');
    if (colon == std::string::npos) return false;
    host = s.substr(0, colon);
    if (host.empty()) host = "127.0.0.1";
    port = std::atoi(s.substr(colon + 1).c_str());
    return port > 0 && port <= 65535;
}

void Aes50Link::close_socket(intptr_t fd) {
    if (fd == kBadSock) return;
#ifdef _WIN32
    closesocket(static_cast<SOCKET>(fd));
#else
    ::close(static_cast<int>(fd));
#endif
}

bool Aes50Link::set_nonblock(intptr_t fd, bool nb) {
#ifdef _WIN32
    u_long mode = nb ? 1u : 0u;
    return ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &mode) == 0;
#else
    int flags = ::fcntl(static_cast<int>(fd), F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(static_cast<int>(fd), F_SETFL,
                   nb ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK)) == 0;
#endif
}

int Aes50Link::wait_readable(intptr_t fd, int timeout_ms, bool write_too) {
#ifdef _WIN32
    fd_set rfds, wfds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    FD_SET(static_cast<SOCKET>(fd), &rfds);
    if (write_too) FD_SET(static_cast<SOCKET>(fd), &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return select(0, &rfds, write_too ? &wfds : nullptr, nullptr, &tv);
#else
    pollfd pfd{};
    pfd.fd = static_cast<int>(fd);
    pfd.events = POLLIN | (write_too ? POLLOUT : 0);
    return ::poll(&pfd, 1, timeout_ms);
#endif
}

bool Aes50Link::listen(const std::string& spec, std::string label) {
    std::string h;
    int p = 0;
    if (!parse_tcp_spec(spec, h, p)) return false;
    close();
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        host_ = h;
        port_ = p;
    }
    if (!label.empty()) label_ = std::move(label);
    server_mode_ = true;
    stop_.store(false, std::memory_order_release);
    enabled_.store(true, std::memory_order_release);
    ensure_thread();
    return true;
}

bool Aes50Link::connect_to(const std::string& spec, std::string label) {
    std::string h;
    int p = 0;
    if (!parse_tcp_spec(spec, h, p)) return false;
    if (!label.empty()) label_ = std::move(label);
    const bool was_enabled = enabled_.load(std::memory_order_acquire);
    if (was_enabled && server_mode_) return false;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        host_ = h;
        port_ = p;
    }
    if (was_enabled) {
        // A cable move is a new physical point-to-point link.  connect_to must not merely
        // update the reconnect target while leaving the old TCP peer attached.
        close_peer_socket(true);
        reset_audio_state();
    } else {
        server_mode_ = false;
        stop_.store(false, std::memory_order_release);
        enabled_.store(true, std::memory_order_release);
        ensure_thread();
    }
    return true;
}

void Aes50Link::disconnect_peer() {
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        host_.clear();
        port_ = 0;
    }
    close_peer_socket(true);
    reset_audio_state();
}

void Aes50Link::close() {
    enabled_.store(false, std::memory_order_release);
    stop_.store(true, std::memory_order_release);
    close_peer_socket(false);
    if (listen_fd_ != kBadSock) {
        close_socket(listen_fd_);
        listen_fd_ = kBadSock;
    }
    if (th_.joinable()) th_.join();
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        txq_.clear();
        tx_aux_pending_.clear();
    }
    rx_ring_.reset();
}

std::string Aes50Link::peer_spec() const {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    if (host_.empty() || port_ <= 0) return {};
    return host_ + ":" + std::to_string(port_);
}

void Aes50Link::push_tx_frame(const float* ch48) {
    if (!ch48 || !connected_.load(std::memory_order_acquire)) {
        tx_acc_pos_ = 0;
        return;
    }
    std::memcpy(&tx_acc_[tx_acc_pos_ * kChannels], ch48, kChannels * sizeof(float));
    ++tx_acc_pos_;
    if (tx_acc_pos_ < kFrameSamples) return;
    tx_acc_pos_ = 0;

    TxPacket pkt;
    pkt.seq = tx_seq_++;
    for (unsigned i = 0; i < kFrameSamples * kChannels; ++i) {
        pkt.samples[i] = float_to_q31(tx_acc_[i]);
    }
    {
        std::lock_guard<std::mutex> lk(tx_mu_);
        constexpr std::size_t kMaxAuxPending = 4096;
        const std::size_t naux = std::min<std::size_t>(kMaxAux, tx_aux_pending_.size());
        if (naux) {
            pkt.aux.assign(tx_aux_pending_.begin(), tx_aux_pending_.begin() + naux);
            tx_aux_pending_.erase(tx_aux_pending_.begin(), tx_aux_pending_.begin() + naux);
        }
        if (tx_aux_pending_.size() > kMaxAuxPending) {
            tx_aux_pending_.erase(tx_aux_pending_.begin(),
                                  tx_aux_pending_.end() - kMaxAuxPending);
        }
        constexpr std::size_t kMaxPackets = 64;
        if (txq_.size() >= kMaxPackets) txq_.pop_front();
        txq_.push_back(std::move(pkt));
    }
    {
        std::lock_guard<std::mutex> lk(stats_mu_);
        stats_.tx_frames += kFrameSamples;
        stats_.aux_tx_bytes += pkt.aux.size();
    }
}

std::size_t Aes50Link::pop_rx_frames(float* out, std::size_t n) {
    const std::size_t before = rx_underruns_atomic_.load(std::memory_order_relaxed);
    const std::size_t got = rx_ring_.pop_frames(out, n, rx_underruns_atomic_);
    const std::size_t after = rx_underruns_atomic_.load(std::memory_order_relaxed);
    if (after != before) {
        std::lock_guard<std::mutex> lk(stats_mu_);
        stats_.rx_underruns += after - before;
    }
    return got;
}

void Aes50Link::send_aux(const void* data, std::size_t len) {
    if (!data || len == 0) return;
    const auto* p = static_cast<const std::uint8_t*>(data);
    std::lock_guard<std::mutex> lk(tx_mu_);
    tx_aux_pending_.insert(tx_aux_pending_.end(), p, p + len);
}

std::size_t Aes50Link::poll_aux(void* data, std::size_t max_len) {
    if (!data || max_len == 0) return 0;
    std::lock_guard<std::mutex> lk(aux_mu_);
    const std::size_t n = std::min(max_len, rx_aux_pending_.size());
    if (n) {
        std::memcpy(data, rx_aux_pending_.data(), n);
        rx_aux_pending_.erase(rx_aux_pending_.begin(), rx_aux_pending_.begin() + n);
    }
    return n;
}

Aes50Link::Stats Aes50Link::stats() const {
    std::lock_guard<std::mutex> lk(stats_mu_);
    return stats_;
}

void Aes50Link::reset_stats() {
    std::lock_guard<std::mutex> lk(stats_mu_);
    stats_ = Stats{};
}

void Aes50Link::ensure_thread() {
    if (!th_.joinable()) th_ = std::thread([this] { thread_main(); });
}

void Aes50Link::thread_main() {
    while (!stop_.load(std::memory_order_acquire)) {
        if (!enabled_.load(std::memory_order_acquire)) break;
        if (sock_ == kBadSock) {
            if (server_mode_) {
                if (listen_fd_ == kBadSock && !open_listener()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    continue;
                }
                const int pr = wait_readable(listen_fd_, 100);
                if (pr > 0) {
                    intptr_t acc = ::accept(static_cast<int>(listen_fd_), nullptr, nullptr);
                    if (acc != kBadSock) {
                        int one = 1;
                        setsockopt(static_cast<int>(acc), IPPROTO_TCP, TCP_NODELAY,
                                   reinterpret_cast<const char*>(&one), sizeof(one));
                        set_nonblock(acc, true);
                        sock_ = acc;
                        rx_bytes_.clear();
                        rx_ring_.reset();
                        rx_seq_valid_ = false;
                        connected_.store(true, std::memory_order_release);
                        {
                            std::lock_guard<std::mutex> lk(stats_mu_);
                            ++stats_.connects;
                        }
                    }
                }
                continue;
            }

            std::string h;
            int p = 0;
            {
                std::lock_guard<std::mutex> lk(cfg_mu_);
                h = host_;
                p = port_;
            }
            if (h.empty() || p <= 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                continue;
            }
            if (!open_client()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
        }
        service_socket();
    }
    close_peer_socket(false);
    connected_.store(false, std::memory_order_release);
}

bool Aes50Link::open_listener() {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* res = nullptr;
    std::string h;
    int p = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        h = host_;
        p = port_;
    }
    const std::string ps = std::to_string(p);
    if (::getaddrinfo(h.c_str(), ps.c_str(), &hints, &res) != 0 || !res) return false;
    intptr_t fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd == kBadSock) {
        ::freeaddrinfo(res);
        return false;
    }
    int one = 1;
    setsockopt(static_cast<int>(fd), SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&one), sizeof(one));
    const bool ok = ::bind(static_cast<int>(fd), res->ai_addr, static_cast<SockLen>(res->ai_addrlen)) == 0 &&
                    ::listen(static_cast<int>(fd), 1) == 0;
    ::freeaddrinfo(res);
    if (!ok) {
        close_socket(fd);
        return false;
    }
    set_nonblock(fd, true);
    listen_fd_ = fd;
    return true;
}

bool Aes50Link::open_client() {
    std::string h;
    int p = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        h = host_;
        p = port_;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string ps = std::to_string(p);
    if (::getaddrinfo(h.c_str(), ps.c_str(), &hints, &res) != 0 || !res) return false;
    intptr_t fd = kBadSock;
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == kBadSock) continue;
        if (::connect(static_cast<int>(fd), ai->ai_addr, static_cast<SockLen>(ai->ai_addrlen)) == 0) break;
        close_socket(fd);
        fd = kBadSock;
    }
    ::freeaddrinfo(res);
    if (fd == kBadSock) return false;
    int one = 1;
    setsockopt(static_cast<int>(fd), IPPROTO_TCP, TCP_NODELAY,
               reinterpret_cast<const char*>(&one), sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(static_cast<int>(fd), SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    set_nonblock(fd, true);
    sock_ = fd;
    rx_bytes_.clear();
    rx_ring_.reset();
    rx_seq_valid_ = false;
    connected_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(stats_mu_);
        ++stats_.connects;
    }
    return true;
}

void Aes50Link::close_peer_socket(bool count_disconnect) {
    if (sock_ != kBadSock) {
        close_socket(sock_);
        sock_ = kBadSock;
        connected_.store(false, std::memory_order_release);
        if (count_disconnect) {
            std::lock_guard<std::mutex> lk(stats_mu_);
            ++stats_.disconnects;
        }
    }
}

void Aes50Link::reset_audio_state() {
    rx_ring_.reset();
    rx_bytes_.clear();
    rx_seq_valid_ = false;
    std::lock_guard<std::mutex> lk(tx_mu_);
    txq_.clear();
}

void Aes50Link::service_socket() {
    if (sock_ == kBadSock) return;
    flush_tx();
    const int pr = wait_readable(sock_, 0, false); // writable is nearly always true: asking for it never idles
    if (pr < 0) {
        close_peer_socket(true);
        return;
    }
    if (pr == 0) {
        // The virtual wire's quantum is 125 us.  A short sleep keeps an idle
        // loop from burning a core while still avoiding millisecond batching.
        std::this_thread::sleep_for(std::chrono::microseconds(150));
    }
    if (pr > 0) {
        std::uint8_t buf[8192];
#ifdef _WIN32
        const int n = ::recv(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(buf), sizeof(buf), 0);
        const int err = n < 0 ? last_sock_error() : 0;
#else
        const ssize_t n = ::recv(static_cast<int>(sock_), buf, sizeof(buf), 0);
        const int err = n < 0 ? last_sock_error() : 0;
#endif
        if (n == 0) {
            close_peer_socket(true);
            return;
        }
        if (n > 0) {
            rx_bytes_.insert(rx_bytes_.end(), buf, buf + n);
            parse_rx();
        } else if (!would_block(err)) {
            close_peer_socket(true);
            return;
        }
    }
    flush_tx();
}

bool Aes50Link::send_all(const void* data, std::size_t len) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    while (len > 0) {
#ifdef _WIN32
        const int n = ::send(static_cast<SOCKET>(sock_), reinterpret_cast<const char*>(p),
                             static_cast<int>(len), 0);
        const int err = n < 0 ? last_sock_error() : 0;
#else
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(static_cast<int>(sock_), p, len, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(static_cast<int>(sock_), p, len, 0);
#endif
        const int err = n < 0 ? last_sock_error() : 0;
#endif
        if (n > 0) {
            p += n;
            len -= static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) return false;
        if (would_block(err)) {
            wait_readable(sock_, 1, true);
            continue;
        }
        return false;
    }
    return true;
}

void Aes50Link::flush_tx() {
    if (sock_ == kBadSock) return;
    for (;;) {
        TxPacket pkt;
        {
            std::lock_guard<std::mutex> lk(tx_mu_);
            if (txq_.empty()) break;
            pkt = std::move(txq_.front());
            txq_.pop_front();
        }
        if (pkt.aux.size() > kMaxAux) pkt.aux.resize(kMaxAux);
        std::uint8_t raw[kMaxPacket];
        std::memset(raw, 0, kHdrBytes);
        put_u32le(raw + 0, kMagic);
        put_u16le(raw + 4, kVersion);
        put_u16le(raw + 6, 1); // audio frame
        put_u32le(raw + 8, pkt.seq);
        put_u32le(raw + 12, kFrameSamples);
        put_u32le(raw + 16, 48000);
        put_u32le(raw + 20, static_cast<std::uint32_t>(pkt.aux.size()));
        put_u32le(raw + 24, kChannels);
        put_u32le(raw + 28, 0);
        std::size_t at = kHdrBytes;
        for (std::int32_t v : pkt.samples) {
            put_u32le(raw + at, static_cast<std::uint32_t>(v));
            at += 4;
        }
        if (!pkt.aux.empty()) {
            std::memcpy(raw + at, pkt.aux.data(), pkt.aux.size());
            at += pkt.aux.size();
        }
        if (!send_all(raw, at)) {
            close_peer_socket(true);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(stats_mu_);
            ++stats_.tx_packets;
        }
    }
}

void Aes50Link::parse_rx() {
    for (;;) {
        if (rx_bytes_.size() < kHdrBytes) return;
        const std::uint32_t magic = get_u32le(rx_bytes_.data());
        const std::uint16_t version = get_u16le(rx_bytes_.data() + 4);
        const std::uint16_t type = get_u16le(rx_bytes_.data() + 6);
        if (magic != kMagic || version != kVersion || type != 1) {
            close_peer_socket(true);
            return;
        }
        const std::uint32_t seq = get_u32le(rx_bytes_.data() + 8);
        const std::uint32_t frames = get_u32le(rx_bytes_.data() + 12);
        const std::uint32_t rate = get_u32le(rx_bytes_.data() + 16);
        const std::uint32_t aux_len = get_u32le(rx_bytes_.data() + 20);
        const std::uint32_t channels = get_u32le(rx_bytes_.data() + 24);
        if (frames != kFrameSamples || rate != 48000 || channels != kChannels || aux_len > kMaxAux) {
            close_peer_socket(true);
            return;
        }
        const std::size_t total = kHdrBytes + kAudioBytes + aux_len;
        if (rx_bytes_.size() < total) return;

        if (rx_seq_valid_ && seq != rx_next_seq_) {
            std::uint64_t drop = static_cast<std::uint32_t>(seq - rx_next_seq_);
            std::lock_guard<std::mutex> lk(stats_mu_);
            stats_.rx_dropped += drop;
        }
        rx_next_seq_ = seq + 1;
        rx_seq_valid_ = true;

        float f32[kFrameSamples * kChannels];
        const std::uint8_t* p = rx_bytes_.data() + kHdrBytes;
        for (unsigned i = 0; i < kFrameSamples * kChannels; ++i) {
            f32[i] = q31_to_float(static_cast<std::int32_t>(get_u32le(p + i * 4)));
        }
        rx_ring_.push_frames(f32, kFrameSamples);
        if (aux_len) {
            std::lock_guard<std::mutex> lk(aux_mu_);
            constexpr std::size_t kMaxRxAux = 8192;
            rx_aux_pending_.insert(rx_aux_pending_.end(), p + kAudioBytes, p + kAudioBytes + aux_len);
            if (rx_aux_pending_.size() > kMaxRxAux) {
                rx_aux_pending_.erase(rx_aux_pending_.begin(), rx_aux_pending_.end() - kMaxRxAux);
            }
        }
        {
            std::lock_guard<std::mutex> lk(stats_mu_);
            ++stats_.rx_packets;
            stats_.rx_frames += kFrameSamples;
            stats_.aux_rx_bytes += aux_len;
        }
        rx_bytes_.erase(rx_bytes_.begin(), rx_bytes_.begin() + total);
    }
}

} // namespace x32::stagebox
