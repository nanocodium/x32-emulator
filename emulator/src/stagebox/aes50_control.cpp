#include "stagebox/aes50_control.h"
#include "stagebox/aes50_link.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SockHandle = SOCKET;
constexpr SockHandle kInvalidSock = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
using SockHandle = int;
constexpr SockHandle kInvalidSock = -1;
#endif

namespace x32::stagebox {
namespace {

using Clock = std::chrono::steady_clock;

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

std::uint32_t get_u32le(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

void checksum_packet(std::vector<std::uint8_t>& pkt) {
    const unsigned words = pkt.size() >= 2 ? pkt[1] : 0;
    if (pkt.size() < 8 || words < 2 || pkt.size() < words * 4) return;
    const std::uint32_t header = get_u32le(pkt.data() + 4);
    std::uint32_t ck = (header ^ (header >> 16)) & 0xffffu;
    for (unsigned i = 0; i < words - 2; ++i) {
        const std::uint32_t w = get_u32le(pkt.data() + 8 + i * 4);
        ck = (ck - ((w ^ (w >> 16)) & 0xffffu)) & 0xffffu;
    }
    ck ^= 0xffffu;
    pkt[2] = static_cast<std::uint8_t>(ck);
    pkt[3] = static_cast<std::uint8_t>(ck >> 8);
}

std::vector<std::uint8_t> packet_header(unsigned cmd, unsigned words, char device) {
    std::vector<std::uint8_t> pkt(words * 4, 0);
    pkt[0] = static_cast<std::uint8_t>(cmd);
    pkt[1] = static_cast<std::uint8_t>(words);
    pkt[4] = pkt[5] = pkt[6] = 0x20;
    pkt[7] = static_cast<std::uint8_t>(device);
    return pkt;
}

void osc_pad_string(std::vector<std::uint8_t>& out, const std::string& s) {
    out.insert(out.end(), s.begin(), s.end());
    out.push_back(0);
    while (out.size() & 3) out.push_back(0);
}

std::vector<std::uint8_t> osc_query_message(const std::string& path) {
    std::vector<std::uint8_t> out;
    osc_pad_string(out, path);
    osc_pad_string(out, ",");
    return out;
}

bool osc_decode_one(const std::uint8_t* data, std::size_t len,
                    std::string& path, double& value, bool& is_float) {
    if (!data || len < 8) return false;
    const void* z0 = std::memchr(data, 0, len);
    if (!z0) return false;
    const std::size_t e0 = static_cast<const std::uint8_t*>(z0) - data;
    path.assign(reinterpret_cast<const char*>(data), e0);
    std::size_t pos = (e0 + 4) & ~std::size_t(3);
    if (pos >= len) return false;
    const void* z1 = std::memchr(data + pos, 0, len - pos);
    if (!z1) return false;
    const std::size_t e1 = static_cast<const std::uint8_t*>(z1) - data;
    const std::string tags(reinterpret_cast<const char*>(data + pos), e1 - pos);
    pos = (e1 + 4) & ~std::size_t(3);
    if (tags.size() < 2 || tags[0] != ',' || pos + 4 > len) return false;
    std::uint32_t raw = (static_cast<std::uint32_t>(data[pos]) << 24) |
                        (static_cast<std::uint32_t>(data[pos + 1]) << 16) |
                        (static_cast<std::uint32_t>(data[pos + 2]) << 8) |
                        static_cast<std::uint32_t>(data[pos + 3]);
    if (tags[1] == 'f') {
        float f;
        std::memcpy(&f, &raw, 4);
        value = f;
        is_float = true;
        return true;
    }
    if (tags[1] == 'i') {
        value = static_cast<std::int32_t>(raw);
        is_float = false;
        return true;
    }
    return false;
}

bool set_nonblock(SockHandle fd) {
#ifdef _WIN32
    u_long mode = 1;
    return ::ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

void close_sock(SockHandle fd) {
    if (fd == kInvalidSock) return;
#ifdef _WIN32
    ::closesocket(fd);
#else
    ::close(fd);
#endif
}

} // namespace

namespace aes50ctrl {

unsigned s16_gain_index(float normalized) {
    if (!std::isfinite(normalized)) normalized = 0.0f;
    const float v = std::clamp(normalized, 0.0f, 1.0f);
    const unsigned step = static_cast<unsigned>(std::lround(v * 144.0f));
    const float db = -12.0f + static_cast<float>(step) * 0.5f;
    const int idx = static_cast<int>(std::lround((db + 2.5f) / 2.5f));
    return static_cast<unsigned>(std::clamp(idx, 0, 19));
}

std::vector<std::uint8_t> make_device_type_packet(char device, const std::array<char, 6>& headamp_groups) {
    auto pkt = packet_header(0x05, 4, device);
    for (unsigned i = 0; i < 6; ++i) pkt[8 + i] = static_cast<std::uint8_t>(headamp_groups[i]);
    pkt[14] = pkt[15] = 0;
    checksum_packet(pkt);
    return pkt;
}

std::vector<std::uint8_t> make_names_packet(char device, const std::string& name) {
    auto pkt = packet_header(0x10, 102, device);
    const std::size_t nlen = std::min<std::size_t>(name.size(), 15);
    std::memcpy(pkt.data() + 8, name.data(), nlen);
    pkt[24] = 0x02;
    for (unsigned i = 0; i < 48; ++i) {
        const std::string label = "IN " + std::to_string(i + 1);
        const std::size_t off = 25 + i * 8;
        const std::size_t n = std::min<std::size_t>(label.size(), 7);
        std::memcpy(pkt.data() + off, label.data(), n);
        pkt[off + 7] = 0x02;
    }
    pkt[407] = 0x0a;
    checksum_packet(pkt);
    return pkt;
}

std::vector<std::uint8_t> make_headamp_packet(char device,
    const std::array<float, 48>& normalized_gains,
    const std::array<bool, 48>& phantom) {
    auto pkt = packet_header(0x01, 15, device);
    for (unsigned i = 0; i < 48; ++i) {
        unsigned v = s16_gain_index(normalized_gains[i]);
        if (phantom[i]) v |= 0x80;
        pkt[8 + i] = static_cast<std::uint8_t>(v);
    }
    checksum_packet(pkt);
    return pkt;
}

std::vector<std::uint8_t> wrap_private_packet(const std::vector<std::uint8_t>& packet) {
    std::vector<std::uint8_t> out(8 + packet.size(), 0);
    put_u32le(out.data(), 0x43363153u);
    put_u16le(out.data() + 4, static_cast<std::uint16_t>(packet.size() / 4));
    std::memcpy(out.data() + 8, packet.data(), packet.size());
    return out;
}

} // namespace aes50ctrl

Aes50ControlPlane::Aes50ControlPlane(Options opts) : opts_(opts) {
    gains_.fill(0.0f);
    phantom_.fill(false);
    gain_valid_.fill(false);
}

Aes50ControlPlane::~Aes50ControlPlane() {
    stop();
}

bool Aes50ControlPlane::start() {
    if (!opts_.link || th_.joinable()) return false;
    stop_.store(false, std::memory_order_release);
    th_ = std::thread([this] { thread_main(); });
    return true;
}

void Aes50ControlPlane::stop() {
    stop_.store(true, std::memory_order_release);
    if (th_.joinable()) th_.join();
}

bool Aes50ControlPlane::running() const {
    return th_.joinable() && !stop_.load(std::memory_order_acquire);
}

void Aes50ControlPlane::send_wrapped(const std::vector<std::uint8_t>& packet, bool headamp) {
    const auto wrapped = aes50ctrl::wrap_private_packet(packet);
    opts_.link->send_aux(wrapped.data(), wrapped.size());
    tx_packets_.fetch_add(1, std::memory_order_relaxed);
    if (headamp) tx_headamp_packets_.fetch_add(1, std::memory_order_relaxed);
    if (opts_.verbose && packet.size() >= 8) {
        std::fprintf(stderr, "aes50-control: tx cmd=%02x words=%u", packet[0], packet[1]);
        if (packet[0] == 1 && packet.size() >= 24) {
            std::fprintf(stderr, " ha0-15=");
            for (unsigned i = 0; i < 16; ++i) std::fprintf(stderr, "%s%02x", i ? "," : "", packet[8 + i]);
        }
        std::fprintf(stderr, "\n");
    }
}

struct Aes50ControlPlane::OscClientState {
    SockHandle fd = kInvalidSock;
    sockaddr_storage target{};
    socklen_t target_len = 0;
    bool resolved = false;

    ~OscClientState() {
        close_sock(fd);
    }

    bool ensure(const std::string& host, int port) {
        if (resolved) return fd != kInvalidSock;
        resolved = true;
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        addrinfo* res = nullptr;
        const std::string port_s = std::to_string(port);
        if (::getaddrinfo(host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) return false;
        target_len = static_cast<socklen_t>(res->ai_addrlen);
        std::memcpy(&target, res->ai_addr, target_len);
        ::freeaddrinfo(res);
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd != kInvalidSock && !set_nonblock(fd)) {
            close_sock(fd);
            fd = kInvalidSock;
        }
        return fd != kInvalidSock;
    }
};

void Aes50ControlPlane::pump_osc_replies() {
    if (opts_.osc_host.empty() || opts_.osc_port <= 0) return;
    if (!osc_) osc_ = std::make_unique<OscClientState>();
    if (!osc_->ensure(opts_.osc_host, opts_.osc_port)) return;
    for (;;) {
        std::uint8_t buf[2048];
        const int n = static_cast<int>(::recv(osc_->fd, reinterpret_cast<char*>(buf), sizeof(buf), 0));
        if (n <= 0) break;
        std::string path;
        double value = 0.0;
        bool is_float = false;
        if (!osc_decode_one(buf, static_cast<std::size_t>(n), path, value, is_float)) continue;
        osc_replies_.fetch_add(1, std::memory_order_relaxed);
        unsigned logical = 0;
        char tail[16] = {};
        if (std::sscanf(path.c_str(), "/headamp/%3u/%15s", &logical, tail) == 2) {
            const bool phantom = std::strcmp(tail, "phantom") == 0;
            const bool gain = std::strcmp(tail, "gain") == 0;
            if ((phantom || gain) && logical >= opts_.osc_base &&
                logical < opts_.osc_base + std::min(opts_.channels, 48u)) {
                const unsigned ch = logical - opts_.osc_base;
                if (gain) {
                    const float nv = static_cast<float>(std::clamp(value, 0.0, 1.0));
                    if (!gain_valid_[ch] || std::fabs(gains_[ch] - nv) > 1e-7f) osc_dirty_ = true;
                    gains_[ch] = nv;
                    gain_valid_[ch] = true;
                } else {
                    const bool np = value >= 0.5;
                    if (phantom_[ch] != np) osc_dirty_ = true;
                    phantom_[ch] = np;
                }
            }
        }
    }
}

void Aes50ControlPlane::poll_osc() {
    if (opts_.osc_host.empty() || opts_.osc_port <= 0) return;
    if (!osc_) osc_ = std::make_unique<OscClientState>();
    if (!osc_->ensure(opts_.osc_host, opts_.osc_port)) return;
    const unsigned nch = std::min(opts_.channels, 48u);
    for (unsigned i = 0; i < nch; ++i) {
        const unsigned logical = opts_.osc_base + i;
        char path[64];
        std::snprintf(path, sizeof(path), "/headamp/%03u/gain", logical);
        const auto msg = osc_query_message(path);
        ::sendto(osc_->fd, reinterpret_cast<const char*>(msg.data()), static_cast<int>(msg.size()), 0,
                 reinterpret_cast<const sockaddr*>(&osc_->target), osc_->target_len);
        std::snprintf(path, sizeof(path), "/headamp/%03u/phantom", logical);
        const auto msg2 = osc_query_message(path);
        ::sendto(osc_->fd, reinterpret_cast<const char*>(msg2.data()), static_cast<int>(msg2.size()), 0,
                 reinterpret_cast<const sockaddr*>(&osc_->target), osc_->target_len);
    }
}

void Aes50ControlPlane::thread_main() {
    using namespace std::chrono_literals;
    const auto type_pkt = aes50ctrl::make_device_type_packet(opts_.device, {'0', '0', '0', '0', '0', '0'});
    const auto names_pkt = aes50ctrl::make_names_packet(opts_.device, "X32");
    bool was_connected = false;
    auto next_type = Clock::now();
    auto next_names = Clock::now();
    auto next_headamp = Clock::now();
    auto next_osc = Clock::now();
    auto last_tx = Clock::now() - 1s;
    while (!stop_.load(std::memory_order_acquire)) {
        const bool connected = opts_.link && opts_.link->connected();
        const auto now = Clock::now();
        if (connected && !was_connected) {
            next_type = now;
            next_names = now + 60ms;
            next_headamp = now + 120ms;
            next_osc = now;
            last_tx = now - 1s;
        }
        was_connected = connected;
        if (now >= next_osc) {
            poll_osc();
            next_osc = now + 100ms;
        }
        pump_osc_replies();
        if (connected && now - last_tx >= 60ms) {
            bool sent = false;
            if (now >= next_type) {
                send_wrapped(type_pkt, false);
                next_type = now + 2s;
                sent = true;
            } else if (now >= next_names) {
                send_wrapped(names_pkt, false);
                next_names = now + 5s;
                sent = true;
            } else if (osc_dirty_ || now >= next_headamp) {
                bool any = false;
                for (unsigned i = 0; i < std::min(opts_.channels, 48u); ++i) any = any || gain_valid_[i];
                if (any) {
                    send_wrapped(aes50ctrl::make_headamp_packet(opts_.device, gains_, phantom_), true);
                    osc_dirty_ = false;
                }
                next_headamp = now + 1s;
                sent = true;
            }
            if (sent) last_tx = now;
        }
        std::this_thread::sleep_for(4ms);
    }
}

} // namespace x32::stagebox
