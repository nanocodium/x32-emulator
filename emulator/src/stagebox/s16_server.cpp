#include "stagebox/s16_server.h"

#include "stagebox/aes50_link.h"
#include "stagebox/s16_core.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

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
static bool g_s16_wsa_ready = [] {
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
#include <sys/un.h>
#include <unistd.h>
using SockLen = socklen_t;
#endif

namespace x32::stagebox {

namespace {

constexpr int kBadSock = -1;
volatile std::sig_atomic_t g_s16_stop = 0;

void handle_s16_sig(int) {
    g_s16_stop = 1;
}

void close_sock(int fd) {
    if (fd == kBadSock) return;
#ifdef _WIN32
    closesocket(static_cast<SOCKET>(fd));
#else
    ::close(fd);
#endif
}

bool set_nonblock(int fd, bool nb) {
#ifdef _WIN32
    u_long mode = nb ? 1u : 0u;
    return ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &mode) == 0;
#else
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, nb ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK)) == 0;
#endif
}

int wait_sock(int fd, int timeout_ms, bool write_too = false) {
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
    pfd.fd = fd;
    pfd.events = POLLIN | (write_too ? POLLOUT : 0);
    return ::poll(&pfd, 1, timeout_ms);
#endif
}

bool parse_tcp_spec(const std::string& spec_in, std::string& host, int& port) {
    std::string s = spec_in;
    if (s.rfind("tcp://", 0) == 0) s = s.substr(6);
    else if (s.rfind("tcp:", 0) == 0) s = s.substr(4);
    const auto colon = s.rfind(':');
    if (colon == std::string::npos) {
        if (!s.empty()) {
            const int p = std::atoi(s.c_str());
            if (p > 0 && p <= 65535) {
                host = "127.0.0.1";
                port = p;
                return true;
            }
        }
        return false;
    }
    host = s.substr(0, colon);
    if (host.empty()) host = "127.0.0.1";
    port = std::atoi(s.substr(colon + 1).c_str());
    return port > 0 && port <= 65535;
}

int tcp_listener(const std::string& spec) {
    std::string host;
    int port = 0;
    if (!parse_tcp_spec(spec, host, port)) return kBadSock;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* res = nullptr;
    const std::string ps = std::to_string(port);
    if (::getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0 || !res) return kBadSock;
    int fd = static_cast<int>(::socket(res->ai_family, res->ai_socktype, res->ai_protocol));
    if (fd == kBadSock) {
        ::freeaddrinfo(res);
        return kBadSock;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    const bool ok = ::bind(fd, res->ai_addr, static_cast<SockLen>(res->ai_addrlen)) == 0 &&
                    ::listen(fd, 4) == 0;
    ::freeaddrinfo(res);
    if (!ok) {
        close_sock(fd);
        return kBadSock;
    }
    set_nonblock(fd, true);
    return fd;
}

int tcp_connect(const std::string& spec) {
    std::string host;
    int port = 0;
    if (!parse_tcp_spec(spec, host, port)) return kBadSock;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string ps = std::to_string(port);
    if (::getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0 || !res) return kBadSock;
    int fd = kBadSock;
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        fd = static_cast<int>(::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
        if (fd == kBadSock) continue;
        if (::connect(fd, ai->ai_addr, static_cast<SockLen>(ai->ai_addrlen)) == 0) break;
        close_sock(fd);
        fd = kBadSock;
    }
    ::freeaddrinfo(res);
    return fd;
}

bool send_all(int fd, const void* data, std::size_t len) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    while (len > 0) {
#ifdef _WIN32
        const int n = ::send(static_cast<SOCKET>(fd), reinterpret_cast<const char*>(p),
                             static_cast<int>(len), 0);
        const int err = n < 0 ? WSAGetLastError() : 0;
#else
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(fd, p, len, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(fd, p, len, 0);
#endif
        const int err = n < 0 ? errno : 0;
#endif
        if (n > 0) {
            p += n;
            len -= static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) return false;
#ifdef _WIN32
        if (err == WSAEINTR || err == WSAEWOULDBLOCK) {
#else
        if (err == EINTR || err == EAGAIN || err == EWOULDBLOCK) {
#endif
            wait_sock(fd, 20, true);
            continue;
        }
        return false;
    }
    return true;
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

short float_to_s16(float v) {
    if (!std::isfinite(v)) return 0;
    v = std::clamp(v, -1.0f, 1.0f);
    return static_cast<short>(std::lrintf(v * 32767.0f));
}
float s16_to_float(std::int16_t v) {
    return static_cast<float>(v) * (1.0f / 32768.0f);
}

// ---------------------------------------------------------------------------
// S16 PCM bridge: 16 analog XLR inputs in, 42 output taps back.
// Header is u32le magic,seq,frames,channels followed by interleaved s16le.
// Output channel order: XLR 1-8, ADAT 1-16, ULTRANET/P16 1-16, phones L/R.
// ---------------------------------------------------------------------------
class S16PcmServer {
public:
    static constexpr std::uint32_t kMagic = 0x50363153u; // bytes 'S','1','6','P'
    static constexpr unsigned kFrameSamples = 960;
    static constexpr unsigned kInChannels = 16;
    static constexpr unsigned kOutChannels = 42;

    struct InputRing {
        static constexpr std::size_t kCap = 8192;
        float data[kCap * kInChannels] = {};
        std::atomic<std::size_t> wr{0};
        std::atomic<std::size_t> rd{0};
        std::atomic<std::uint64_t> underruns{0};
        bool primed = false;

        std::size_t size() const {
            const std::size_t w = wr.load(std::memory_order_acquire);
            const std::size_t r = rd.load(std::memory_order_acquire);
            return w >= r ? w - r : 0;
        }
        void reset() {
            rd.store(wr.load(std::memory_order_acquire), std::memory_order_release);
            primed = false;
        }
        void push(const float* src, std::size_t n) {
            std::size_t w = wr.load(std::memory_order_relaxed);
            const std::size_t r = rd.load(std::memory_order_acquire);
            if (w - r + n > kCap) rd.store(r + (w - r + n - kCap), std::memory_order_release);
            for (std::size_t i = 0; i < n; ++i) {
                std::memcpy(&data[((w + i) % kCap) * kInChannels], &src[i * kInChannels],
                            kInChannels * sizeof(float));
            }
            wr.store(w + n, std::memory_order_release);
        }
        void pop(float* dst, std::size_t n) {
            std::size_t r = rd.load(std::memory_order_relaxed);
            const std::size_t w = wr.load(std::memory_order_acquire);
            std::size_t fill = w >= r ? w - r : 0;
            // The client sends 960 frames every 20 ms, so the target has to be more than one packet.
            constexpr std::size_t kPrefill = 1440;   // 30 ms
            constexpr std::size_t kHighWater = 3840; // 80 ms
            if (!primed) {
                if (fill < kPrefill) {
                    std::memset(dst, 0, n * kInChannels * sizeof(float));
                    return;
                }
                primed = true;
            }
            if (fill > kHighWater) {
                r = w - kPrefill;
                fill = kPrefill;
            }
            const std::size_t got = std::min(n, fill);
            for (std::size_t i = 0; i < got; ++i) {
                std::memcpy(&dst[i * kInChannels], &data[((r + i) % kCap) * kInChannels],
                            kInChannels * sizeof(float));
            }
            if (got < n) {
                std::memset(&dst[got * kInChannels], 0, (n - got) * kInChannels * sizeof(float));
                underruns.fetch_add(1, std::memory_order_relaxed);
                primed = false;
            }
            rd.store(r + got, std::memory_order_release);
        }
    };

    ~S16PcmServer() { stop(); }

    bool start(const std::string& spec, std::string* err = nullptr) {
        stop();
        listen_fd_ = tcp_listener(spec);
        if (listen_fd_ == kBadSock) {
            if (err) *err = "cannot listen on " + spec;
            return false;
        }
        stop_.store(false, std::memory_order_release);
        th_ = std::thread([this] { run(); });
        return true;
    }

    void stop() {
        stop_.store(true, std::memory_order_release);
        if (listen_fd_ != kBadSock) {
            close_sock(listen_fd_);
            listen_fd_ = kBadSock;
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (client_ != kBadSock) {
                close_sock(client_);
                client_ = kBadSock;
            }
        }
        if (th_.joinable()) th_.join();
        connected_.store(false, std::memory_order_release);
        input_.reset();
    }

    bool connected() const { return connected_.load(std::memory_order_acquire); }
    InputRing& input() { return input_; }

    void push_output_block(const std::int16_t* interleaved_960x42) {
        if (!connected_.load(std::memory_order_acquire)) return;
        std::lock_guard<std::mutex> lk(out_mu_);
        constexpr std::size_t kMaxBlocks = 4;
        if (outq_.size() >= kMaxBlocks) outq_.pop_front();
        auto& block = outq_.emplace_back();
        std::memcpy(block.data(), interleaved_960x42, block.size() * sizeof(std::int16_t));
    }

    std::uint64_t rx_packets() const { return rx_packets_.load(std::memory_order_relaxed); }
    std::uint64_t tx_packets() const { return tx_packets_.load(std::memory_order_relaxed); }

private:
    using OutBlock = std::array<std::int16_t, kFrameSamples * kOutChannels>;

    void run() {
        std::vector<std::uint8_t> inbuf;
        while (!stop_.load(std::memory_order_acquire)) {
            int fd;
            {
                std::lock_guard<std::mutex> lk(mu_);
                fd = client_;
            }
            if (fd == kBadSock) {
                if (listen_fd_ != kBadSock && wait_sock(listen_fd_, 50) > 0) {
                    int acc = static_cast<int>(::accept(listen_fd_, nullptr, nullptr));
                    if (acc != kBadSock) {
                        int one = 1;
                        setsockopt(acc, IPPROTO_TCP, TCP_NODELAY,
                                   reinterpret_cast<const char*>(&one), sizeof(one));
                        set_nonblock(acc, true);
                        std::lock_guard<std::mutex> lk(mu_);
                        if (client_ != kBadSock) close_sock(client_);
                        client_ = acc;
                        connected_.store(true, std::memory_order_release);
                        input_.reset();
                        {
                            std::lock_guard<std::mutex> out_lk(out_mu_);
                            outq_.clear();
                        }
                        inbuf.clear();
                        rx_seq_valid_ = false;
                    }
                }
                continue;
            }

            flush_output(fd);
            const int pr = wait_sock(fd, 1, false); // not "writable": that is nearly always true and spins a core
            if (pr > 0) {
                std::uint8_t buf[16384];
#ifdef _WIN32
                const int n = ::recv(static_cast<SOCKET>(fd), reinterpret_cast<char*>(buf), sizeof(buf), 0);
#else
                const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
                if (n == 0) {
                    disconnect_client();
                    continue;
                }
                if (n > 0) {
                    inbuf.insert(inbuf.end(), buf, buf + n);
                    parse_input(inbuf);
                } else {
#ifdef _WIN32
                    const int err = WSAGetLastError();
                    if (err != WSAEWOULDBLOCK && err != WSAEINTR) {
#else
                    const int err = errno;
                    if (err != EAGAIN && err != EWOULDBLOCK && err != EINTR) {
#endif
                        disconnect_client();
                        continue;
                    }
                }
            }
            flush_output(fd);
        }
    }

    void disconnect_client() {
        std::lock_guard<std::mutex> lk(mu_);
        if (client_ != kBadSock) close_sock(client_);
        client_ = kBadSock;
        connected_.store(false, std::memory_order_release);
        input_.reset();
    }

    void parse_input(std::vector<std::uint8_t>& inbuf) {
        constexpr std::size_t kHdr = 16;
        for (;;) {
            if (inbuf.size() < kHdr) return;
            const std::uint32_t magic = get_u32le(inbuf.data());
            const std::uint32_t frames = get_u32le(inbuf.data() + 8);
            const std::uint32_t channels = get_u32le(inbuf.data() + 12);
            if (magic != kMagic || frames == 0 || frames > 2048 || channels != kInChannels) {
                disconnect_client();
                inbuf.clear();
                return;
            }
            const std::size_t payload = frames * channels * 2;
            if (inbuf.size() < kHdr + payload) return;
            std::vector<float> f32(frames * kInChannels);
            const std::uint8_t* p = inbuf.data() + kHdr;
            for (std::size_t i = 0; i < frames * kInChannels; ++i) {
                const std::uint16_t u = static_cast<std::uint16_t>(p[i * 2] | (p[i * 2 + 1] << 8));
                f32[i] = s16_to_float(static_cast<std::int16_t>(u));
            }
            input_.push(f32.data(), frames);
            rx_packets_.fetch_add(1, std::memory_order_relaxed);
            inbuf.erase(inbuf.begin(), inbuf.begin() + kHdr + payload);
        }
    }

    void flush_output(int fd) {
        for (;;) {
            OutBlock block;
            {
                std::lock_guard<std::mutex> lk(out_mu_);
                if (outq_.empty()) return;
                block = outq_.front();
                outq_.pop_front();
            }
            std::uint8_t packet[16 + kFrameSamples * kOutChannels * 2];
            put_u32le(packet + 0, kMagic);
            put_u32le(packet + 4, tx_seq_++);
            put_u32le(packet + 8, kFrameSamples);
            put_u32le(packet + 12, kOutChannels);
            std::uint8_t* p = packet + 16;
            for (std::int16_t v : block) {
                const std::uint16_t u = static_cast<std::uint16_t>(v);
                *p++ = static_cast<std::uint8_t>(u);
                *p++ = static_cast<std::uint8_t>(u >> 8);
            }
            if (!send_all(fd, packet, sizeof(packet))) {
                disconnect_client();
                return;
            }
            tx_packets_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    int listen_fd_ = kBadSock;
    int client_ = kBadSock;
    mutable std::mutex mu_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::thread th_;
    InputRing input_;
    std::mutex out_mu_;
    std::deque<OutBlock> outq_;
    std::uint32_t tx_seq_ = 0;
    bool rx_seq_valid_ = false;
    std::atomic<std::uint64_t> rx_packets_{0};
    std::atomic<std::uint64_t> tx_packets_{0};
};

class S16FpgaBridgeServer;
class S16HeadampClient;

struct SharedState {
    S16Core core;
    std::mutex core_mu;
    Aes50Link aes_a{"s16-aes50a"};
    Aes50Link aes_b{"s16-aes50b"};
    std::atomic<bool> quit{false};
    bool verbose = false;
    S16FpgaBridgeServer* fpga_bridge = nullptr;
    S16HeadampClient* headamp = nullptr;
};


// ---------------------------------------------------------------------------
// FPGA register bridge used when the genuine STM32 firmware runs in QEMU.
// QEMU performs the firmware's bit-banged FPGA transactions and forwards them
// as fixed 12-byte messages: op(1 write, 2 read), addr32, value32.  Reads are
// answered synchronously with op 3.  This is control-plane traffic only; the
// audio fabric remains in this process, so IPC is not in the sample path.
// ---------------------------------------------------------------------------
class S16FpgaBridgeServer {
public:
    static constexpr unsigned kPortCount = 2;
    static constexpr unsigned kFpgaRegCount = 0x60001;
    static constexpr std::uint32_t kAuxMagic = 0x43363153u; // bytes 'S','1','6','C'
    static constexpr unsigned kMaxPacketWords = 128;

    explicit S16FpgaBridgeServer(SharedState& sh) : sh_(sh), regs_(kFpgaRegCount, 0) {
        regs_[0x10] = 0x80030002u;
    }
    ~S16FpgaBridgeServer() { stop(); }

    bool start(const std::string& path, std::string* err = nullptr) {
        stop();
        std::string tcp_host;
        int tcp_port = 0;
        if (path.rfind("tcp:", 0) == 0 && parse_tcp_spec(path, tcp_host, tcp_port)) {
            // Loopback TCP: the only choice on Windows, and free of the socket path length limit.
            listen_fd_ = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
            sockaddr_in in{};
            in.sin_family = AF_INET;
            in.sin_port = htons(static_cast<std::uint16_t>(tcp_port));
            if (listen_fd_ == kBadSock || ::inet_pton(AF_INET, tcp_host.c_str(), &in.sin_addr) != 1 ||
                ::bind(listen_fd_, reinterpret_cast<sockaddr*>(&in), sizeof(in)) != 0 ||
                ::listen(listen_fd_, 1) != 0) {
                close_sock(listen_fd_);
                listen_fd_ = kBadSock;
                if (err) *err = "cannot listen on FPGA bridge port";
                return false;
            }
            stop_.store(false, std::memory_order_release);
            th_ = std::thread([this] { accept_loop(); });
            return true;
        }
#ifdef _WIN32
        if (err) *err = "the FPGA bridge needs tcp:HOST:PORT on Windows";
        return false;
#else
        if (path.size() >= sizeof(sockaddr_un::sun_path)) {
            if (err) *err = "FPGA bridge path is too long";
            return false;
        }
        ::unlink(path.c_str());
        listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            if (err) *err = "cannot create FPGA bridge socket";
            return false;
        }
        sockaddr_un un{};
        un.sun_family = AF_UNIX;
        std::strcpy(un.sun_path, path.c_str());
        if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&un), sizeof(un)) != 0 ||
            ::listen(listen_fd_, 1) != 0) {
            close_sock(listen_fd_);
            listen_fd_ = kBadSock;
            if (err) *err = "cannot listen on FPGA bridge socket";
            return false;
        }
        path_ = path;
        stop_.store(false, std::memory_order_release);
        th_ = std::thread([this] { accept_loop(); });
        return true;
#endif
    }

    void stop() {
        stop_.store(true, std::memory_order_release);
        if (client_fd_ != kBadSock) {
#ifdef _WIN32
            ::shutdown(static_cast<SOCKET>(client_fd_), SD_BOTH);
#else
            ::shutdown(client_fd_, SHUT_RDWR);
#endif
        }
        if (listen_fd_ != kBadSock) {
            close_sock(listen_fd_);
            listen_fd_ = kBadSock;
        }
        if (th_.joinable()) th_.join();
#ifndef _WIN32
        if (!path_.empty()) ::unlink(path_.c_str());
#endif
    }

    bool connected() const { return connected_.load(std::memory_order_acquire); }
    std::uint64_t rx_messages() const { return rx_messages_.load(std::memory_order_relaxed); }
    std::uint64_t tx_packets() const { return tx_packets_.load(std::memory_order_relaxed); }
    std::uint64_t rx_packets() const { return rx_packets_.load(std::memory_order_relaxed); }
    std::uint64_t rx_drops() const { return rx_drops_.load(std::memory_order_relaxed); }
    std::uint64_t rx_status_reads() const { return rx_status_reads_.load(std::memory_order_relaxed); }
    std::uint64_t rx_data_reads() const { return rx_data_reads_.load(std::memory_order_relaxed); }
    std::uint64_t rx_clear_writes() const { return rx_clear_writes_.load(std::memory_order_relaxed); }

    /** Poll emulator-private AES50 auxiliary byte streams and publish complete
     * control packets into the FPGA receive mailboxes. */
    void poll_aux() {
        for (unsigned port = 0; port < 2; ++port) {
            Aes50Link& link = port == 0 ? sh_.aes_a : sh_.aes_b;
            std::uint8_t buf[4096];
            const std::size_t n = link.poll_aux(buf, sizeof(buf));
            if (!n) continue;
            auto& pending = aux_pending_[port];
            pending.insert(pending.end(), buf, buf + n);
            if (pending.size() > 16384) {
                pending.erase(pending.begin(), pending.end() - 8192);
            }
            parse_aux(port, pending);
        }
    }

private:
    struct PortState {
        mutable std::mutex mu;
        std::array<std::uint32_t, 0x200> tx{};
        std::array<std::uint32_t, 2> tx_len{};
        std::array<std::array<std::uint32_t, 0x100>, 2> rx{};
        std::array<bool, 2> rx_full{false, false};
    };

    static bool recv_all(int fd, void* data, std::size_t len) {
        auto* p = static_cast<std::uint8_t*>(data);
        while (len) {
#ifdef _WIN32
            const int n = ::recv(static_cast<SOCKET>(fd), reinterpret_cast<char*>(p), static_cast<int>(len), 0);
#else
            const ssize_t n = ::recv(fd, p, len, 0);
#endif
            if (n > 0) {
                p += n;
                len -= static_cast<std::size_t>(n);
                continue;
#ifdef _WIN32
            } else if (n < 0 && WSAGetLastError() == WSAEINTR) {
                continue;
#endif
            } else if (n < 0 && errno == EINTR) {
                continue;
            }
            return false;
        }
        return true;
    }

    void accept_loop() {
        while (!stop_.load(std::memory_order_acquire)) {
            const int pr = wait_sock(listen_fd_, 100);
            if (pr <= 0) continue;
            int fd = static_cast<int>(::accept(listen_fd_, nullptr, nullptr));
            if (fd == kBadSock) continue;
            set_nonblock(fd, false); // Windows hands on the listener's non-blocking mode; Linux does not
            int one = 1; // every register read waits for its answer; harmless on a UNIX socket
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
            if (client_fd_ != kBadSock) close_sock(client_fd_);
            client_fd_ = fd;
            connected_.store(true, std::memory_order_release);
            client_loop(fd);
            connected_.store(false, std::memory_order_release);
            if (client_fd_ == fd) client_fd_ = kBadSock;
            close_sock(fd);
        }
    }

    void client_loop(int fd) {
        while (!stop_.load(std::memory_order_acquire) && !sh_.quit.load(std::memory_order_acquire)) {
            std::uint8_t msg[12];
            if (!recv_all(fd, msg, sizeof(msg))) break;
            rx_messages_.fetch_add(1, std::memory_order_relaxed);
            std::uint32_t addr = 0;
            std::uint32_t value = 0;
            std::memcpy(&addr, msg + 4, 4);
            std::memcpy(&value, msg + 8, 4);
            if (msg[0] == 1) {
                handle_write(addr, value);
            } else if (msg[0] == 2) {
                const std::uint32_t r = handle_read(addr);
                std::uint8_t out[12] = {};
                out[0] = 3;
                std::memcpy(out + 4, &addr, 4);
                std::memcpy(out + 8, &r, 4);
                if (!send_all(fd, out, sizeof(out))) break;
            }
        }
    }

    static unsigned port_from_addr(std::uint32_t addr) {
        return (addr >= 0x50000 && addr < 0x60000) ? 1u : 0u;
    }

    void handle_write(std::uint32_t addr, std::uint32_t value) {
        if (addr < kFpgaRegCount) {
            std::lock_guard<std::mutex> lk(regs_mu_);
            regs_[addr] = value;
        }

        const std::uint32_t base = addr & 0xffff0000u;
        if (base != 0x40000 && base != 0x50000) return;
        const unsigned port = port_from_addr(addr);
        const std::uint32_t rel = addr - base;
        PortState& ps = ports_[port];

        if (rel < 0x200) {
            std::lock_guard<std::mutex> lk(ps.mu);
            ps.tx[rel] = value;
            return;
        }
        if (rel == 0x1001 || rel == 0x1002) {
            std::lock_guard<std::mutex> lk(ps.mu);
            ps.tx_len[rel - 0x1001] = value;
            return;
        }
        if (rel == 0x1000) {
            std::vector<std::vector<std::uint32_t>> to_send;
            {
                std::lock_guard<std::mutex> lk(ps.mu);
                for (unsigned slot = 0; slot < 2; ++slot) {
                    if (!(value & (1u << slot))) continue;
                    const unsigned bytes = std::min<unsigned>(ps.tx_len[slot], 0x200 * 4);
                    const unsigned words = std::min<unsigned>(bytes / 4, kMaxPacketWords);
                    if (words >= 2) {
                        std::vector<std::uint32_t> packet(words);
                        const unsigned off = slot * 0x100;
                        for (unsigned i = 0; i < words; ++i) packet[i] = ps.tx[off + i];
                        to_send.push_back(std::move(packet));
                    }
                }
            }
            for (const auto& packet : to_send) send_control_packet(port, packet);
            return;
        }
        if (rel == 0x3002) {
            rx_clear_writes_.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(ps.mu);
            if (value & 1) ps.rx_full[0] = false;
            if (value & 2) ps.rx_full[1] = false;
        }
    }

    std::uint32_t handle_read(std::uint32_t addr) {
        if (addr == 0x10) return 0x80030002u;
        // Bit 3: nothing on AES50 B. Without it the firmware keeps announcing a stage box that was unplugged there.
        if (addr == 0xF) return sh_.aes_b.connected() ? 0u : 8u;

        const std::uint32_t base = addr & 0xffff0000u;
        if (base == 0x40000 || base == 0x50000) {
            const unsigned port = port_from_addr(addr);
            const std::uint32_t rel = addr - base;
            PortState& ps = ports_[port];
            if (rel == 0x1000) return 0;       // TX buffers are never back-pressured.
            if (rel == 0x1003) return 0;       // Always select TX buffer zero.
            if (rel == 0x3002) {
                rx_status_reads_.fetch_add(1, std::memory_order_relaxed);
                std::lock_guard<std::mutex> lk(ps.mu);
                return (ps.rx_full[0] ? 1u : 0u) | (ps.rx_full[1] ? 2u : 0u);
            }
            if (rel >= 0x2000 && rel < 0x2200) {
                const unsigned read_no = static_cast<unsigned>(rx_data_reads_.fetch_add(1, std::memory_order_relaxed) + 1);
                const unsigned slot = (rel - 0x2000) / 0x100;
                const unsigned idx = (rel - 0x2000) % 0x100;
                std::uint32_t v = 0;
                {
                    std::lock_guard<std::mutex> lk(ps.mu);
                    v = ps.rx[slot][idx];
                }
                static const bool debug_ctrl = std::getenv("S16_DEBUG_CTRL") != nullptr;
                if (debug_ctrl && read_no < 180) {
                    std::fprintf(stderr, "s16-fpga rxread %u port=%u slot=%u idx=%u v=%08x\n",
                                 read_no, port, slot, idx, v);
                }
                return v;
            }
        }

        if (addr < kFpgaRegCount) {
            std::lock_guard<std::mutex> lk(regs_mu_);
            return regs_[addr];
        }
        return 0;
    }

    void send_control_packet(unsigned port, const std::vector<std::uint32_t>& words) {
        if (words.empty() || words.size() > kMaxPacketWords) return;
        std::vector<std::uint8_t> bytes(8 + words.size() * 4);
        put_u32le(bytes.data(), kAuxMagic);
        bytes[4] = static_cast<std::uint8_t>(words.size());
        bytes[5] = static_cast<std::uint8_t>(words.size() >> 8);
        bytes[6] = 0;
        bytes[7] = 0;
        for (unsigned i = 0; i < words.size(); ++i) {
            put_u32le(bytes.data() + 8 + i * 4, words[i]);
        }
        Aes50Link& link = port == 0 ? sh_.aes_a : sh_.aes_b;
        link.send_aux(bytes.data(), bytes.size());
        tx_packets_.fetch_add(1, std::memory_order_relaxed);
    }

    void parse_aux(unsigned port, std::vector<std::uint8_t>& pending) {
        for (;;) {
            if (pending.size() < 8) return;
            if (get_u32le(pending.data()) != kAuxMagic) {
                pending.erase(pending.begin());
                continue;
            }
            const unsigned words = pending[4] | (static_cast<unsigned>(pending[5]) << 8);
            if (!words || words > kMaxPacketWords) {
                pending.erase(pending.begin());
                continue;
            }
            const std::size_t total = 8 + words * 4;
            if (pending.size() < total) return;
            std::vector<std::uint32_t> packet(words);
            for (unsigned i = 0; i < words; ++i) {
                packet[i] = get_u32le(pending.data() + 8 + i * 4);
            }
            pending.erase(pending.begin(), pending.begin() + total);
            enqueue_rx_packet(port, packet);
        }
    }

    void enqueue_rx_packet(unsigned port, const std::vector<std::uint32_t>& words) {
        static const bool debug_ctrl = std::getenv("S16_DEBUG_CTRL") != nullptr;
        if (debug_ctrl && words.size() >= 2) {
            const std::uint32_t w0 = words[0];
            std::fprintf(stderr,
                         "s16-fpga ctrl rx port=%u words=%u cmd=%02x len=%u ck=%04x hdr=%08x payload0=%08x\n",
                         port, static_cast<unsigned>(words.size()), w0 & 0xffu,
                         (w0 >> 8) & 0xffu, (w0 >> 16) & 0xffffu, words[1],
                         words.size() > 2 ? words[2] : 0);
        }
        PortState& ps = ports_[port];
        std::lock_guard<std::mutex> lk(ps.mu);
        unsigned slot = 2;
        if (!ps.rx_full[0]) slot = 0;
        else if (!ps.rx_full[1]) slot = 1;
        if (slot == 2) {
            rx_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ps.rx[slot].fill(0);
        const unsigned n = std::min<unsigned>(words.size(), 0x100);
        for (unsigned i = 0; i < n; ++i) ps.rx[slot][i] = words[i];
        ps.rx_full[slot] = true;
        rx_packets_.fetch_add(1, std::memory_order_relaxed);
    }

    SharedState& sh_;
    std::vector<std::uint32_t> regs_;
    std::mutex regs_mu_;
    std::array<PortState, 2> ports_{};
    std::array<std::vector<std::uint8_t>, 2> aux_pending_;
    int listen_fd_ = kBadSock;
    int client_fd_ = kBadSock;
    std::string path_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::thread th_;
    std::atomic<std::uint64_t> rx_messages_{0};
    std::atomic<std::uint64_t> tx_packets_{0};
    std::atomic<std::uint64_t> rx_packets_{0};
    std::atomic<std::uint64_t> rx_drops_{0};
    std::atomic<std::uint64_t> rx_status_reads_{0};
    std::atomic<std::uint64_t> rx_data_reads_{0};
    std::atomic<std::uint64_t> rx_clear_writes_{0};
};

// ---------------------------------------------------------------------------
// Head-amplifier control tap.  The genuine MCU emits the real two-bank serial
// headamp protocol on USART2.  QEMU exposes that USART as a TCP endpoint; this
// client parses the gain/phantom frames and applies them to the analog front
// end of the functional audio fabric.
// ---------------------------------------------------------------------------
class S16HeadampClient {
public:
    explicit S16HeadampClient(SharedState& sh) : sh_(sh) {}
    ~S16HeadampClient() { stop(); }

    bool start(const std::string& spec) {
        if (!parse_tcp_spec(spec, host_, port_)) return false;
        spec_ = spec;
        stop_.store(false, std::memory_order_release);
        th_ = std::thread([this] { loop(); });
        return true;
    }

    void stop() {
        stop_.store(true, std::memory_order_release);
        if (th_.joinable()) th_.join();
    }

    bool connected() const { return connected_.load(std::memory_order_acquire); }
    std::uint64_t gain_commands() const { return gain_commands_.load(std::memory_order_relaxed); }

    std::string gain_indices_csv() const {
        std::lock_guard<std::mutex> lk(state_mu_);
        std::ostringstream o;
        for (unsigned i = 0; i < gain_indices_.size(); ++i) {
            if (i) o << ',';
            o << static_cast<unsigned>(gain_indices_[i]);
        }
        return o.str();
    }

    std::string phantom_csv() const {
        std::lock_guard<std::mutex> lk(state_mu_);
        std::ostringstream o;
        for (unsigned i = 0; i < phantoms_.size(); ++i) {
            if (i) o << ',';
            o << (phantoms_[i] ? 1 : 0);
        }
        return o.str();
    }

private:
    void loop() {
        while (!stop_.load(std::memory_order_acquire) && !sh_.quit.load(std::memory_order_acquire)) {
            int fd = tcp_connect(spec_);
            if (fd == kBadSock) {
                std::this_thread::sleep_for(std::chrono::milliseconds(400));
                continue;
            }
            connected_.store(true, std::memory_order_release);
            std::string pending;
            char buf[512];
            while (!stop_.load(std::memory_order_acquire) && !sh_.quit.load(std::memory_order_acquire)) {
#ifdef _WIN32
                const int n = ::recv(static_cast<SOCKET>(fd), buf, sizeof(buf), 0);
#else
                const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
                if (n <= 0) break;
                pending.append(buf, buf + n);
                parse_pending(pending);
                if (pending.size() > 1024) pending.erase(0, pending.size() - 256);
            }
            connected_.store(false, std::memory_order_release);
            close_sock(fd);
        }
    }

    void parse_pending(std::string& pending) {
        for (;;) {
            const auto star = pending.find('*');
            if (star == std::string::npos) {
                pending.clear();
                return;
            }
            if (star) pending.erase(0, star);
            const auto hash = pending.find('#');
            if (hash == std::string::npos) return;
            const std::string frame = pending.substr(0, hash + 1);
            pending.erase(0, hash + 1);
            parse_frame(frame);
        }
    }

    void parse_frame(const std::string& f) {
        // Gain frame: *<bank>G<inverted-ch>0<two decimal gain digits><phantom>#
        // bank 1 is inputs 1-8 and bank 0 inputs 9-16 on the real wiring.
        if (f.size() != 9 || f[0] != '*' || f[2] != 'G' || f[4] != '0' || f[8] != '#') return;
        if (!std::isdigit(static_cast<unsigned char>(f[3])) ||
            !std::isdigit(static_cast<unsigned char>(f[5])) ||
            !std::isdigit(static_cast<unsigned char>(f[6]))) return;
        const unsigned bank = static_cast<unsigned>(f[1] - '0');
        const unsigned inv = static_cast<unsigned>(f[3] - '0');
        const unsigned gain_index = static_cast<unsigned>((f[5] - '0') * 10 + (f[6] - '0'));
        if (bank > 1 || inv > 7 || gain_index > 19) return;
        const unsigned channel = (bank == 1 ? 0u : 8u) + (7u - inv);
        const bool phantom = f[7] == '1';
        const double gain_db = -2.5 + 2.5 * static_cast<double>(gain_index);
        {
            std::lock_guard<std::mutex> lk(state_mu_);
            gain_indices_[channel] = static_cast<std::uint8_t>(gain_index);
            phantoms_[channel] = phantom;
        }
        {
            std::lock_guard<std::mutex> lk(sh_.core_mu);
            sh_.core.set_gain_db(channel, gain_db);
            sh_.core.set_phantom(channel, phantom);
        }
        gain_commands_.fetch_add(1, std::memory_order_relaxed);
    }

    SharedState& sh_;
    std::string spec_;
    std::string host_;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::thread th_;
    std::atomic<std::uint64_t> gain_commands_{0};
    mutable std::mutex state_mu_;
    std::array<std::uint8_t, 16> gain_indices_{};
    std::array<bool, 16> phantoms_{};
};

// ---------------------------------------------------------------------------
// Line-oriented control server.  Commands are deliberately simple enough for
// shell scripts and for RackWorks' process supervisor:
//   connect a tcp:127.0.0.1:48101 | disconnect a
//   mode standard|out+8|out+16|split1|split2.3|split3.3|split2.2|converter|...
//   gain <1..16> <-2.5..45> | phantom <1..16> <0|1> | lock <0|1>
//   monitor off|analog|aesa|aesb|adat <ch> [stereo|mono]
//   status | shutdown | ping
// ---------------------------------------------------------------------------
class ControlServer {
public:
    explicit ControlServer(SharedState& sh) : sh_(sh) {}
    ~ControlServer() { stop(); }

    bool start(const std::string& spec, std::string* err = nullptr) {
        stop();
        listen_fd_ = tcp_listener(spec);
        if (listen_fd_ == kBadSock) {
            if (err) *err = "cannot listen on " + spec;
            return false;
        }
        stop_.store(false, std::memory_order_release);
        th_ = std::thread([this] { accept_loop(); });
        return true;
    }

    void stop() {
        stop_.store(true, std::memory_order_release);
        if (listen_fd_ != kBadSock) {
            close_sock(listen_fd_);
            listen_fd_ = kBadSock;
        }
        {
            std::lock_guard<std::mutex> lk(clients_mu_);
            for (int fd : clients_) close_sock(fd);
            clients_.clear();
        }
        if (th_.joinable()) th_.join();
    }

private:
    void accept_loop() {
        while (!stop_.load(std::memory_order_acquire)) {
            if (wait_sock(listen_fd_, 100) <= 0) continue;
            int fd = static_cast<int>(::accept(listen_fd_, nullptr, nullptr));
            if (fd == kBadSock) continue;
            set_nonblock(fd, false); // Windows hands on the listener's non-blocking mode; Linux does not
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
            {
                std::lock_guard<std::mutex> lk(clients_mu_);
                clients_.push_back(fd);
            }
            std::thread([this, fd] { client_loop(fd); }).detach();
        }
    }

    void remove_client(int fd) {
        std::lock_guard<std::mutex> lk(clients_mu_);
        clients_.erase(std::remove(clients_.begin(), clients_.end(), fd), clients_.end());
    }

    void client_loop(int fd) {
        std::string pending;
        char buf[1024];
        const std::string hello = "OK s16emu control v1\n";
        send_all(fd, hello.data(), hello.size());
        while (!stop_.load(std::memory_order_acquire) && !sh_.quit.load(std::memory_order_acquire)) {
#ifdef _WIN32
            const int n = ::recv(static_cast<SOCKET>(fd), buf, sizeof(buf), 0);
#else
            const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
#endif
            if (n <= 0) break;
            pending.append(buf, buf + n);
            for (;;) {
                const auto nl = pending.find('\n');
                if (nl == std::string::npos) break;
                std::string line = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const std::string reply = execute(line);
                if (!send_all(fd, reply.data(), reply.size())) {
                    close_sock(fd);
                    remove_client(fd);
                    return;
                }
            }
            if (pending.size() > 8192) pending.clear();
        }
        close_sock(fd);
        remove_client(fd);
    }

    static bool truthy(const std::string& s) {
        return s == "1" || s == "on" || s == "true" || s == "yes";
    }

    std::string execute(const std::string& line) {
        std::istringstream is(line);
        std::string cmd;
        is >> cmd;
        std::transform(cmd.begin(), cmd.end(), cmd.begin(), [](unsigned char c) { return std::tolower(c); });
        if (cmd.empty()) return "ERR empty\n";
        if (cmd == "ping") return "OK pong\n";
        if (cmd == "shutdown") {
            sh_.quit.store(true, std::memory_order_release);
            return "OK shutdown\n";
        }
        if (cmd == "connect" || cmd == "disconnect") {
            std::string port, spec;
            is >> port;
            std::transform(port.begin(), port.end(), port.begin(), [](unsigned char c) { return std::tolower(c); });
            Aes50Link* link = port == "a" ? &sh_.aes_a : port == "b" ? &sh_.aes_b : nullptr;
            if (!link) return "ERR port must be a or b\n";
            if (cmd == "disconnect") {
                link->disconnect_peer();
                return "OK " + port + " disconnected\n";
            }
            std::getline(is, spec);
            const auto first = spec.find_first_not_of(" \t");
            if (first != std::string::npos) spec.erase(0, first);
            if (!link->connect_to(spec)) return "ERR invalid tcp spec\n";
            return "OK " + port + " connecting\n";
        }
        if (cmd == "mode") {
            std::string m;
            is >> m;
            S16Core::Mode mode;
            if (!S16Core::parse_mode(m, mode)) return "ERR unknown mode\n";
            std::lock_guard<std::mutex> lk(sh_.core_mu);
            sh_.core.set_mode(mode);
            return std::string("OK mode=") + S16Core::mode_name(mode) + "\n";
        }
        if (cmd == "gain" || cmd == "phantom" || cmd == "lock") {
            if (cmd == "lock") {
                std::string v;
                is >> v;
                std::lock_guard<std::mutex> lk(sh_.core_mu);
                sh_.core.set_ha_locked(truthy(v));
                return "OK lock\n";
            }
            int ch = 0;
            double value = 0.0;
            if (!(is >> ch >> value) || ch < 1 || ch > 16) return "ERR channel/value\n";
            std::lock_guard<std::mutex> lk(sh_.core_mu);
            if (cmd == "gain") {
                sh_.core.set_gain_db(static_cast<unsigned>(ch - 1), value);
                return "OK gain\n";
            }
            sh_.core.set_phantom(static_cast<unsigned>(ch - 1), value != 0.0);
            return "OK phantom\n";
        }
        if (cmd == "monitor") {
            std::string src;
            unsigned ch = 0;
            std::string stereo;
            if (!(is >> src)) return "ERR monitor source\n";
            S16Core::Monitor::Source source = S16Core::Monitor::Source::Off;
            if (src == "off") source = S16Core::Monitor::Source::Off;
            else if (src == "analog") source = S16Core::Monitor::Source::Analog;
            else if (src == "aesa" || src == "aes50a") source = S16Core::Monitor::Source::AesA;
            else if (src == "aesb" || src == "aes50b") source = S16Core::Monitor::Source::AesB;
            else if (src == "adat") source = S16Core::Monitor::Source::AdatReturn;
            else return "ERR monitor source\n";
            is >> ch >> stereo;
            std::lock_guard<std::mutex> lk(sh_.core_mu);
            sh_.core.set_monitor(source, ch ? ch - 1 : 0, stereo == "stereo" || stereo == "pair");
            return "OK monitor\n";
        }
        if (cmd == "status") {
            const auto sa = sh_.aes_a.stats();
            const auto sb = sh_.aes_b.stats();
            std::lock_guard<std::mutex> lk(sh_.core_mu);
            std::ostringstream o;
            o << "OK mode=" << S16Core::mode_name(sh_.core.mode())
              << " a_connected=" << (sh_.aes_a.connected() ? 1 : 0)
              << " b_connected=" << (sh_.aes_b.connected() ? 1 : 0)
              << " a_rx_frames=" << sa.rx_frames
              << " a_tx_frames=" << sa.tx_frames
              << " b_rx_frames=" << sb.rx_frames
              << " b_tx_frames=" << sb.tx_frames
              << " ha_locked=" << (sh_.core.ha_locked() ? 1 : 0)
              << " sample_rate=" << sh_.core.sample_rate();
            if (sh_.fpga_bridge) {
                o << " fpga_connected=" << (sh_.fpga_bridge->connected() ? 1 : 0)
                  << " fpga_rx_messages=" << sh_.fpga_bridge->rx_messages()
                  << " fpga_ctrl_tx=" << sh_.fpga_bridge->tx_packets()
                  << " fpga_ctrl_rx=" << sh_.fpga_bridge->rx_packets()
                  << " fpga_ctrl_rx_drops=" << sh_.fpga_bridge->rx_drops()
                  << " fpga_rx_status_reads=" << sh_.fpga_bridge->rx_status_reads()
                  << " fpga_rx_data_reads=" << sh_.fpga_bridge->rx_data_reads()
                  << " fpga_rx_clear_writes=" << sh_.fpga_bridge->rx_clear_writes();
            }
            if (sh_.headamp) {
                o << " headamp_connected=" << (sh_.headamp->connected() ? 1 : 0)
                  << " headamp_gain_commands=" << sh_.headamp->gain_commands()
                  << " headamp_gain_indices=" << sh_.headamp->gain_indices_csv()
                  << " headamp_phantoms=" << sh_.headamp->phantom_csv();
            }
            o << "\n";
            return o.str();
        }
        return "ERR unknown command\n";
    }

    SharedState& sh_;
    int listen_fd_ = kBadSock;
    std::atomic<bool> stop_{false};
    std::thread th_;
    std::mutex clients_mu_;
    std::vector<int> clients_;
};

} // namespace

int run_s16_server(const S16ServerOptions& opts) {
#ifndef _WIN32
    std::signal(SIGINT, handle_s16_sig);
    std::signal(SIGTERM, handle_s16_sig);
    std::signal(SIGPIPE, SIG_IGN);
#endif

    SharedState sh;
    sh.verbose = opts.verbose;
    S16Core::Mode mode;
    if (!S16Core::parse_mode(opts.mode, mode)) {
        std::fprintf(stderr, "s16-server: unknown mode '%s'\n", opts.mode.c_str());
        return 2;
    }
    sh.core.set_mode(mode);

    if (!opts.firmware_path.empty()) {
        std::ifstream fw(opts.firmware_path, std::ios::binary);
        if (!fw) {
            std::fprintf(stderr, "s16-server: firmware archive/image not readable: %s\n",
                         opts.firmware_path.c_str());
            return 2;
        }
        fw.seekg(0, std::ios::end);
        const auto size = fw.tellg();
        std::fprintf(stderr, "s16-server: provisioned user firmware artifact %s (%lld bytes)\n",
                     opts.firmware_path.c_str(), static_cast<long long>(size));
    }

    if (!opts.aes50a_connect.empty() && !sh.aes_a.connect_to(opts.aes50a_connect)) {
        std::fprintf(stderr, "s16-server: invalid AES50-A peer '%s'\n", opts.aes50a_connect.c_str());
        return 2;
    }
    if (!opts.aes50b_listen.empty()) {
        if (!sh.aes_b.listen(opts.aes50b_listen)) {
            std::fprintf(stderr, "s16-server: invalid AES50-B listen endpoint '%s'\n", opts.aes50b_listen.c_str());
            return 2;
        }
    } else if (!opts.aes50b_connect.empty() && !sh.aes_b.connect_to(opts.aes50b_connect)) {
        std::fprintf(stderr, "s16-server: invalid AES50-B peer '%s'\n", opts.aes50b_connect.c_str());
        return 2;
    }

    S16FpgaBridgeServer fpga_bridge(sh);
    sh.fpga_bridge = &fpga_bridge;
    if (!opts.fpga_bridge_path.empty()) {
        std::string err;
        if (!fpga_bridge.start(opts.fpga_bridge_path, &err)) {
            std::fprintf(stderr, "s16-server: %s\n", err.c_str());
            return 1;
        }
        std::fprintf(stderr, "s16-server: genuine-firmware FPGA bridge listening on %s\n",
                     opts.fpga_bridge_path.c_str());
    }

    S16HeadampClient headamp(sh);
    sh.headamp = &headamp;
    if (!opts.headamp_connect.empty()) {
        if (!headamp.start(opts.headamp_connect)) {
            std::fprintf(stderr, "s16-server: invalid headamp endpoint '%s'\n",
                         opts.headamp_connect.c_str());
            fpga_bridge.stop();
            return 2;
        }
        std::fprintf(stderr, "s16-server: headamp control tap connecting to %s\n",
                     opts.headamp_connect.c_str());
    }

    S16PcmServer pcm;
    if (!opts.pcm_spec.empty()) {
        std::string err;
        if (!pcm.start(opts.pcm_spec, &err)) {
            std::fprintf(stderr, "s16-server: %s\n", err.c_str());
            return 1;
        }
        std::fprintf(stderr, "s16-server: PCM bridge listening on %s (16 in / 42 out @ 48 kHz)\n",
                     opts.pcm_spec.c_str());
    }

    ControlServer ctl(sh);
    if (!opts.ctl_spec.empty()) {
        std::string err;
        if (!ctl.start(opts.ctl_spec, &err)) {
            std::fprintf(stderr, "s16-server: %s\n", err.c_str());
            pcm.stop();
            return 1;
        }
        std::fprintf(stderr, "s16-server: control listening on %s\n", opts.ctl_spec.c_str());
    }

    std::fprintf(stderr, "s16-server: running mode=%s tone_ch=%d\n",
                 S16Core::mode_name(sh.core.mode()), opts.tone_ch);
    std::fflush(stderr);

    constexpr unsigned kChunk = 48; // exactly 1 ms at 48 kHz
    float analog[kChunk * S16Core::kXlrInputs] = {};
    float ain[kChunk * S16Core::kAesChannels] = {};
    float bin[kChunk * S16Core::kAesChannels] = {};
    float pcm_in[kChunk * S16Core::kXlrInputs] = {};
    std::int16_t pcm_out_block[S16PcmServer::kFrameSamples * S16PcmServer::kOutChannels] = {};
    unsigned pcm_out_pos = 0;
    std::uint64_t frames = 0;
    auto next = std::chrono::steady_clock::now();
    auto last_stats = next;

    while (!g_s16_stop && !sh.quit.load(std::memory_order_acquire)) {
        next += std::chrono::milliseconds(1);

        sh.aes_a.pop_rx_frames(ain, kChunk);
        sh.aes_b.pop_rx_frames(bin, kChunk);
        fpga_bridge.poll_aux();
        if (pcm.connected()) {
            pcm.input().pop(pcm_in, kChunk);
        } else {
            std::memset(pcm_in, 0, sizeof(pcm_in));
        }

        // Local test tone is a diagnostic input injector, useful before a host
        // PCM client is connected.  It never overrides live PCM input.
        for (unsigned i = 0; i < kChunk; ++i) {
            for (unsigned ch = 0; ch < S16Core::kXlrInputs; ++ch) {
                float v = pcm_in[i * S16Core::kXlrInputs + ch];
                if (!pcm.connected() && opts.tone_ch > 0 && ch == static_cast<unsigned>(opts.tone_ch - 1)) {
                    v = static_cast<float>(opts.tone_amp *
                        std::sin(2.0 * 3.14159265358979323846 * opts.tone_freq *
                                 static_cast<double>(frames + i) / 48000.0));
                }
                analog[i * S16Core::kXlrInputs + ch] = v;
            }
        }

        {
            std::lock_guard<std::mutex> core_lk(sh.core_mu);
            for (unsigned i = 0; i < kChunk; ++i) {
                S16Core::Outputs out;
                sh.core.process_sample(&analog[i * S16Core::kXlrInputs],
                                       &ain[i * S16Core::kAesChannels],
                                       &bin[i * S16Core::kAesChannels], out);
                sh.aes_a.push_tx_frame(out.aes_a.data());
                sh.aes_b.push_tx_frame(out.aes_b.data());

                if (pcm_out_pos < S16PcmServer::kFrameSamples) {
                    std::int16_t* dst = &pcm_out_block[pcm_out_pos * S16PcmServer::kOutChannels];
                    unsigned at = 0;
                    for (float v : out.xlr) dst[at++] = float_to_s16(v);
                    for (float v : out.adat) dst[at++] = float_to_s16(v);
                    for (float v : out.p16) dst[at++] = float_to_s16(v);
                    dst[at++] = float_to_s16(out.phones[0]);
                    dst[at++] = float_to_s16(out.phones[1]);
                    ++pcm_out_pos;
                }
            }
        }
        frames += kChunk;

        if (pcm_out_pos == S16PcmServer::kFrameSamples) {
            pcm.push_output_block(pcm_out_block);
            pcm_out_pos = 0;
        }

        if (!opts.stats_path.empty() && std::chrono::steady_clock::now() - last_stats >= std::chrono::milliseconds(250)) {
            last_stats = std::chrono::steady_clock::now();
            const auto sa = sh.aes_a.stats();
            const auto sb = sh.aes_b.stats();
            const std::string tmp = opts.stats_path + ".tmp";
            std::ofstream st(tmp, std::ios::trunc);
            if (st) {
                std::lock_guard<std::mutex> lk(sh.core_mu);
                st << "frames=" << frames << "\n"
                   << "mode=" << S16Core::mode_name(sh.core.mode()) << "\n"
                   << "pcm_connected=" << (pcm.connected() ? 1 : 0) << "\n"
                   << "pcm_rx_packets=" << pcm.rx_packets() << "\n"
                   << "pcm_tx_packets=" << pcm.tx_packets() << "\n"
                   << "pcm_in_underruns=" << pcm.input().underruns.load() << "\n"
                   << "aes50a_connected=" << (sh.aes_a.connected() ? 1 : 0) << "\n"
                   << "aes50a_rx_frames=" << sa.rx_frames << "\n"
                   << "aes50a_tx_frames=" << sa.tx_frames << "\n"
                   << "aes50a_rx_underruns=" << sa.rx_underruns << "\n"
                   << "aes50b_connected=" << (sh.aes_b.connected() ? 1 : 0) << "\n"
                   << "aes50b_rx_frames=" << sb.rx_frames << "\n"
                   << "aes50b_tx_frames=" << sb.tx_frames << "\n"
                   << "aes50b_rx_underruns=" << sb.rx_underruns << "\n"
                   << "fpga_connected=" << (fpga_bridge.connected() ? 1 : 0) << "\n"
                   << "fpga_rx_messages=" << fpga_bridge.rx_messages() << "\n"
                   << "fpga_ctrl_tx=" << fpga_bridge.tx_packets() << "\n"
                   << "fpga_ctrl_rx=" << fpga_bridge.rx_packets() << "\n"
                   << "fpga_ctrl_rx_drops=" << fpga_bridge.rx_drops() << "\n"
                   << "fpga_rx_status_reads=" << fpga_bridge.rx_status_reads() << "\n"
                   << "fpga_rx_data_reads=" << fpga_bridge.rx_data_reads() << "\n"
                   << "fpga_rx_clear_writes=" << fpga_bridge.rx_clear_writes() << "\n"
                   << "headamp_connected=" << (headamp.connected() ? 1 : 0) << "\n"
                   << "headamp_gain_commands=" << headamp.gain_commands() << "\n"
                   << "headamp_gain_indices=" << headamp.gain_indices_csv() << "\n"
                   << "headamp_phantoms=" << headamp.phantom_csv() << "\n";
            }
            st.close();
#ifdef _WIN32
            std::remove(opts.stats_path.c_str()); // rename does not replace a file here
#endif
            std::rename(tmp.c_str(), opts.stats_path.c_str());
        }

        const auto now = std::chrono::steady_clock::now();
        if (next > now) {
            std::this_thread::sleep_until(next);
        } else if (now - next > std::chrono::milliseconds(60)) {
            // A long stall: do not replay that much stale time.  Anything shorter is caught up at once;
            // dropping it would make this clock run slower than the console's and the game's.
            next = now;
        }
    }

    ctl.stop();
    pcm.stop();
    headamp.stop();
    fpga_bridge.stop();
    sh.aes_a.close();
    sh.aes_b.close();
    std::fprintf(stderr, "s16-server: stopped after %llu frames\n",
                 static_cast<unsigned long long>(frames));
    return 0;
}

} // namespace x32::stagebox
