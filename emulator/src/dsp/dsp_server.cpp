#include "dsp/dsp_server.h"
#include "dsp/sharc_core.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
inline void x32_cpu_pause() { _mm_pause(); }
#elif defined(__aarch64__) || defined(__arm__)
inline void x32_cpu_pause() { __asm__ __volatile__("yield" ::: "memory"); }
#else
inline void x32_cpu_pause() {}
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#if __has_include(<afunix.h>)
#include <afunix.h>
#define X32_HAVE_AF_UNIX 1
#endif
#include <mmsystem.h>
using SockHandle = SOCKET;
constexpr SockHandle kInvalidSock = INVALID_SOCKET;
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
#define X32_HAVE_AF_UNIX 1
using SockHandle = int;
constexpr SockHandle kInvalidSock = -1;
#endif

#ifdef __APPLE__
#include <AudioToolbox/AudioQueue.h>
#include <CoreAudio/CoreAudio.h>
#include <pthread/qos.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

#ifdef __linux__
#include <pulse/error.h>
#include <pthread.h>
#include <pulse/simple.h>
#include <sys/resource.h>
#endif

namespace x32::dsp {

namespace {

#pragma pack(push, 1)
struct DspSockMsg {
    std::uint64_t t_ns;
    std::uint32_t word;
    std::uint8_t cs;
    std::uint8_t flags;
    std::uint16_t pad;
};
#pragma pack(pop)
static_assert(sizeof(DspSockMsg) == 16);

volatile std::sig_atomic_t g_stop = 0;

void handle_sig(int) {
    g_stop = 1;
}

#ifdef _WIN32
struct WsaInitGuard {
    WsaInitGuard() { WSADATA w{}; ::WSAStartup(MAKEWORD(2, 2), &w); }
    ~WsaInitGuard() { ::WSACleanup(); }
};
void close_sock(SockHandle fd) {
    if (fd != kInvalidSock) ::closesocket(fd);
}
bool set_sock_nonblock(SockHandle fd, bool nb) {
    u_long mode = nb ? 1u : 0u;
    return ::ioctlsocket(fd, FIONBIO, &mode) == 0;
}
#else
void close_sock(SockHandle fd) {
    if (fd != kInvalidSock) ::close(fd);
}
bool set_sock_nonblock(SockHandle fd, bool nb) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, nb ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK)) == 0;
}
#endif

int wait_sock_readable(SockHandle fd, int timeout_ms) {
#ifdef _WIN32
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return ::select(0, &rfds, nullptr, nullptr, &tv);
#else
    pollfd pfd{fd, POLLIN, 0};
    return ::poll(&pfd, 1, timeout_ms);
#endif
}

bool parse_tcp_spec(const std::string& spec, std::string& host_out, int& port_out) {
    std::string s = spec;
    if (s.rfind("tcp://", 0) == 0) s = s.substr(6);
    else if (s.rfind("tcp:", 0) == 0) s = s.substr(4);
    else {
        // Treat C:\... or /... as file path, not TCP host:port.
        if (s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':' &&
            (s.size() == 2 || s[2] == '\\' || s[2] == '/')) {
            return false;
        }
        if (s.find('/') != std::string::npos || s.find('\\') != std::string::npos) {
            return false;
        }
    }
    const auto colon = s.rfind(':');
    if (colon == std::string::npos) {
        if (spec.rfind("tcp:", 0) == 0 && !s.empty()) {
            const int p = std::atoi(s.c_str());
            if (p > 0 && p <= 65535) {
                host_out = "127.0.0.1";
                port_out = p;
                return true;
            }
        }
        return false;
    }
    const std::string h = s.substr(0, colon);
    const int p = std::atoi(s.substr(colon + 1).c_str());
    if (p <= 0 || p > 65535) return false;
    host_out = h.empty() ? "127.0.0.1" : h;
    port_out = p;
    return true;
}

bool read_exact(SockHandle fd, void* dst, std::size_t n) {
    auto* p = static_cast<char*>(dst);
    while (n > 0) {
#ifdef _WIN32
        const int k = ::recv(fd, p, static_cast<int>(n), 0);
        if (k < 0) {
            const int err = ::WSAGetLastError();
            if (err == WSAEINTR) {
                if (g_stop) return false;
                continue;
            }
            if (err == WSAEWOULDBLOCK) {
                wait_sock_readable(fd, 50);
                continue;
            }
            return false;
        }
#else
        const ssize_t k = ::recv(fd, p, n, 0);
        if (k < 0) {
            if (errno == EINTR) {
                if (g_stop) return false;
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                wait_sock_readable(fd, 50);
                continue;
            }
            return false;
        }
#endif
        if (k == 0) return false;
        p += static_cast<std::size_t>(k);
        n -= static_cast<std::size_t>(k);
    }
    return true;
}

// Non-blocking partial read of a full DspSockMsg; returns 1 = got msg, 0 = would block, -1 = EOF/err
int try_read_msg(SockHandle fd, DspSockMsg* msg, std::uint8_t* partial, std::size_t* partial_len) {
    while (*partial_len < sizeof(DspSockMsg)) {
#ifdef _WIN32
        const int k = ::recv(fd, reinterpret_cast<char*>(partial + *partial_len),
                             static_cast<int>(sizeof(DspSockMsg) - *partial_len), 0);
        if (k > 0) {
            *partial_len += static_cast<std::size_t>(k);
        } else if (k == 0) {
            return -1;
        } else {
            const int err = ::WSAGetLastError();
            if (err == WSAEINTR) {
                if (g_stop) return -1;
                continue;
            }
            if (err == WSAEWOULDBLOCK) return 0;
            return -1;
        }
#else
        const ssize_t k = ::recv(fd, partial + *partial_len,
                                 sizeof(DspSockMsg) - *partial_len, MSG_DONTWAIT);
        if (k > 0) {
            *partial_len += static_cast<std::size_t>(k);
        } else if (k == 0) {
            return -1;
        } else {
            if (errno == EINTR) {
                if (g_stop) return -1;
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
            return -1;
        }
#endif
    }
    std::memcpy(msg, partial, sizeof(DspSockMsg));
    *partial_len = 0;
    return 1;
}

bool write_exact(SockHandle fd, const void* src, std::size_t n) {
    const auto* p = static_cast<const char*>(src);
    while (n > 0) {
#ifdef _WIN32
        const int k = ::send(fd, p, static_cast<int>(n), 0);
        if (k < 0) {
            const int err = ::WSAGetLastError();
            if (err == WSAEINTR || err == WSAEWOULDBLOCK) continue;
            return false;
        }
#elif defined(MSG_NOSIGNAL)
        const ssize_t k = ::send(fd, p, n, MSG_NOSIGNAL);
        if (k < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
#else
        const ssize_t k = ::write(fd, p, n);
        if (k < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
#endif
        if (k == 0) return false;
        p += static_cast<std::size_t>(k);
        n -= static_cast<std::size_t>(k);
    }
    return true;
}

// Lock-free single-producer single-consumer stereo float ring buffer.
struct AudioRing {
    static constexpr std::size_t kCapFrames = 16384; // ~341 ms @ 48 kHz
    float data[kCapFrames * 2] = {};
    std::atomic<std::size_t> wr{0};
    std::atomic<std::size_t> rd{0};
    std::atomic<std::uint64_t> underruns{0};
    bool prefilled = false;
    std::uint64_t drift_ctr = 0;

    std::size_t size() const {
        const std::size_t w = wr.load(std::memory_order_acquire);
        const std::size_t r = rd.load(std::memory_order_acquire);
        return (w >= r) ? (w - r) : 0;
    }

    void push(float l, float r) {
        const std::size_t w = wr.load(std::memory_order_relaxed);
        const std::size_t rpos = rd.load(std::memory_order_acquire);
        if (w - rpos >= kCapFrames) {
            return; // drop rather than stall lockstep DSP server
        }
        const std::size_t idx = (w % kCapFrames) * 2;
        data[idx] = l;
        data[idx + 1] = r;
        wr.store(w + 1, std::memory_order_release);
    }

    void push_frames(const float* lr, std::size_t n_frames) {
        if (n_frames == 0) return;
        const std::size_t w = wr.load(std::memory_order_relaxed);
        const std::size_t rpos = rd.load(std::memory_order_acquire);
        const std::size_t free_sp = (w - rpos >= kCapFrames) ? 0 : (kCapFrames - (w - rpos));
        const std::size_t count = std::min(n_frames, free_sp);
        if (count == 0) return;
        const std::size_t idx = w % kCapFrames;
        const std::size_t first = std::min(count, kCapFrames - idx);
        std::memcpy(&data[idx * 2], lr, first * 2 * sizeof(float));
        if (count > first) {
            std::memcpy(&data[0], lr + first * 2, (count - first) * 2 * sizeof(float));
        }
        wr.store(w + count, std::memory_order_release);
    }

    std::size_t pop_frames(float* out, std::size_t want) {
        std::size_t rpos = rd.load(std::memory_order_relaxed);
        const std::size_t w = wr.load(std::memory_order_acquire);
        const std::size_t avail = std::min(want, w - rpos);
        for (std::size_t i = 0; i < avail; ++i) {
            const std::size_t idx = ((rpos + i) % kCapFrames) * 2;
            out[2 * i] = data[idx];
            out[2 * i + 1] = data[idx + 1];
        }
        if (avail < want) {
            underruns.fetch_add(1, std::memory_order_relaxed);
            for (std::size_t i = avail; i < want; ++i) {
                out[2 * i] = 0.0f;
                out[2 * i + 1] = 0.0f;
            }
        }
        rd.store(rpos + avail, std::memory_order_release);
        return avail;
    }

    // Smoothly consume input frames with multi-quantum prefill + gentle 1-sample
    // drift compensation so PipeWire/CoreAudio 1024-frame quanta never underrun.
    std::size_t pop_frames_hold(float* out, std::size_t want) {
        std::size_t rpos = rd.load(std::memory_order_relaxed);
        const std::size_t w = wr.load(std::memory_order_acquire);
        const std::size_t fill = (w >= rpos) ? (w - rpos) : 0;
        if (!prefilled) {
            // Prefill 6 full 1024-frame quanta (~128 ms) — strictly larger than the
            // output ring's 4096-frame startup burst so in_ring never runs dry.
            if (fill < 6144) {
                for (std::size_t i = 0; i < want; ++i) {
                    out[2 * i] = 0.0f;
                    out[2 * i + 1] = 0.0f;
                }
                return 0;
            }
            prefilled = true;
        }
        if (fill > 12288) {
            rpos = w - 6144;
        }
        std::size_t consume = want;
        ++drift_ctr;
        if (fill > 9216 && (drift_ctr % 16) == 0 && want > 1) {
            // Slip 1 extra frame gently to drain high watermark
            ++rpos;
        } else if (fill < 3072 && fill > want && (drift_ctr % 16) == 0 && want > 1) {
            // Duplicate 1 frame gently to rebuild low watermark
            consume = want - 1;
        }
        const std::size_t avail = std::min(consume, w - rpos);
        for (std::size_t i = 0; i < avail; ++i) {
            const std::size_t idx = ((rpos + i) % kCapFrames) * 2;
            out[2 * i] = data[idx];
            out[2 * i + 1] = data[idx + 1];
        }
        if (avail < want) {
            if (avail < consume) {
                underruns.fetch_add(1, std::memory_order_relaxed);
                // Smooth fade-out instead of a hard flat-top step (prevents crackle)
                // and re-prefill cleanly if completely drained.
                const float last_l = avail > 0 ? out[2 * (avail - 1)] : 0.0f;
                const float last_r = avail > 0 ? out[2 * (avail - 1) + 1] : 0.0f;
                const std::size_t rem = want - avail;
                for (std::size_t i = 0; i < rem; ++i) {
                    const float g = 1.0f - static_cast<float>(i + 1) / static_cast<float>(rem);
                    out[2 * (avail + i)] = last_l * g;
                    out[2 * (avail + i) + 1] = last_r * g;
                }
                if (avail == 0) {
                    prefilled = false;
                }
            } else {
                const float last_l = avail > 0 ? out[2 * (avail - 1)] : 0.0f;
                const float last_r = avail > 0 ? out[2 * (avail - 1) + 1] : 0.0f;
                for (std::size_t i = avail; i < want; ++i) {
                    out[2 * i] = last_l;
                    out[2 * i + 1] = last_r;
                }
            }
        }
        rd.store(rpos + avail, std::memory_order_release);
        return avail;
    }
};

#ifdef __APPLE__
std::string cf_to_utf8(CFStringRef s) {
    if (!s) return {};
    char buf[512];
    if (CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8)) {
        return std::string(buf);
    }
    return {};
}

bool icontains(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                          [](char a, char b) {
                              return std::tolower(static_cast<unsigned char>(a)) ==
                                     std::tolower(static_cast<unsigned char>(b));
                          });
    return it != hay.end();
}

unsigned device_channels(AudioDeviceID dev, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress pa{
        kAudioDevicePropertyStreamConfiguration, scope, kAudioObjectPropertyElementMain};
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(dev, &pa, 0, nullptr, &sz) != noErr ||
        sz < sizeof(AudioBufferList)) {
        return 0;
    }
    std::vector<std::uint8_t> raw(sz);
    auto* abl = reinterpret_cast<AudioBufferList*>(raw.data());
    if (AudioObjectGetPropertyData(dev, &pa, 0, nullptr, &sz, abl) != noErr) {
        return 0;
    }
    unsigned ch = 0;
    for (UInt32 i = 0; i < abl->mNumberBuffers; ++i) {
        ch += abl->mBuffers[i].mNumberChannels;
    }
    return ch;
}

std::string device_name(AudioDeviceID dev) {
    AudioObjectPropertyAddress pa{
        kAudioDevicePropertyDeviceNameCFString, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain};
    CFStringRef s = nullptr;
    UInt32 sz = sizeof(s);
    if (AudioObjectGetPropertyData(dev, &pa, 0, nullptr, &sz, &s) != noErr || !s) {
        return {};
    }
    std::string out = cf_to_utf8(s);
    CFRelease(s);
    return out;
}

CFStringRef find_audio_device_uid(const std::string& match, bool is_input,
                                  std::string* matched_name) {
    if (match.empty()) return nullptr;
    AudioObjectPropertyAddress pa{
        kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain};
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &pa, 0, nullptr, &sz) != noErr ||
        sz == 0) {
        return nullptr;
    }
    std::vector<AudioDeviceID> devs(sz / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &pa, 0, nullptr, &sz, devs.data()) !=
        noErr) {
        return nullptr;
    }
    const auto scope = is_input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
    for (AudioDeviceID dev : devs) {
        if (device_channels(dev, scope) == 0) continue;
        std::string nm = device_name(dev);
        if (!icontains(nm, match)) continue;
        AudioObjectPropertyAddress ua{
            kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain};
        CFStringRef uid = nullptr;
        UInt32 usz = sizeof(uid);
        if (AudioObjectGetPropertyData(dev, &ua, 0, nullptr, &usz, &uid) == noErr && uid) {
            if (matched_name) *matched_name = nm;
            return uid;
        }
    }
    return nullptr;
}

struct CoreAudioOut {
    AudioQueueRef queue = nullptr;
    AudioQueueBufferRef bufs[3] = {};
    AudioRing* ring = nullptr;
    bool active = false;

    static void callback(void* user_data, AudioQueueRef aq, AudioQueueBufferRef buf) {
        auto* self = static_cast<CoreAudioOut*>(user_data);
        const std::size_t frames = buf->mAudioDataBytesCapacity / (2 * sizeof(float));
        auto* dst = static_cast<float*>(buf->mAudioData);
        if (self && self->ring && self->active) {
            self->ring->pop_frames(dst, frames);
        } else {
            std::memset(dst, 0, frames * 2 * sizeof(float));
        }
        buf->mAudioDataByteSize = static_cast<UInt32>(frames * 2 * sizeof(float));
        if (self && self->active) {
            AudioQueueEnqueueBuffer(aq, buf, 0, nullptr);
        }
    }

    bool start(AudioRing* r, const std::string& dev_match) {
        ring = r;
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = 48000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked;
        fmt.mBytesPerPacket = 8;
        fmt.mFramesPerPacket = 1;
        fmt.mBytesPerFrame = 8;
        fmt.mChannelsPerFrame = 2;
        fmt.mBitsPerChannel = 32;

        if (AudioQueueNewOutput(&fmt, callback, this, nullptr, nullptr, 0, &queue) != noErr ||
            !queue) {
            queue = nullptr;
            return false;
        }
        if (!dev_match.empty()) {
            std::string nm;
            if (CFStringRef uid = find_audio_device_uid(dev_match, false, &nm)) {
                AudioQueueSetProperty(queue, kAudioQueueProperty_CurrentDevice, &uid, sizeof(uid));
                CFRelease(uid);
                std::fprintf(stderr, "dsp-server: CoreAudio output device: %s\n", nm.c_str());
            } else {
                std::fprintf(stderr, "dsp-server: CoreAudio output device '%s' not found; using default\n",
                             dev_match.c_str());
            }
        }
        active = true;
        const UInt32 bytes = 1024 * 8;
        for (int i = 0; i < 3; ++i) {
            if (AudioQueueAllocateBuffer(queue, bytes, &bufs[i]) != noErr) {
                stop();
                return false;
            }
            // Prime with silence so AudioQueueStart doesn't log startup underruns.
            std::memset(bufs[i]->mAudioData, 0, bytes);
            bufs[i]->mAudioDataByteSize = bytes;
            AudioQueueEnqueueBuffer(queue, bufs[i], 0, nullptr);
        }
        if (AudioQueueStart(queue, nullptr) != noErr) {
            stop();
            return false;
        }
        return true;
    }

    void stop() {
        active = false;
        if (queue) {
            AudioQueueStop(queue, true);
            AudioQueueDispose(queue, true);
            queue = nullptr;
        }
    }
};

struct CoreAudioIn {
    AudioQueueRef queue = nullptr;
    AudioQueueBufferRef bufs[3] = {};
    AudioRing* ring = nullptr;
    bool active = false;

    static void callback(void* user_data, AudioQueueRef aq, AudioQueueBufferRef buf,
                         const AudioTimeStamp*, UInt32 num_packets,
                         const AudioStreamPacketDescription*) {
        auto* self = static_cast<CoreAudioIn*>(user_data);
        if (self && self->ring && self->active && buf->mAudioDataByteSize >= 8) {
            const std::size_t nframes = std::min<std::size_t>(
                num_packets ? num_packets : buf->mAudioDataByteSize / 8,
                buf->mAudioDataByteSize / 8);
            const auto* src = static_cast<const float*>(buf->mAudioData);
            self->ring->push_frames(src, nframes);
        }
        if (self && self->active) {
            AudioQueueEnqueueBuffer(aq, buf, 0, nullptr);
        }
    }

    bool start(AudioRing* r, const std::string& dev_match) {
        ring = r;
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = 48000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked;
        fmt.mBytesPerPacket = 8;
        fmt.mFramesPerPacket = 1;
        fmt.mBytesPerFrame = 8;
        fmt.mChannelsPerFrame = 2;
        fmt.mBitsPerChannel = 32;

        if (AudioQueueNewInput(&fmt, callback, this, nullptr, nullptr, 0, &queue) != noErr ||
            !queue) {
            queue = nullptr;
            return false;
        }
        if (!dev_match.empty()) {
            std::string nm;
            if (CFStringRef uid = find_audio_device_uid(dev_match, true, &nm)) {
                AudioQueueSetProperty(queue, kAudioQueueProperty_CurrentDevice, &uid, sizeof(uid));
                CFRelease(uid);
                std::fprintf(stderr, "dsp-server: CoreAudio input device: %s\n", nm.c_str());
            } else {
                std::fprintf(stderr, "dsp-server: CoreAudio input device '%s' not found; using default\n",
                             dev_match.c_str());
            }
        }
        active = true;
        const UInt32 bytes = 256 * 8; // 5.33 ms low-latency input buffer
        for (int i = 0; i < 3; ++i) {
            if (AudioQueueAllocateBuffer(queue, bytes, &bufs[i]) != noErr) {
                stop();
                return false;
            }
            if (AudioQueueEnqueueBuffer(queue, bufs[i], 0, nullptr) != noErr) {
                stop();
                return false;
            }
        }
        if (AudioQueueStart(queue, nullptr) != noErr) {
            stop();
            return false;
        }
        return true;
    }

    void stop() {
        active = false;
        if (queue) {
            AudioQueueStop(queue, true);
            AudioQueueDispose(queue, true);
            queue = nullptr;
        }
    }
};
#endif

// Sound threads go ahead of ordinary work, so background builds cannot crackle audio.
void raise_audio_thread_priority() {
#ifdef _WIN32
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(__linux__)
    struct sched_param sp{};
    sp.sched_priority = 20;
    if (::pthread_setschedparam(::pthread_self(), SCHED_RR, &sp) != 0) {
        // Unprivileged fallback: raise thread nice priority gently if permitted.
        ::setpriority(PRIO_PROCESS, 0, -5);
    }
#endif
}

#ifdef __linux__
struct PulseAudioOut {
    pa_simple* pa = nullptr;
    AudioRing* ring = nullptr;
    std::atomic<bool> stop_flag{false};
    std::thread th;

    bool start(AudioRing* r, const std::string& dev_match) {
        ring = r;
        const pa_sample_spec ss{PA_SAMPLE_FLOAT32LE, 48000, 2};
        pa_buffer_attr attr{};
        attr.maxlength = static_cast<std::uint32_t>(-1);
        attr.tlength = 4096 * 2 * sizeof(float);
        attr.prebuf = 2048 * 2 * sizeof(float);
        attr.minreq = 1024 * 2 * sizeof(float);
        attr.fragsize = static_cast<std::uint32_t>(-1);

        int err = 0;
        const char* dev = dev_match.empty() ? nullptr : dev_match.c_str();
        pa = pa_simple_new(nullptr, "x32emu", PA_STREAM_PLAYBACK, dev,
                           "X32 Main Output", &ss, nullptr, &attr, &err);
        if (!pa && dev) {
            std::fprintf(stderr, "dsp-server: PulseAudio out dev '%s' failed (%s), using default\n",
                         dev, pa_strerror(err));
            pa = pa_simple_new(nullptr, "x32emu", PA_STREAM_PLAYBACK, nullptr,
                               "X32 Main Output", &ss, nullptr, &attr, &err);
        }
        if (!pa) {
            std::fprintf(stderr, "dsp-server: pa_simple_new playback failed: %s\n",
                         pa_strerror(err));
            return false;
        }
        stop_flag = false;
        th = std::thread([this] { run(); });
        return true;
    }

    void run() {
        raise_audio_thread_priority();
        constexpr std::size_t kChunk = 512;
        float buf[kChunk * 2];
        // Wait for initial prefill (~3072 frames = 64 ms) before draining
        while (!stop_flag.load(std::memory_order_relaxed) && ring->size() < 3072) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        while (!stop_flag.load(std::memory_order_relaxed)) {
            if (ring->size() >= kChunk) {
                ring->pop_frames(buf, kChunk);
            } else {
                // Feed silence rather than sleeping so PulseAudio prebuf never stalls.
                std::memset(buf, 0, sizeof(buf));
            }
            int err = 0;
            if (pa_simple_write(pa, buf, sizeof(buf), &err) < 0) {
                break;
            }
        }
    }

    void stop() {
        stop_flag = true;
        if (th.joinable()) th.join();
        if (pa) {
            int err = 0;
            pa_simple_drain(pa, &err);
            pa_simple_free(pa);
            pa = nullptr;
        }
    }
};

struct PulseAudioIn {
    pa_simple* pa = nullptr;
    pa_simple* pa2 = nullptr;
    AudioRing* ring = nullptr;
    std::atomic<bool> stop_flag{false};
    std::thread th;

    static std::string run_cmd_line(const char* cmd) {
        std::FILE* p = ::popen(cmd, "r");
        if (!p) return {};
        char buf[512] = {};
        std::string out;
        if (std::fgets(buf, sizeof(buf), p)) out = buf;
        ::pclose(p);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    }

    bool start(AudioRing* r, const std::string& dev_match) {
        ring = r;
        int err = 0;

        if (dev_match.empty()) {
            std::string def_src = run_cmd_line("pactl get-default-source 2>/dev/null");
            const std::string tag = "__Mic1__source";
            auto pos = def_src.rfind(tag);
            if (pos != std::string::npos) {
                std::string src2 = def_src;
                src2.replace(pos, tag.size(), "__Mic2__source");
                const pa_sample_spec ss1{PA_SAMPLE_FLOAT32LE, 48000, 1};
                pa_buffer_attr attr1{};
                attr1.maxlength = static_cast<std::uint32_t>(-1);
                attr1.tlength = static_cast<std::uint32_t>(-1);
                attr1.prebuf = static_cast<std::uint32_t>(-1);
                attr1.minreq = static_cast<std::uint32_t>(-1);
                attr1.fragsize = 512 * sizeof(float);

                pa_simple* p1 = pa_simple_new(nullptr, "x32emu", PA_STREAM_RECORD,
                                              def_src.c_str(), "X32 Input 1",
                                              &ss1, nullptr, &attr1, &err);
                pa_simple* p2 = p1 ? pa_simple_new(nullptr, "x32emu", PA_STREAM_RECORD,
                                                   src2.c_str(), "X32 Input 2",
                                                   &ss1, nullptr, &attr1, &err)
                                   : nullptr;
                if (p1 && p2) {
                    pa = p1;
                    pa2 = p2;
                    std::fprintf(stderr, "dsp-server: dual-mono inputs: CH1=%s CH2=%s\n",
                                 def_src.c_str(), src2.c_str());
                    stop_flag = false;
                    th = std::thread([this] { run(); });
                    return true;
                }
                if (p1) pa_simple_free(p1);
                if (p2) pa_simple_free(p2);
            }
        }

        const pa_sample_spec ss{PA_SAMPLE_FLOAT32LE, 48000, 2};
        pa_buffer_attr attr{};
        attr.maxlength = static_cast<std::uint32_t>(-1);
        attr.tlength = static_cast<std::uint32_t>(-1);
        attr.prebuf = static_cast<std::uint32_t>(-1);
        attr.minreq = static_cast<std::uint32_t>(-1);
        attr.fragsize = 512 * 2 * sizeof(float);

        const char* dev = dev_match.empty() ? nullptr : dev_match.c_str();
        pa = pa_simple_new(nullptr, "x32emu", PA_STREAM_RECORD, dev,
                           "X32 Audio Input", &ss, nullptr, &attr, &err);
        if (!pa && dev) {
            std::fprintf(stderr, "dsp-server: PulseAudio in dev '%s' failed (%s), using default\n",
                         dev, pa_strerror(err));
            pa = pa_simple_new(nullptr, "x32emu", PA_STREAM_RECORD, nullptr,
                               "X32 Audio Input", &ss, nullptr, &attr, &err);
        }
        if (!pa) {
            std::fprintf(stderr, "dsp-server: pa_simple_new record failed: %s\n",
                         pa_strerror(err));
            return false;
        }
        stop_flag = false;
        th = std::thread([this] { run(); });
        return true;
    }

    void run() {
        raise_audio_thread_priority();
        constexpr std::size_t kChunk = 512;
        if (pa2) {
            float buf1[kChunk];
            float buf2[kChunk];
            float lr[kChunk * 2];
            // Persistent helper thread reads Mic2 concurrently with Mic1 so PipeWire
            // quanta don't stall sequentially and no threads are spawned per chunk.
            std::mutex mu;
            std::condition_variable cv_go, cv_done;
            bool go = false, done = false, exit_t2 = false;
            int rc2 = 0;
            std::thread t2([&] {
                raise_audio_thread_priority();
                for (;;) {
                    std::unique_lock<std::mutex> lk(mu);
                    cv_go.wait(lk, [&] { return go || exit_t2; });
                    if (exit_t2) return;
                    go = false;
                    lk.unlock();
                    int err2 = 0;
                    rc2 = pa_simple_read(pa2, buf2, sizeof(buf2), &err2);
                    lk.lock();
                    done = true;
                    cv_done.notify_one();
                }
            });
            while (!stop_flag.load(std::memory_order_relaxed)) {
                {
                    std::lock_guard<std::mutex> lk(mu);
                    done = false;
                    go = true;
                }
                cv_go.notify_one();
                int err1 = 0;
                const int rc1 = pa_simple_read(pa, buf1, sizeof(buf1), &err1);
                {
                    std::unique_lock<std::mutex> lk(mu);
                    cv_done.wait(lk, [&] { return done; });
                }
                if (rc1 < 0 || rc2 < 0) break;
                for (std::size_t i = 0; i < kChunk; ++i) {
                    lr[2 * i] = buf1[i];
                    lr[2 * i + 1] = buf2[i];
                }
                ring->push_frames(lr, kChunk);
            }
            {
                std::lock_guard<std::mutex> lk(mu);
                exit_t2 = true;
            }
            cv_go.notify_one();
            t2.join();
        } else {
            float buf[kChunk * 2];
            while (!stop_flag.load(std::memory_order_relaxed)) {
                int err = 0;
                if (pa_simple_read(pa, buf, sizeof(buf), &err) < 0) {
                    break;
                }
                ring->push_frames(buf, kChunk);
            }
        }
    }

    void stop() {
        stop_flag = true;
        if (th.joinable()) th.join();
        if (pa) {
            pa_simple_free(pa);
            pa = nullptr;
        }
        if (pa2) {
            pa_simple_free(pa2);
            pa2 = nullptr;
        }
    }
};
#endif

#ifdef _WIN32
struct WinMmAudioOut {
    HWAVEOUT hwo = nullptr;
    HANDLE ev = nullptr;
    AudioRing* ring = nullptr;
    std::atomic<bool> stop_flag{false};
    std::thread th;
    static constexpr int kNumBufs = 4;
    static constexpr std::size_t kChunk = 512;
    WAVEHDR hdrs[kNumBufs]{};
    std::int16_t pcm[kNumBufs][kChunk * 2]{};

    static UINT find_out_dev(const std::string& match) {
        if (match.empty()) return WAVE_MAPPER;
        const UINT n = waveOutGetNumDevs();
        for (UINT i = 0; i < n; ++i) {
            WAVEOUTCAPSA caps{};
            if (waveOutGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                std::string nm(caps.szPname);
                auto it = std::search(nm.begin(), nm.end(), match.begin(), match.end(),
                                      [](char a, char b) {
                                          return std::tolower(static_cast<unsigned char>(a)) ==
                                                 std::tolower(static_cast<unsigned char>(b));
                                      });
                if (it != nm.end()) return i;
            }
        }
        return WAVE_MAPPER;
    }

    bool start(AudioRing* r, const std::string& dev_match) {
        ring = r;
        ev = ::CreateEventA(nullptr, FALSE, FALSE, nullptr);
        if (!ev) return false;
        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = 48000;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = 48000u * 4u;
        const UINT dev_id = find_out_dev(dev_match);
        if (waveOutOpen(&hwo, dev_id, &wfx, reinterpret_cast<DWORD_PTR>(ev), 0,
                        CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            ::CloseHandle(ev);
            ev = nullptr;
            hwo = nullptr;
            return false;
        }
        for (int i = 0; i < kNumBufs; ++i) {
            std::memset(&hdrs[i], 0, sizeof(WAVEHDR));
            std::memset(pcm[i], 0, sizeof(pcm[i]));
            hdrs[i].lpData = reinterpret_cast<LPSTR>(pcm[i]);
            hdrs[i].dwBufferLength = static_cast<DWORD>(sizeof(pcm[i]));
            waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
            waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
        }
        stop_flag = false;
        th = std::thread([this] { run(); });
        return true;
    }

    void run() {
        float fbuf[kChunk * 2];
        while (!stop_flag.load(std::memory_order_relaxed) && ring->size() < 2048) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        while (!stop_flag.load(std::memory_order_relaxed)) {
            bool pushed = false;
            for (int i = 0; i < kNumBufs; ++i) {
                if (hdrs[i].dwFlags & WHDR_DONE) {
                    ring->pop_frames(fbuf, kChunk);
                    for (std::size_t k = 0; k < kChunk * 2; ++k) {
                        const double v = std::max(-1.0, std::min(1.0, static_cast<double>(fbuf[k]))) * 32767.0;
                        pcm[i][k] = static_cast<std::int16_t>(std::lrint(v));
                    }
                    hdrs[i].dwFlags &= ~WHDR_DONE;
                    waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
                    pushed = true;
                }
            }
            if (!pushed) {
                ::WaitForSingleObject(ev, 20);
            }
        }
    }

    void stop() {
        stop_flag = true;
        if (ev) ::SetEvent(ev);
        if (th.joinable()) th.join();
        if (hwo) {
            waveOutReset(hwo);
            for (int i = 0; i < kNumBufs; ++i) {
                if (hdrs[i].dwFlags & WHDR_PREPARED) {
                    waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                }
            }
            waveOutClose(hwo);
            hwo = nullptr;
        }
        if (ev) {
            ::CloseHandle(ev);
            ev = nullptr;
        }
    }
};

struct WinMmAudioIn {
    HWAVEIN hwi = nullptr;
    HANDLE ev = nullptr;
    AudioRing* ring = nullptr;
    std::atomic<bool> stop_flag{false};
    std::thread th;
    static constexpr int kNumBufs = 4;
    static constexpr std::size_t kChunk = 256;
    WAVEHDR hdrs[kNumBufs]{};
    std::int16_t pcm[kNumBufs][kChunk * 2]{};

    static UINT find_in_dev(const std::string& match) {
        if (match.empty()) return WAVE_MAPPER;
        const UINT n = waveInGetNumDevs();
        for (UINT i = 0; i < n; ++i) {
            WAVEINCAPSA caps{};
            if (waveInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                std::string nm(caps.szPname);
                auto it = std::search(nm.begin(), nm.end(), match.begin(), match.end(),
                                      [](char a, char b) {
                                          return std::tolower(static_cast<unsigned char>(a)) ==
                                                 std::tolower(static_cast<unsigned char>(b));
                                      });
                if (it != nm.end()) return i;
            }
        }
        return WAVE_MAPPER;
    }

    bool start(AudioRing* r, const std::string& dev_match) {
        ring = r;
        ev = ::CreateEventA(nullptr, FALSE, FALSE, nullptr);
        if (!ev) return false;
        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = 48000;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = 48000u * 4u;
        const UINT dev_id = find_in_dev(dev_match);
        if (waveInOpen(&hwi, dev_id, &wfx, reinterpret_cast<DWORD_PTR>(ev), 0,
                       CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            ::CloseHandle(ev);
            ev = nullptr;
            hwi = nullptr;
            return false;
        }
        for (int i = 0; i < kNumBufs; ++i) {
            std::memset(&hdrs[i], 0, sizeof(WAVEHDR));
            std::memset(pcm[i], 0, sizeof(pcm[i]));
            hdrs[i].lpData = reinterpret_cast<LPSTR>(pcm[i]);
            hdrs[i].dwBufferLength = static_cast<DWORD>(sizeof(pcm[i]));
            waveInPrepareHeader(hwi, &hdrs[i], sizeof(WAVEHDR));
            waveInAddBuffer(hwi, &hdrs[i], sizeof(WAVEHDR));
        }
        if (waveInStart(hwi) != MMSYSERR_NOERROR) {
            stop();
            return false;
        }
        stop_flag = false;
        th = std::thread([this] { run(); });
        return true;
    }

    void run() {
        float fbuf[kChunk * 2];
        while (!stop_flag.load(std::memory_order_relaxed)) {
            bool got = false;
            for (int i = 0; i < kNumBufs; ++i) {
                if (hdrs[i].dwFlags & WHDR_DONE) {
                    const std::size_t n_frames = std::min<std::size_t>(
                        kChunk, hdrs[i].dwBytesRecorded / 4u);
                    if (n_frames > 0) {
                        for (std::size_t k = 0; k < n_frames * 2; ++k) {
                            fbuf[k] = static_cast<float>(pcm[i][k]) * (1.0f / 32768.0f);
                        }
                        ring->push_frames(fbuf, n_frames);
                    }
                    hdrs[i].dwFlags &= ~WHDR_DONE;
                    waveInAddBuffer(hwi, &hdrs[i], sizeof(WAVEHDR));
                    got = true;
                }
            }
            if (!got) {
                ::WaitForSingleObject(ev, 20);
            }
        }
    }

    void stop() {
        stop_flag = true;
        if (ev) ::SetEvent(ev);
        if (th.joinable()) th.join();
        if (hwi) {
            waveInReset(hwi);
            for (int i = 0; i < kNumBufs; ++i) {
                if (hdrs[i].dwFlags & WHDR_PREPARED) {
                    waveInUnprepareHeader(hwi, &hdrs[i], sizeof(WAVEHDR));
                }
            }
            waveInClose(hwi);
            hwi = nullptr;
        }
        if (ev) {
            ::CloseHandle(ev);
            ev = nullptr;
        }
    }
};
#endif

struct WavWriter {
    std::FILE* f = nullptr;
    std::uint64_t sample_frames = 0;
    std::vector<std::int16_t> buf;

    bool open(const std::string& path) {
        if (path.empty()) return true;
        f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        buf.reserve(8192);
        std::uint8_t hdr[44] = {};
        std::memcpy(hdr + 0, "RIFF", 4);
        std::memcpy(hdr + 8, "WAVE", 4);
        std::memcpy(hdr + 12, "fmt ", 4);
        const std::uint32_t fmt_len = 16;
        const std::uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
        const std::uint32_t rate = 48000, byte_rate = 48000 * 4;
        std::memcpy(hdr + 16, &fmt_len, 4);
        std::memcpy(hdr + 20, &pcm, 2);
        std::memcpy(hdr + 22, &ch, 2);
        std::memcpy(hdr + 24, &rate, 4);
        std::memcpy(hdr + 28, &byte_rate, 4);
        std::memcpy(hdr + 32, &align, 2);
        std::memcpy(hdr + 34, &bits, 2);
        std::memcpy(hdr + 36, "data", 4);
        std::fwrite(hdr, 1, 44, f);
        return true;
    }

    void flush_buf() {
        if (!f || buf.empty()) return;
        std::fwrite(buf.data(), sizeof(std::int16_t), buf.size(), f);
        buf.clear();
    }

    void push(float l, float r) {
        if (!f) return;
        auto clamp16 = [](float x) -> std::int16_t {
            if (!(x == x)) return 0;
            const double scaled = std::max(-1.0, std::min(1.0, static_cast<double>(x))) * 32767.0;
            return static_cast<std::int16_t>(std::lrint(scaled));
        };
        buf.push_back(clamp16(l));
        buf.push_back(clamp16(r));
        ++sample_frames;
        if (buf.size() >= 8192) {
            flush_buf();
        }
    }

    void patch_sizes() {
        if (!f) return;
        flush_buf();
        const std::uint32_t data_bytes = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(sample_frames * 4, 0x7FFFFFF0ull));
        const std::uint32_t riff_bytes = 36u + data_bytes;
        std::fflush(f);
        std::fseek(f, 4, SEEK_SET);
        std::fwrite(&riff_bytes, 4, 1, f);
        std::fseek(f, 40, SEEK_SET);
        std::fwrite(&data_bytes, 4, 1, f);
        std::fseek(f, 0, SEEK_END);
        std::fflush(f);
    }

    void close() {
        if (!f) return;
        patch_sizes();
        std::fclose(f);
        f = nullptr;
    }
};

struct WavReader {
    std::vector<float> samples;
    unsigned n_ch = 0;
    std::uint64_t n_frames = 0;
    std::uint32_t rate = 48000;

    bool open(const std::string& path) {
        samples.clear();
        n_ch = 0;
        n_frames = 0;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::uint8_t riff[12] = {};
        if (std::fread(riff, 1, 12, f) != 12 ||
            std::memcmp(riff, "RIFF", 4) != 0 ||
            std::memcmp(riff + 8, "WAVE", 4) != 0) {
            std::fclose(f);
            return false;
        }
        bool got_fmt = false;
        bool got_data = false;
        std::uint16_t bits = 0;
        while (!got_data) {
            std::uint8_t chdr[8] = {};
            if (std::fread(chdr, 1, 8, f) != 8) break;
            std::uint32_t csz = 0;
            std::memcpy(&csz, chdr + 4, 4);
            if (std::memcmp(chdr, "fmt ", 4) == 0 && csz >= 16) {
                std::vector<std::uint8_t> buf(csz);
                if (std::fread(buf.data(), 1, csz, f) != csz) break;
                std::uint16_t fmt = 0, ch = 0;
                std::memcpy(&fmt, buf.data() + 0, 2);
                std::memcpy(&ch, buf.data() + 2, 2);
                std::memcpy(&rate, buf.data() + 4, 4);
                std::memcpy(&bits, buf.data() + 14, 2);
                if (fmt != 1 || bits != 16 || ch < 1 || ch > 8) {
                    std::fclose(f);
                    return false;
                }
                n_ch = ch;
                got_fmt = true;
            } else if (std::memcmp(chdr, "data", 4) == 0 && got_fmt) {
                const std::size_t frame_bytes = static_cast<std::size_t>(n_ch) * 2u;
                const std::size_t frames = csz / frame_bytes;
                std::vector<std::int16_t> pcm(frames * n_ch);
                const std::size_t got = std::fread(pcm.data(), frame_bytes, frames, f);
                samples.resize(got * n_ch);
                for (std::size_t i = 0; i < got * n_ch; ++i) {
                    samples[i] = static_cast<float>(pcm[i]) * (1.0f / 32768.0f);
                }
                n_frames = got;
                got_data = got > 0;
            } else {
                const long skip = static_cast<long>(csz + (csz & 1u));
                if (std::fseek(f, skip, SEEK_CUR) != 0) break;
            }
            if ((std::memcmp(chdr, "fmt ", 4) == 0 || std::memcmp(chdr, "data", 4) == 0) &&
                (csz & 1u) != 0) {
                std::fseek(f, 1, SEEK_CUR);
            }
        }
        std::fclose(f);
        return got_fmt && got_data;
    }

    bool loaded() const { return n_frames > 0 && n_ch > 0; }
    unsigned channels() const { return n_ch; }
    std::uint64_t num_frames() const { return n_frames; }

    float sample(std::uint64_t frame, unsigned ch) const {
        if (!loaded() || ch >= n_ch) return 0.0f;
        return samples[(frame % n_frames) * n_ch + ch];
    }
};

constexpr unsigned kBlockFrames = 16;
constexpr std::uint64_t kSampleSteps = 5541;

struct CoSimState {
    DspServerOptions opts;
    SharcCore dsp[2]; // 0 = Mix, 1 = FX

    // Live boot / verify tracking
    bool booted[2] = {false, false};
    std::uint32_t verify_reply[2] = {0, 0};
    std::uint64_t words[2] = {0, 0};

    // Double-buffered inter-DSP SPORT fabric over 16-sample blocks
    std::uint32_t mix_to_fx[2][kBlockFrames][2][16] = {}; // [bank][blk_f][SP4A=FX5-8 / SP4B=FX1-4][slot]
    std::uint32_t fx_to_mix[2][kBlockFrames][3][16] = {}; // [bank][blk_f][SP3A=FX5-8 / SP3B=FX1-4 / SP2A=Aux7-8][slot]
    unsigned rd_bank = 0;
    unsigned wr_bank = 1;
    unsigned mix_blk_f = 0;
    unsigned fx_blk_f = 0;
    unsigned blk_pos = 0;

    // Live CoreAudio input staging per block
    float in_blk[kBlockFrames * 2] = {};
    bool use_in_ring = false;
    AudioRing in_ring;

    // Main L/R telemetry (Mix SP7B slot 0/1)
    double main_l_sumsq = 0.0;
    double main_r_sumsq = 0.0;
    std::uint64_t main_rms_n = 0;
    double last_main_l_dbfs = -999.0;
    double last_main_r_dbfs = -999.0;
    float cur_l = 0.0f, cur_r = 0.0f;

    // FPGA routing matrix (CSPI2 0x0007xxxx writes forwarded by QEMU as cs=2).
    // addr = 0x70000 + ((dst_ch & 7) << 5) + dst_blk ; val = ((src_ch & 7) << 5) + src_blk
    std::uint32_t route_val[8][32] = {};      // raw value last written [dst_ch][dst_blk]
    bool route_seen[8][32] = {};
    std::uint32_t route_pending_addr = 0;
    unsigned card_rate_code = 0; // 0=48kHz, 1=44.1kHz, 2=96kHz/other
    unsigned card_ifc = 0;       // 0=FireWire, 1=USB (X-UF)
    unsigned card_mode = 0;      // active I/O mode index
    unsigned card_adat_clk = 0;  // ADAT clock mode ('4','0'..'3')
    unsigned card_adat_wc = 0;   // ADAT WC term (0=N, 1=Y)
    unsigned card_madi_64 = 0;   // MADI 0=56ch, 1=64ch
    unsigned card_madi_tx = 0;
    unsigned card_madi_rx = 0;
    char card_madi_src = '-';    // '-', 'O', 'C', 'B'
    unsigned card_live_src = 0;  // X-LIVE/UREC 0=Card/SD, 1=USB
    unsigned card_live_state = 0;// 0=stop, 1=play, 2=pause, 3=rec
    unsigned card_in_ch = 32;    // resolved active Card IN channels
    unsigned card_out_ch = 32;   // resolved active Card OUT channels
    std::uint64_t card_live_cmds = 0;
    std::uint64_t card_live_frames = 0;
    std::uint64_t card_bridge_rx_frames = 0;
    std::uint64_t card_bridge_tx_frames = 0;
    std::uint64_t card_resets = 0;
    float card_in_frame[32] = {};
    float card_out_frame[32] = {};
    bool use_card_bridge = false;
    SockHandle card_srv = kInvalidSock;
    SockHandle card_cli = kInvalidSock;
    std::uint32_t card_seq = 0;
    std::FILE* xlive_f = nullptr;
    std::uint64_t xlive_rec_frames = 0;

    static void resolve_card_ch(unsigned pad, unsigned mode, unsigned madi64,
                                unsigned& in_ch, unsigned& out_ch) {
        if (pad == 1) {
            // X-USB / DN32-USB: 32/32, 16/16, 32/8, 8/32, 8/8, 2/2
            static constexpr unsigned kIn[6]  = {32, 16, 32, 8, 8, 2};
            static constexpr unsigned kOut[6] = {32, 16, 8, 32, 8, 2};
            const unsigned m = std::min(mode, 5u);
            in_ch = kIn[m]; out_ch = kOut[m];
        } else if (pad == 2) {
            // X-UF / X-UFW: 32/32, 16/16, 8/8, 2/2
            static constexpr unsigned kCh[4] = {32, 16, 8, 2};
            const unsigned m = std::min(mode, 3u);
            in_ch = kCh[m]; out_ch = kCh[m];
        } else if (pad == 6) {
            // X-LIVE / X-UREC / DN32-LIVE / DN32-UREC: 32/32, 16/16, 8/8, 32/8, 8/32, 2/2
            static constexpr unsigned kIn[6]  = {32, 16, 8, 32, 8, 2};
            static constexpr unsigned kOut[6] = {32, 16, 8, 8, 32, 2};
            const unsigned m = std::min(mode, 5u);
            in_ch = kIn[m]; out_ch = kOut[m];
        } else if (pad == 5) {
            // X-MADI / DN32-MADI: 56 or 64 ch (X32 routes 32 active slots at a time)
            in_ch = out_ch = madi64 ? 64u : 56u;
        } else {
            // X-ADAT, X-DANTE, X-WSG, DN32-*
            in_ch = out_ch = 32u;
        }
    }

    void xlive_close() {
        if (!xlive_f) return;
        if (card_live_state == 3) {
            const std::uint32_t data_bytes =
                static_cast<std::uint32_t>(std::min<std::uint64_t>(
                    xlive_rec_frames * 32u * 4u, 0xFFFFFFFFull - 36u));
            const std::uint32_t riff_bytes = data_bytes + 36u;
            std::fseek(xlive_f, 4, SEEK_SET);
            std::fwrite(&riff_bytes, 4, 1, xlive_f);
            std::fseek(xlive_f, 40, SEEK_SET);
            std::fwrite(&data_bytes, 4, 1, xlive_f);
        }
        std::fclose(xlive_f);
        xlive_f = nullptr;
    }

    void xlive_handle_cmd(unsigned op) {
        ++card_live_cmds;
        if (op == 'D') { // STOP
            xlive_close();
            card_live_state = 0;
            return;
        }
        if (op == 'E') { // PAUSE
            if (card_live_state == 1 || card_live_state == 3) card_live_state = 2;
            return;
        }
        if (opts.xlive_dir.empty()) return;
        const std::string path = opts.xlive_dir + "/session_001.wav";
        if (op == 'C') { // REC (32-ch 48 kHz IEEE-754 float WAV)
            xlive_close();
            xlive_f = std::fopen(path.c_str(), "wb");
            if (!xlive_f) return;
            std::uint8_t hdr[44] = {};
            std::memcpy(hdr + 0, "RIFF", 4);
            std::memcpy(hdr + 8, "WAVE", 4);
            std::memcpy(hdr + 12, "fmt ", 4);
            const std::uint32_t fmt_len = 16, rate = 48000, byte_rate = 48000u * 32u * 4u;
            const std::uint16_t fmt = 3, ch = 32, align = 32u * 4u, bits = 32;
            std::memcpy(hdr + 16, &fmt_len, 4);
            std::memcpy(hdr + 20, &fmt, 2);
            std::memcpy(hdr + 22, &ch, 2);
            std::memcpy(hdr + 24, &rate, 4);
            std::memcpy(hdr + 28, &byte_rate, 4);
            std::memcpy(hdr + 32, &align, 2);
            std::memcpy(hdr + 34, &bits, 2);
            std::memcpy(hdr + 36, "data", 4);
            std::fwrite(hdr, 1, 44, xlive_f);
            xlive_rec_frames = 0;
            card_live_state = 3;
        } else if (op == 'F') { // PLAY
            xlive_close();
            xlive_f = std::fopen(path.c_str(), "rb");
            if (!xlive_f) return;
            std::fseek(xlive_f, 44, SEEK_SET);
            card_live_state = 1;
        }
    }

    void card_bridge_tick() {
        if (!use_card_bridge) return;
        if (card_cli == kInvalidSock && card_srv != kInvalidSock) {
            if (wait_sock_readable(card_srv, 0) > 0) {
                card_cli = ::accept(card_srv, nullptr, nullptr);
                if (card_cli != kInvalidSock) {
                    set_sock_nonblock(card_cli, true);
                }
            }
        }
        if (card_cli == kInvalidSock) return;
        struct CardHdr {
            std::uint32_t magic;    // 'CRD2' = 0x32445243
            std::uint32_t seq;
            std::uint32_t frames;   // 1 frame per tick
            std::uint32_t channels; // 32
        } hdr{0x32445243u, card_seq++, 1u, 32u};
        std::uint8_t pkt[16 + 32 * 4];
        std::memcpy(pkt, &hdr, 16);
        std::memcpy(pkt + 16, card_out_frame, 32 * 4);
        const auto sent = ::send(card_cli, reinterpret_cast<const char*>(pkt), sizeof(pkt),
#ifdef MSG_NOSIGNAL
                                 MSG_NOSIGNAL
#else
                                 0
#endif
        );
        if (sent == static_cast<decltype(sent)>(sizeof(pkt))) {
            ++card_bridge_tx_frames;
        } else if (sent == 0) {
            close_sock(card_cli);
            card_cli = kInvalidSock;
            return;
        }
        std::uint8_t rxp[16 + 32 * 4];
        const auto got = ::recv(card_cli, reinterpret_cast<char*>(rxp), sizeof(rxp), 0);
        if (got == static_cast<decltype(got)>(sizeof(rxp))) {
            std::uint32_t magic = 0;
            std::memcpy(&magic, rxp, 4);
            if (magic == 0x32445243u) {
                std::memcpy(card_in_frame, rxp + 16, 32 * 4);
                ++card_bridge_rx_frames;
            }
        } else if (got == 0) {
            close_sock(card_cli);
            card_cli = kInvalidSock;
        }
    }
    std::uint8_t preamp_pad[32] = {};
    std::uint8_t preamp_range[32] = {};
    std::uint8_t preamp_step[32] = {};
    std::uint8_t preamp_48v[32] = {};
    bool preamp_valid[32] = {};
    std::uint64_t preamp_updates = 0;
    std::uint64_t route_writes = 0;
    std::uint64_t route_changes = 0;

    void fpga_route_write(std::uint32_t addr, std::uint32_t val) {
        ++route_writes;
        const unsigned dst_blk = addr & 0x1Fu;
        const unsigned dst_ch = (addr >> 5) & 7u;
        if (!route_seen[dst_ch][dst_blk] || route_val[dst_ch][dst_blk] != val) {
            ++route_changes;
            if (opts.verbose) {
                std::fprintf(stderr,
                             "dsp-server: FPGA route dst(blk=%u ch=%u) <= src(blk=%u ch=%u) [addr=%05x val=%03x]\n",
                             dst_blk, dst_ch, val & 0x1Fu, (val >> 5) & 7u, addr, val);
            }
        }
        route_seen[dst_ch][dst_blk] = true;
        route_val[dst_ch][dst_blk] = val;
    }

    WavWriter wav;
    WavReader wav_in;
    AudioRing ring;
    bool use_ring = false;

    void write_stats() {
        if (opts.stats_path.empty()) return;
        const std::string tmp = opts.stats_path + ".tmp";
        std::FILE* f = std::fopen(tmp.c_str(), "w");
        if (!f) return;
        float tgt_gain = 0.0f, cur_gain = 0.0f;
        if (booted[0]) {
            const std::uint32_t u0 = dsp[0].read_dm(0xC088E);
            const std::uint32_t u1 = dsp[0].read_dm(0xE0ED3);
            std::memcpy(&tgt_gain, &u0, 4);
            std::memcpy(&cur_gain, &u1, 4);
        }
        unsigned mix_fx_mask = 0, fx_mix_mask = 0;
        float mfx0_peak = 0.0f, mfx1_peak = 0.0f;
        float fx0_peak = 0.0f, fx1_peak = 0.0f;
        for (unsigned c = 0; c < 2; ++c) {
            for (unsigned s = 0; s < 8; ++s) {
                const std::uint32_t w = mix_to_fx[rd_bank][0][c][s];
                if (w != 0) mix_fx_mask |= 1u << (c * 8 + s);
                float fv = 0.0f;
                std::memcpy(&fv, &w, 4);
                if (std::isfinite(fv)) {
                    if (c == 0 && s < 2) mfx0_peak = std::max(mfx0_peak, std::fabs(fv));
                    if (c == 1 && s < 2) mfx1_peak = std::max(mfx1_peak, std::fabs(fv));
                }
            }
        }
        for (unsigned b = 0; b < 3; ++b) {
            for (unsigned s = 0; s < 8; ++s) {
                const std::uint32_t w = fx_to_mix[rd_bank][0][b][s];
                if (w != 0) fx_mix_mask |= 1u << (b * 8 + s);
                float fv = 0.0f;
                std::memcpy(&fv, &w, 4);
                if (std::isfinite(fv)) {
                    if (b == 0 && s < 2) fx0_peak = std::max(fx0_peak, std::fabs(fv));
                    if (b == 1 && s < 2) fx1_peak = std::max(fx1_peak, std::fabs(fv));
                }
            }
        }
        std::fprintf(f,
                     "mix_words=%llu\n"
                     "fx_words=%llu\n"
                     "mix_booted=%d\n"
                     "fx_booted=%d\n"
                     "mix_verify_reply=%08x\n"
                     "fx_verify_reply=%08x\n"
                     "frames=%llu\n"
                     "mix_irqs=%llu\n"
                     "fx_irqs=%llu\n"
                     "mix_unsupported=%llu\n"
                     "fx_unsupported=%llu\n"
                     "ch1_target_gain=%.7g\n"
                     "ch1_working_gain=%.7g\n"
                     "main_l_dbfs=%.4f\n"
                     "main_r_dbfs=%.4f\n"
                     "fpga_route_writes=%llu\n"
                     "fpga_route_changes=%llu\n"
                     "out_underruns=%llu\n"
                     "in_underruns=%llu\n"
                     "mix_fx_mask=%04x\n"
                     "fx_mix_mask=%06x\n"
                     "mfx0_peak=%.6g\n"
                     "mfx1_peak=%.6g\n"
                     "fx0_peak=%.6g\n"
                     "fx1_peak=%.6g\n"
                     "card_in_ch=%u\n"
                     "card_out_ch=%u\n"
                     "card_rate_code=%u\n"
                     "card_ifc=%u\n"
                     "card_mode=%u\n"
                     "card_adat_clk=%u\n"
                     "card_adat_wc=%u\n"
                     "card_madi_64=%u\n"
                     "card_madi_src=%c\n"
                     "card_live_src=%u\n"
                     "card_live_state=%u\n"
                     "card_live_cmds=%llu\n"
                     "card_live_frames=%llu\n"
                     "card_bridge_rx_frames=%llu\n"
                     "card_bridge_tx_frames=%llu\n"
                     "card_resets=%llu\n",
                     static_cast<unsigned long long>(words[0]),
                     static_cast<unsigned long long>(words[1]),
                     booted[0] ? 1 : 0,
                     booted[1] ? 1 : 0,
                     verify_reply[0],
                     verify_reply[1],
                     static_cast<unsigned long long>(dsp[0].frames),
                     static_cast<unsigned long long>(dsp[0].interrupts_taken),
                     static_cast<unsigned long long>(dsp[1].interrupts_taken),
                     static_cast<unsigned long long>(dsp[0].unsupported),
                     static_cast<unsigned long long>(dsp[1].unsupported),
                     tgt_gain,
                     cur_gain,
                     last_main_l_dbfs,
                     last_main_r_dbfs,
                     static_cast<unsigned long long>(route_writes),
                     static_cast<unsigned long long>(route_changes),
                     static_cast<unsigned long long>(ring.underruns.load()),
                     static_cast<unsigned long long>(in_ring.underruns.load()),
                     mix_fx_mask,
                     fx_mix_mask,
                     mfx0_peak,
                     mfx1_peak,
                     fx0_peak,
                     fx1_peak,
                     card_in_ch,
                     card_out_ch,
                     card_rate_code,
                     card_ifc,
                     card_mode,
                     card_adat_clk,
                     card_adat_wc,
                     card_madi_64,
                     card_madi_src,
                     card_live_src,
                     card_live_state,
                     static_cast<unsigned long long>(card_live_cmds),
                     static_cast<unsigned long long>(card_live_frames),
                     static_cast<unsigned long long>(card_bridge_rx_frames),
                     static_cast<unsigned long long>(card_bridge_tx_frames),
                     static_cast<unsigned long long>(card_resets));
        std::fclose(f);
#ifdef _WIN32
        ::MoveFileExA(tmp.c_str(), opts.stats_path.c_str(), MOVEFILE_REPLACE_EXISTING);
#else
        std::rename(tmp.c_str(), opts.stats_path.c_str());
#endif
    }
};

std::uint32_t mix_rx(void* ctx, unsigned n, unsigned ch, unsigned slot,
                     std::uint64_t frame) {
    auto* st = static_cast<CoSimState*>(ctx);
    const unsigned f = st->mix_blk_f;
    // SP3B <= FX SP2A (Aux7-8/Osc), SP2A <= FX SP3A (FX5..8), SP2B <= FX SP3B (FX1..4)
    if (n == 3 && ch == 1 && slot < 16) {
        return st->fx_to_mix[st->rd_bank][f][2][slot];
    }
    if (n == 2 && ch == 0 && slot < 16) {
        return st->fx_to_mix[st->rd_bank][f][0][slot];
    }
    if (n == 2 && ch == 1 && slot < 16) {
        return st->fx_to_mix[st->rd_bank][f][1][slot];
    }
    if (slot >= 8) return 0;
    int chan_idx = -1;
    if (n == 0) chan_idx = static_cast<int>(ch * 8 + slot);
    else if (n == 1) chan_idx = static_cast<int>(16 + ch * 8 + slot);
    else if (n == 3 && ch == 0) chan_idx = static_cast<int>(32 + slot);
    if (chan_idx < 0) return 0;

    // Resolve through live FPGA routing matrix (CSPI2 0x00070000..0x000700FF).
    unsigned dst_blk = 0xFFu;
    if (n == 0) dst_blk = ch;
    else if (n == 1) dst_blk = 2u + ch;
    else if (n == 3 && ch == 0) dst_blk = 22u;
    int ext_ch = chan_idx;
    if (dst_blk < 32u && st->route_seen[slot][dst_blk]) {
        const std::uint32_t rv = st->route_val[slot][dst_blk];
        const unsigned src_blk = rv & 0x1Fu;
        const unsigned src_ch = (rv >> 5) & 7u;
        switch (src_blk) {
        case 0: ext_ch = -1; break;                         // OFF
        case 1: ext_ch = static_cast<int>(src_ch); break;   // Local 1-8
        case 3: ext_ch = static_cast<int>(8u + src_ch); break;  // Local 9-16 (rev-A remap)
        case 2: ext_ch = static_cast<int>(16u + src_ch); break; // Local 17-24
        case 4: ext_ch = static_cast<int>(24u + src_ch); break; // Local 25-32
        case 26: ext_ch = static_cast<int>(32u + src_ch); break;// Aux In 1-6 / TB
        default:
            if (src_blk >= 5u && src_blk <= 20u) {
                ext_ch = static_cast<int>(40u + (src_blk - 5u) * 8u + src_ch);
            } else {
                ext_ch = -1;
            }
            break;
        }
    }
    if (ext_ch < 0) return 0;

    if (ext_ch >= 136 && ext_ch < 168) {
        const unsigned card_ch = static_cast<unsigned>(ext_ch - 136);
        if (card_ch < std::min(st->card_in_ch, 32u)) {
            float sample = 0.0f;
            if (st->use_card_bridge && st->card_cli != kInvalidSock) {
                sample = st->card_in_frame[card_ch];
            } else if (st->card_live_state == 1 && st->xlive_f) {
                sample = st->card_in_frame[card_ch];
            }
            const double clamped = std::max(-1.0, std::min(1.0, static_cast<double>(sample)));
            return static_cast<std::uint32_t>(
                static_cast<std::int32_t>(clamped * 2147483647.0));
        }
        return 0;
    }

    if (st->wav_in.loaded()) {
        const int in0 = static_cast<int>(st->opts.audio_in_ch ? st->opts.audio_in_ch - 1 : 0);
        const int ch_off = ext_ch - in0;
        if (ch_off >= 0 && static_cast<unsigned>(ch_off) < st->wav_in.channels()) {
            const double v = std::max(
                -1.0, std::min(1.0, static_cast<double>(st->wav_in.sample(
                                        frame, static_cast<unsigned>(ch_off)))));
            return static_cast<std::uint32_t>(
                static_cast<std::int32_t>(v * 2147483647.0));
        }
        return 0;
    }

    if (st->use_in_ring) {
        const int in0 = static_cast<int>(st->opts.audio_in_ch ? st->opts.audio_in_ch - 1 : 0);
        if (ext_ch == in0 || ext_ch == in0 + 1) {
            const float sample = st->in_blk[f * 2 + (ext_ch - in0)];
            const double clamped = std::max(-1.0, std::min(1.0, static_cast<double>(sample)));
            return static_cast<std::uint32_t>(
                static_cast<std::int32_t>(clamped * 2147483647.0));
        }
        return 0;
    }

    // Synthetic test tone channel
    if (st->opts.tone_ch <= 0) return 0;
    if (ext_ch != st->opts.tone_ch - 1) return 0;

    const double v = st->opts.tone_amp *
                     std::sin(2.0 * 3.14159265358979323846 *
                              st->opts.tone_freq *
                              static_cast<double>(frame) / 48000.0);
    return static_cast<std::uint32_t>(
        static_cast<std::int32_t>(v * 2147483647.0));
}

void mix_tx(void* ctx, unsigned n, unsigned ch, unsigned slot,
            std::uint64_t, std::uint32_t value) {
    auto* st = static_cast<CoSimState*>(ctx);
    const unsigned f = st->mix_blk_f;
    if (n == 4 && slot < 16) {
        st->mix_to_fx[st->wr_bank][f][ch & 1][slot] = value;
        return;
    }
    const bool is_monitor = (st->opts.out_tap == "monitor");
    const unsigned tap_n = is_monitor ? 7u : 5u;
    const unsigned tap_ch = is_monitor ? 0u : 1u;
    if (n == tap_n && ch == tap_ch) {
        if (slot == 6) {
            st->cur_l = static_cast<float>(
                static_cast<double>(static_cast<std::int32_t>(value)) /
                2147483648.0);
            st->main_l_sumsq += static_cast<double>(st->cur_l) * st->cur_l;
        } else if (slot == 7) {
            st->cur_r = static_cast<float>(
                static_cast<double>(static_cast<std::int32_t>(value)) /
                2147483648.0);
            st->main_r_sumsq += static_cast<double>(st->cur_r) * st->cur_r;
            ++st->main_rms_n;
            st->wav.push(st->cur_l, st->cur_r);
            if (st->use_ring && st->booted[0] && st->booted[1]) {
                st->ring.push(st->cur_l, st->cur_r);
            }
            // Capture stereo Main L/R into Card Out ch 0/1 when no dedicated card tap writes it.
            st->card_out_frame[0] = st->cur_l;
            st->card_out_frame[1] = st->cur_r;
            if (st->card_live_state == 3 && st->xlive_f) {
                std::fwrite(st->card_out_frame, sizeof(float), 32, st->xlive_f);
                ++st->xlive_rec_frames;
                ++st->card_live_frames;
            } else if (st->card_live_state == 1 && st->xlive_f) {
                if (std::fread(st->card_in_frame, sizeof(float), 32, st->xlive_f) == 32) {
                    ++st->card_live_frames;
                } else {
                    st->xlive_close();
                    st->card_live_state = 0;
                }
            }
            st->card_bridge_tick();
            if (st->main_rms_n >= 1024) {
                const double rl = std::sqrt(st->main_l_sumsq / st->main_rms_n);
                const double rr = std::sqrt(st->main_r_sumsq / st->main_rms_n);
                st->last_main_l_dbfs = rl > 1e-12 ? 20.0 * std::log10(rl) : -200.0;
                st->last_main_r_dbfs = rr > 1e-12 ? 20.0 * std::log10(rr) : -200.0;
                st->main_l_sumsq = 0.0;
                st->main_r_sumsq = 0.0;
                st->main_rms_n = 0;
            }
        }
    }
}

std::uint32_t fx_rx(void* ctx, unsigned n, unsigned ch, unsigned slot,
                    std::uint64_t) {
    auto* st = static_cast<CoSimState*>(ctx);
    if (n == 0 && slot < 16) {
        // FX SP0A (ch=0) = FX5..8 from Mix SP4A; FX SP0B (ch=1) = FX1..4 from Mix SP4B.
        return st->mix_to_fx[st->rd_bank][st->fx_blk_f][ch & 1][slot];
    }
    return 0;
}

void fx_tx(void* ctx, unsigned n, unsigned ch, unsigned slot,
           std::uint64_t, std::uint32_t value) {
    auto* st = static_cast<CoSimState*>(ctx);
    if (slot >= 16) return;
    const unsigned f = st->fx_blk_f;
    if (n == 3 && ch == 0) st->fx_to_mix[st->wr_bank][f][0][slot] = value;
    else if (n == 3 && ch == 1) st->fx_to_mix[st->wr_bank][f][1][slot] = value;
    else if (n == 2 && ch == 0) st->fx_to_mix[st->wr_bank][f][2][slot] = value;
}

// Persistent FX worker thread running lockstep blocks in parallel with Mix main thread.
// Uses an atomic spin-then-wait generation barrier to eliminate per-block futex storms.
class ParallelCoSimRunner {
public:
    CoSimState& st;
    std::uint64_t cur_cycle = 0;
    std::uint64_t next_sport = kSampleSteps;

    explicit ParallelCoSimRunner(CoSimState& s) : st(s) {
        fx_thread_ = std::thread([this] { worker_loop(); });
    }

    ~ParallelCoSimRunner() {
        stop_.store(true, std::memory_order_release);
        const std::uint64_t seq = ++local_seq_;
        work_seq_.store(seq, std::memory_order_seq_cst);
        {
            std::lock_guard<std::mutex> lk(mu_);
            cv_work_.notify_one();
        }
        if (fx_thread_.joinable()) fx_thread_.join();
    }

    void advance(std::uint64_t cycles) {
        const std::uint64_t target = cur_cycle + cycles;
        while (cur_cycle < target && !g_stop) {
            const std::uint64_t avail_frames = kBlockFrames - st.blk_pos;
            const std::uint64_t block_end_sport =
                next_sport + (avail_frames - 1) * kSampleSteps;
            const std::uint64_t slice_end = std::min(target, block_end_sport);

            unsigned n_ticks = 0;
            if (slice_end >= next_sport) {
                n_ticks = static_cast<unsigned>((slice_end - next_sport) / kSampleSteps + 1);
            }
            if (st.use_in_ring && n_ticks > 0 && st.booted[0]) {
                st.in_ring.pop_frames_hold(&st.in_blk[st.blk_pos * 2], n_ticks);
            }

            const bool run_fx = st.booted[1];
            const std::uint64_t c0 = cur_cycle;
            const std::uint64_t ns0 = next_sport;
            const unsigned bp0 = st.blk_pos;
            std::uint64_t seq = 0;

            if (run_fx) {
                job_c0_ = c0;
                job_c1_ = slice_end;
                job_ns_ = ns0;
                job_bp_ = bp0;
                seq = ++local_seq_;
                work_seq_.store(seq, std::memory_order_seq_cst);
                if (worker_sleeping_.load(std::memory_order_seq_cst)) {
                    std::lock_guard<std::mutex> lk(mu_);
                    cv_work_.notify_one();
                }
            }

            if (st.booted[0]) {
                run_core_slice(st.dsp[0], &st.mix_blk_f, c0, slice_end, ns0, bp0);
            }

            if (run_fx) {
                if (ack_seq_.load(std::memory_order_acquire) < seq) {
                    for (int spin = 0; spin < 256; ++spin) {
                        x32_cpu_pause();
                        if (ack_seq_.load(std::memory_order_acquire) >= seq) break;
                    }
                    if (ack_seq_.load(std::memory_order_acquire) < seq) {
                        main_sleeping_.store(true, std::memory_order_seq_cst);
                        if (ack_seq_.load(std::memory_order_seq_cst) < seq) {
                            std::unique_lock<std::mutex> lk(mu_);
                            cv_done_.wait(lk, [this, seq] {
                                return ack_seq_.load(std::memory_order_acquire) >= seq;
                            });
                        }
                        main_sleeping_.store(false, std::memory_order_relaxed);
                    }
                }
            }

            cur_cycle = slice_end;
            next_sport += static_cast<std::uint64_t>(n_ticks) * kSampleSteps;
            st.blk_pos += n_ticks;
            if (st.blk_pos >= kBlockFrames) {
                st.blk_pos = 0;
                st.rd_bank ^= 1u;
                st.wr_bank ^= 1u;
            }
        }
    }

private:
    std::mutex mu_;
    std::condition_variable cv_work_;
    std::condition_variable cv_done_;
    std::thread fx_thread_;
    std::atomic<std::uint64_t> work_seq_{0};
    std::atomic<std::uint64_t> ack_seq_{0};
    std::atomic<bool> worker_sleeping_{false};
    std::atomic<bool> main_sleeping_{false};
    std::atomic<bool> stop_{false};
    std::uint64_t local_seq_ = 0;
    std::uint64_t job_c0_ = 0, job_c1_ = 0, job_ns_ = 0;
    unsigned job_bp_ = 0;

    static void run_core_slice(SharcCore& core, unsigned* blk_f_ptr,
                               std::uint64_t c0, std::uint64_t c1,
                               std::uint64_t ns, unsigned bp) {
        std::uint64_t c = c0;
        std::uint64_t next_s = ns;
        unsigned f = bp;
        while (c < c1) {
            const std::uint64_t step_to = std::min(c1, next_s);
            const std::uint64_t chunk = step_to - c;
            if (chunk > 0) {
                core.run_cycles(chunk);
                c += chunk;
            }
            if (c >= next_s) {
                *blk_f_ptr = f;
                core.sport_frame();
                ++f;
                next_s += kSampleSteps;
            }
        }
    }

    void worker_loop() {
        std::uint64_t next_seq = 1;
        while (true) {
            std::uint64_t s = work_seq_.load(std::memory_order_acquire);
            if (s < next_seq) {
                for (int spin = 0; spin < 256; ++spin) {
                    x32_cpu_pause();
                    s = work_seq_.load(std::memory_order_acquire);
                    if (s >= next_seq) break;
                }
                if (s < next_seq) {
                    worker_sleeping_.store(true, std::memory_order_seq_cst);
                    if (work_seq_.load(std::memory_order_seq_cst) < next_seq) {
                        std::unique_lock<std::mutex> lk(mu_);
                        cv_work_.wait(lk, [this, next_seq] {
                            return work_seq_.load(std::memory_order_acquire) >= next_seq;
                        });
                    }
                    worker_sleeping_.store(false, std::memory_order_relaxed);
                }
            }
            if (stop_.load(std::memory_order_acquire)) return;
            run_core_slice(st.dsp[1], &st.fx_blk_f, job_c0_, job_c1_, job_ns_, job_bp_);
            ack_seq_.store(next_seq, std::memory_order_seq_cst);
            if (main_sleeping_.load(std::memory_order_seq_cst)) {
                std::lock_guard<std::mutex> lk(mu_);
                cv_done_.notify_one();
            }
            ++next_seq;
        }
    }
};

} // namespace

void list_audio_devices() {
#ifdef __APPLE__
    AudioObjectPropertyAddress pa{
        kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain};
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &pa, 0, nullptr, &sz) != noErr ||
        sz == 0) {
        std::printf("No CoreAudio devices found.\n");
        return;
    }
    std::vector<AudioDeviceID> devs(sz / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &pa, 0, nullptr, &sz, devs.data()) !=
        noErr) {
        std::printf("Failed to query CoreAudio devices.\n");
        return;
    }

    AudioDeviceID def_in = 0, def_out = 0;
    UInt32 dsz = sizeof(AudioDeviceID);
    AudioObjectPropertyAddress pin{
        kAudioHardwarePropertyDefaultInputDevice, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain};
    AudioObjectPropertyAddress pout{
        kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain};
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &pin, 0, nullptr, &dsz, &def_in);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &pout, 0, nullptr, &dsz, &def_out);

    std::printf("%-4s %-4s %-34s %5s %5s %8s\n", "IN", "OUT", "NAME", "IN_CH", "OUT_CH", "RATE");
    for (AudioDeviceID dev : devs) {
        const unsigned in_ch = device_channels(dev, kAudioObjectPropertyScopeInput);
        const unsigned out_ch = device_channels(dev, kAudioObjectPropertyScopeOutput);
        Float64 rate = 0.0;
        UInt32 rsz = sizeof(rate);
        AudioObjectPropertyAddress pr{
            kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain};
        AudioObjectGetPropertyData(dev, &pr, 0, nullptr, &rsz, &rate);
        std::string nm = device_name(dev);
        std::printf("%-4s %-4s %-34s %5u %5u %8.0f\n",
                    dev == def_in ? "*" : "",
                    dev == def_out ? "*" : "",
                    nm.c_str(), in_ch, out_ch, rate);
    }
#elif defined(_WIN32)
    std::printf("WinMM Audio Output Devices:\n");
    const UINT n_out = waveOutGetNumDevs();
    for (UINT i = 0; i < n_out; ++i) {
        WAVEOUTCAPSA caps{};
        if (waveOutGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            std::printf("  OUT[%u]: %s (ch=%u)\n", i, caps.szPname, caps.wChannels);
        }
    }
    std::printf("WinMM Audio Input Devices:\n");
    const UINT n_in = waveInGetNumDevs();
    for (UINT i = 0; i < n_in; ++i) {
        WAVEINCAPSA caps{};
        if (waveInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            std::printf("  IN [%u]: %s (ch=%u)\n", i, caps.szPname, caps.wChannels);
        }
    }
#elif defined(__linux__)
    std::printf("PulseAudio/PipeWire active (use `pactl list short sinks` / `sources`).\n");
#else
    std::printf("Audio device enumeration is not supported on this platform.\n");
#endif
}

int run_dsp_bench(const std::string& rec_path, double seconds, bool verbose) {
    std::ifstream ifs(rec_path);
    if (!ifs) {
        std::fprintf(stderr, "dsp-bench: failed to open %s\n", rec_path.c_str());
        return 1;
    }
    struct RecItem { std::int64_t t; unsigned cs; std::uint32_t w; };
    std::vector<RecItem> rec[2];
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.empty() || line[0] == '#') continue;
        long long t = 0;
        unsigned cs = 0, w = 0;
        if (std::sscanf(line.c_str(), "%lld %u %x", &t, &cs, &w) == 3 && cs < 2) {
            rec[cs].push_back({static_cast<std::int64_t>(t), cs, static_cast<std::uint32_t>(w)});
        }
    }
    if (rec[0].empty() || rec[1].empty()) {
        std::fprintf(stderr, "dsp-bench: recording %s missing CS0 or CS1 words\n",
                     rec_path.c_str());
        return 1;
    }

    CoSimState st;
    st.opts.tone_ch = 1;
    st.opts.tone_freq = 1000.0;
    st.opts.tone_amp = 0.25;
    st.opts.verbose = verbose;
    for (int i = 0; i < 2; ++i) {
        st.dsp[i].boot_reset_spi_slave();
        st.dsp[i].io_ctx = &st;
    }
    st.dsp[0].rx_source = mix_rx;
    st.dsp[0].tx_sink = mix_tx;
    st.dsp[1].rx_source = fx_rx;
    st.dsp[1].tx_sink = fx_tx;

    constexpr double kCclk = 266.0e6;
    auto boot_one = [&](unsigned cs) {
        const auto& v = rec[cs];
        const std::int64_t t0 = v[0].t;
        std::size_t boot_end = 0;
        for (std::size_t i = 0; i + 5 < v.size(); ++i) {
            if (v[i].w == 0xFEDCBA98u && v[i + 1].w == 0x0009800Cu &&
                v[i + 2].w == 2u && v[i + 3].w == 0u &&
                v[i + 4].w == 0u && v[i + 5].w == 0u) {
                boot_end = i + 6;
                break;
            }
        }
        std::uint64_t ran = 0;
        std::uint32_t reply = 0;
        for (std::size_t i = 0; i < boot_end; ++i) {
            const std::uint64_t target = static_cast<std::uint64_t>(
                static_cast<double>(v[i].t - t0) * kCclk / 1e9);
            while (ran < target) {
                const std::uint64_t next_s = ((ran / kSampleSteps) + 1) * kSampleSteps;
                const std::uint64_t chunk = std::min(target, next_s) - ran;
                if (chunk > 0) {
                    st.dsp[cs].run_cycles(chunk);
                    ran += chunk;
                }
                if (ran >= next_s) st.dsp[cs].sport_frame();
            }
            reply = st.dsp[cs].spi_feed(v[i].w);
        }
        st.verify_reply[cs] = reply;
        st.booted[cs] = (reply == 0x0000073Eu);
        // Feed initial pre-mark runtime frames to unmute & configure routing/faders
        for (std::size_t i = boot_end; i + 2 < v.size();) {
            if (static_cast<double>(v[i].t) >= 60.0e9) break;
            if (v[i].w != 0xFEDCBA98u) { ++i; continue; }
            const std::uint32_t hdr = v[i + 1].w, cnt = v[i + 2].w;
            const bool write = (hdr & (1u << 30)) != 0;
            const std::size_t j = i + 3 + (write ? 0 : 1);
            if (j + cnt > v.size()) break;
            if (write && cnt <= 64) {
                for (std::size_t k = i; k < j + cnt; ++k) {
                    st.dsp[cs].run_cycles(512);
                    st.dsp[cs].spi_feed(v[k].w);
                }
            }
            i = j + cnt;
        }
        st.dsp[cs].steps = 0;
        st.dsp[cs].frames = 0;
        st.dsp[cs].interrupts_taken = 0;
    };

    const auto t_boot0 = std::chrono::steady_clock::now();
    std::thread tb0([&] { boot_one(0); });
    std::thread tb1([&] { boot_one(1); });
    tb0.join();
    tb1.join();
    const auto t_jit0 = std::chrono::steady_clock::now();
    std::thread tj0([&] { st.dsp[0].compile_jit(); });
    std::thread tj1([&] { st.dsp[1].compile_jit(); });
    tj0.join();
    tj1.join();
    const auto t_jit1 = std::chrono::steady_clock::now();

    if (!st.booted[0] || !st.booted[1]) {
        std::fprintf(stderr, "dsp-bench: boot failed (mix=%08x fx=%08x)\n",
                     st.verify_reply[0], st.verify_reply[1]);
        return 1;
    }

    ParallelCoSimRunner runner(st);
    const std::uint64_t warmup_cyc = static_cast<std::uint64_t>(0.08 * kCclk);
    runner.advance(warmup_cyc);
    st.main_l_sumsq = st.main_r_sumsq = 0.0;
    st.main_rms_n = 0;
    st.last_main_l_dbfs = st.last_main_r_dbfs = -999.0;

    const std::uint64_t steps_mix0 = st.dsp[0].steps;
    const std::uint64_t steps_fx0 = st.dsp[1].steps;
    const std::uint64_t frames0 = st.dsp[0].frames;
    const auto t_run0 = std::chrono::steady_clock::now();
    runner.advance(static_cast<std::uint64_t>(seconds * kCclk));
    const auto t_run1 = std::chrono::steady_clock::now();

    const double boot_s = std::chrono::duration<double>(t_jit0 - t_boot0).count();
    const double jit_s = std::chrono::duration<double>(t_jit1 - t_jit0).count();
    const double wall_s = std::chrono::duration<double>(t_run1 - t_run0).count();
    const std::uint64_t ran_frames = st.dsp[0].frames - frames0;
    const double dsp_audio_s = static_cast<double>(ran_frames) / 48000.0;
    const double rtx = wall_s > 0.0 ? dsp_audio_s / wall_s : 0.0;

    std::printf("dsp-bench: boot=%.3fs jit_compile=%.3fs\n", boot_s, jit_s);
    std::printf("  audio=%.3fs (%llu frames) wall=%.3fs -> %.2fx real-time (2-thread Mix+FX)\n",
                dsp_audio_s, static_cast<unsigned long long>(ran_frames), wall_s, rtx);
    std::printf("  mix_steps=%llu fx_steps=%llu mix_unsupported=%llu fx_unsupported=%llu\n",
                static_cast<unsigned long long>(st.dsp[0].steps - steps_mix0),
                static_cast<unsigned long long>(st.dsp[1].steps - steps_fx0),
                static_cast<unsigned long long>(st.dsp[0].unsupported),
                static_cast<unsigned long long>(st.dsp[1].unsupported));
    std::printf("  main_l_dbfs=%.2f main_r_dbfs=%.2f\n",
                st.last_main_l_dbfs, st.last_main_r_dbfs);
    return (st.dsp[0].unsupported == 0 && st.dsp[1].unsupported == 0) ? 0 : 1;
}

int run_dsp_server(const DspServerOptions& opts) {
    if (opts.sock_path.empty()) {
        std::fprintf(stderr, "dsp-server: --sock <path|tcp:host:port> is required\n");
        return 2;
    }

#ifdef _WIN32
    WsaInitGuard wsa_guard;
    std::signal(SIGINT, handle_sig);
    std::signal(SIGTERM, handle_sig);
#else
    struct sigaction sa{};
    sa.sa_handler = handle_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif
#endif

    CoSimState st;
    st.opts = opts;
    if (!opts.card_bridge_spec.empty()) {
        std::string chost;
        int cport = 0;
        if (parse_tcp_spec(opts.card_bridge_spec, chost, cport)) {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            hints.ai_flags = AI_PASSIVE;
            addrinfo* res = nullptr;
            const std::string pstr = std::to_string(cport);
            if (::getaddrinfo(chost.empty() ? "127.0.0.1" : chost.c_str(),
                              pstr.c_str(), &hints, &res) == 0 && res) {
                SockHandle cs = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
                if (cs != kInvalidSock) {
                    int one = 1;
                    ::setsockopt(cs, SOL_SOCKET, SO_REUSEADDR,
                                 reinterpret_cast<const char*>(&one), sizeof(one));
                    if (::bind(cs, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0 &&
                        ::listen(cs, 1) == 0) {
                        set_sock_nonblock(cs, true);
                        st.card_srv = cs;
                        st.use_card_bridge = true;
                        std::fprintf(stderr, "dsp-server: 32-ch expansion card bridge listening on %s\n",
                                     opts.card_bridge_spec.c_str());
                    } else {
                        close_sock(cs);
                    }
                }
                ::freeaddrinfo(res);
            }
        } else {
            std::fprintf(stderr, "dsp-server: invalid --card-bridge spec: %s\n",
                         opts.card_bridge_spec.c_str());
        }
    }
    for (int i = 0; i < 2; ++i) {
        st.dsp[i].boot_reset_spi_slave();
        st.dsp[i].io_ctx = &st;
    }
    st.dsp[0].rx_source = mix_rx;
    st.dsp[0].tx_sink = mix_tx;
    st.dsp[1].rx_source = fx_rx;
    st.dsp[1].tx_sink = fx_tx;

    if (!st.wav.open(opts.wav_path)) {
        std::fprintf(stderr, "dsp-server: failed to open wav %s\n",
                     opts.wav_path.c_str());
        return 1;
    }
    if (!opts.wav_in_path.empty()) {
        if (!st.wav_in.open(opts.wav_in_path)) {
            std::fprintf(stderr, "dsp-server: failed to load wav-in %s\n",
                         opts.wav_in_path.c_str());
            return 1;
        }
        std::fprintf(stderr,
                     "dsp-server: wav-in loaded %s (%u ch, %llu frames -> CH%u..%u)\n",
                     opts.wav_in_path.c_str(), st.wav_in.channels(),
                     static_cast<unsigned long long>(st.wav_in.num_frames()),
                     opts.audio_in_ch,
                     opts.audio_in_ch + st.wav_in.channels() - 1);
    }

#ifdef __APPLE__
    CoreAudioOut ca_out;
    CoreAudioIn ca_in;
    const std::string want_out = (opts.audio_out == "auto") ? "coreaudio" : opts.audio_out;
    const std::string want_in = (opts.audio_in == "auto") ? "coreaudio" : opts.audio_in;
    if (want_out == "coreaudio") {
        if (ca_out.start(&st.ring, opts.audio_out_dev)) {
            st.use_ring = true;
            std::fprintf(stderr, "dsp-server: CoreAudio 48 kHz stereo output active\n");
        } else {
            std::fprintf(stderr, "dsp-server: CoreAudio output unavailable; continuing headless\n");
        }
    }
    if (want_in == "coreaudio") {
        if (ca_in.start(&st.in_ring, opts.audio_in_dev)) {
            st.use_in_ring = true;
            std::fprintf(stderr, "dsp-server: CoreAudio 48 kHz stereo input active (CH%u..%u)\n",
                         opts.audio_in_ch, opts.audio_in_ch + 1);
        } else {
            std::fprintf(stderr, "dsp-server: CoreAudio input unavailable; continuing silent\n");
        }
    }
#elif defined(__linux__)
    PulseAudioOut pa_out;
    PulseAudioIn pa_in;
    const std::string want_out = (opts.audio_out == "auto") ? "pulse" : opts.audio_out;
    const std::string want_in = (opts.audio_in == "auto") ? "pulse" : opts.audio_in;
    if (want_out == "pulse") {
        if (pa_out.start(&st.ring, opts.audio_out_dev)) {
            st.use_ring = true;
            std::fprintf(stderr, "dsp-server: PulseAudio/PipeWire 48 kHz stereo output active\n");
        } else {
            std::fprintf(stderr, "dsp-server: PulseAudio output unavailable; continuing headless\n");
        }
    }
    if (want_in == "pulse") {
        if (pa_in.start(&st.in_ring, opts.audio_in_dev)) {
            st.use_in_ring = true;
            std::fprintf(stderr, "dsp-server: PulseAudio/PipeWire 48 kHz stereo input active (CH%u..%u)\n",
                         opts.audio_in_ch, opts.audio_in_ch + 1);
        } else {
            std::fprintf(stderr, "dsp-server: PulseAudio input unavailable; continuing silent\n");
        }
    }
#elif defined(_WIN32)
    WinMmAudioOut wm_out;
    WinMmAudioIn wm_in;
    const std::string want_out = (opts.audio_out == "auto") ? "winmm" : opts.audio_out;
    const std::string want_in = (opts.audio_in == "auto") ? "winmm" : opts.audio_in;
    if (want_out == "winmm") {
        if (wm_out.start(&st.ring, opts.audio_out_dev)) {
            st.use_ring = true;
            std::fprintf(stderr, "dsp-server: WinMM 48 kHz stereo output active\n");
        } else {
            std::fprintf(stderr, "dsp-server: WinMM output unavailable; continuing headless\n");
        }
    }
    if (want_in == "winmm") {
        if (wm_in.start(&st.in_ring, opts.audio_in_dev)) {
            st.use_in_ring = true;
            std::fprintf(stderr, "dsp-server: WinMM 48 kHz stereo input active (CH%u..%u)\n",
                         opts.audio_in_ch, opts.audio_in_ch + 1);
        } else {
            std::fprintf(stderr, "dsp-server: WinMM input unavailable; continuing silent\n");
        }
    }
#endif

    std::string tcp_host;
    int tcp_port = 0;
    const bool use_tcp = parse_tcp_spec(opts.sock_path, tcp_host, tcp_port);
    SockHandle srv = kInvalidSock;
    if (use_tcp) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_PASSIVE;
        addrinfo* res = nullptr;
        const std::string port_s = std::to_string(tcp_port);
        if (::getaddrinfo(tcp_host.c_str(), port_s.c_str(), &hints, &res) != 0 || !res) {
            std::fprintf(stderr, "dsp-server: failed to resolve %s:%d\n", tcp_host.c_str(), tcp_port);
            return 1;
        }
        srv = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (srv == kInvalidSock) {
            ::freeaddrinfo(res);
            std::perror("dsp-server: tcp socket");
            return 1;
        }
        int one = 1;
        ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
        if (::bind(srv, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0 ||
            ::listen(srv, 4) != 0) {
            ::freeaddrinfo(res);
            std::perror("dsp-server: tcp bind/listen");
            close_sock(srv);
            return 1;
        }
        ::freeaddrinfo(res);
    } else {
#ifdef X32_HAVE_AF_UNIX
        std::remove(opts.sock_path.c_str());
        srv = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (srv == kInvalidSock) {
            std::perror("dsp-server: socket");
            return 1;
        }
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        if (opts.sock_path.size() >= sizeof(addr.sun_path)) {
            std::fprintf(stderr, "dsp-server: socket path too long\n");
            close_sock(srv);
            return 1;
        }
        std::strncpy(addr.sun_path, opts.sock_path.c_str(), sizeof(addr.sun_path) - 1);
        if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
            ::listen(srv, 4) != 0) {
            std::perror("dsp-server: bind/listen");
            close_sock(srv);
            return 1;
        }
#else
        std::fprintf(stderr, "dsp-server: AF_UNIX unavailable, use tcp:127.0.0.1:PORT\n");
        return 1;
#endif
    }

    st.write_stats();
    std::fprintf(stderr, "dsp-server: listening on %s (tone ch=%d %.1f Hz)\n",
                 opts.sock_path.c_str(), opts.tone_ch, opts.tone_freq);
    std::fflush(stderr);

    SockHandle cli = kInvalidSock;
    while (!g_stop) {
        const int pr = wait_sock_readable(srv, 200);
        if (pr > 0) {
            cli = ::accept(srv, nullptr, nullptr);
            break;
        }
        if (pr < 0) {
#ifdef _WIN32
            if (::WSAGetLastError() != WSAEINTR) break;
#else
            if (errno != EINTR) break;
#endif
        }
    }
    if (cli == kInvalidSock) {
        if (!g_stop) std::perror("dsp-server: accept");
        st.wav.close();
#ifdef __APPLE__
        ca_in.stop();
        ca_out.stop();
#elif defined(__linux__)
        pa_in.stop();
        pa_out.stop();
#elif defined(_WIN32)
        wm_in.stop();
        wm_out.stop();
#endif
        close_sock(srv);
        if (!use_tcp) std::remove(opts.sock_path.c_str());
        return g_stop ? 0 : 1;
    }
    if (use_tcp) {
        int one = 1;
        ::setsockopt(cli, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
    }
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(cli, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    std::fprintf(stderr, "dsp-server: QEMU CSPI1 connected\n");
    std::fflush(stderr);

    {
        constexpr double kCclk = 266.0e6;
        constexpr std::uint64_t kWireSteps = 512;
        constexpr std::uint64_t kBootWireSteps = 8190;
        constexpr std::uint64_t kBootInitCycles = 27000000ull; // ~101 ms init before verify
        constexpr std::uint64_t kMaxInterFrameCycles = 13300000ull; // 50 ms cap

        ParallelCoSimRunner runner(st);
        std::uint64_t last_stats_frame = 0;
        auto last_stats_tp = std::chrono::steady_clock::now();

        bool have_rt_t = false;
        std::uint64_t last_rt_t_ns = 0;
        std::uint8_t rt_state[2] = {0, 0};
        bool rt_read[2] = {false, false};
        std::uint32_t rt_rem[2] = {0, 0};

        std::uint32_t hs_hist[2][6] = {};
        unsigned hs_idx[2] = {0, 0};
        bool in_hs[2] = {false, false};

        const bool rt_paced = (st.use_ring || st.use_in_ring);
        auto rt_origin = std::chrono::steady_clock::now();
        std::uint64_t rt_base_frames = 0;
        bool rt_clock_started = false;

        auto maybe_flush_stats = [&]() {
            if (st.dsp[0].frames - last_stats_frame >= 2400) {
                const auto now_tp = std::chrono::steady_clock::now();
                if (now_tp - last_stats_tp >= std::chrono::milliseconds(100)) {
                    last_stats_frame = st.dsp[0].frames;
                    last_stats_tp = now_tp;
                    st.write_stats();
                    st.wav.patch_sizes();
                }
            }
        };

        auto process_msg = [&](const DspSockMsg& msg) -> bool {
            const unsigned cs = msg.cs & 3u;
            std::uint32_t rx = 0;

            if (cs == 2) {
                if (msg.pad == 0) {
                    st.route_pending_addr = msg.word;
                } else {
                    st.fpga_route_write(st.route_pending_addr, msg.word);
                }
                return true;
            }
            if (cs == 3) {
                if (msg.pad == 0) {
                    ++st.card_resets;
                    st.xlive_close();
                    st.card_live_state = 0;
                } else if (msg.pad == 1) {
                    st.card_rate_code = (msg.word >> 8) & 0xFFu;
                    st.card_mode = msg.word & 0xFFu;
                    CoSimState::resolve_card_ch(1, st.card_mode, 0, st.card_in_ch, st.card_out_ch);
                } else if (msg.pad == 2) {
                    st.card_ifc = (msg.word >> 16) & 0xFFu;
                    st.card_rate_code = (msg.word >> 8) & 0xFFu;
                    st.card_mode = msg.word & 0xFFu;
                    CoSimState::resolve_card_ch(2, st.card_mode, 0, st.card_in_ch, st.card_out_ch);
                } else if (msg.pad == 4) {
                    st.card_adat_clk = msg.word & 0xFFu;
                    st.card_adat_wc = (msg.word >> 8) & 0xFFu;
                    CoSimState::resolve_card_ch(4, 0, 0, st.card_in_ch, st.card_out_ch);
                } else if (msg.pad == 5) {
                    st.card_madi_64 = (msg.word >> 24) & 0xFFu;
                    st.card_madi_tx = (msg.word >> 16) & 0xFFu;
                    st.card_madi_rx = (msg.word >> 8) & 0xFFu;
                    const char sc = static_cast<char>(msg.word & 0xFFu);
                    st.card_madi_src = (sc == '-' || sc == 'O' || sc == 'C' || sc == 'B') ? sc : '-';
                    CoSimState::resolve_card_ch(5, 0, st.card_madi_64, st.card_in_ch, st.card_out_ch);
                } else if (msg.pad == 6) {
                    st.card_live_src = (msg.word >> 16) & 0xFFu;
                    st.card_rate_code = (msg.word >> 8) & 0xFFu;
                    st.card_mode = msg.word & 0xFFu;
                    CoSimState::resolve_card_ch(6, st.card_mode, 0, st.card_in_ch, st.card_out_ch);
                } else if (msg.pad == 7) {
                    st.xlive_handle_cmd((msg.word >> 8) & 0xFFu);
                } else if (msg.pad == 3) {
                    const unsigned bid = (msg.word >> 24) & 0x3u;
                    const unsigned ch_i = (msg.word >> 16) & 0x7u;
                    const unsigned idx = bid * 8u + ch_i;
                    if (idx < 32) {
                        st.preamp_pad[idx] = static_cast<std::uint8_t>((msg.word >> 12) & 0xFu);
                        st.preamp_range[idx] = static_cast<std::uint8_t>((msg.word >> 10) & 0x3u);
                        st.preamp_step[idx] = static_cast<std::uint8_t>((msg.word >> 4) & 0x3Fu);
                        st.preamp_48v[idx] = static_cast<std::uint8_t>(msg.word & 0x1u);
                        st.preamp_valid[idx] = true;
                        ++st.preamp_updates;
                    }
                }
                st.write_stats();
                return true;
            }

            if (cs < 2 && !st.booted[cs]) {
                const std::uint64_t step_cyc =
                    (msg.word == 0xFEDCBA98u && !in_hs[cs]) ? kBootInitCycles
                                                             : kBootWireSteps;
                st.dsp[cs].run_cycles(step_cyc);
                rx = st.dsp[cs].spi_feed(msg.word);
                ++st.words[cs];
                if (st.words[cs] % 2000 == 0) st.write_stats();

                if (msg.word == 0xFEDCBA98u) {
                    in_hs[cs] = true;
                    hs_idx[cs] = 0;
                    hs_hist[cs][hs_idx[cs]++] = msg.word;
                } else if (in_hs[cs]) {
                    hs_hist[cs][hs_idx[cs]++] = msg.word;
                    if (hs_idx[cs] == 2 && msg.word != 0x0009800Cu) {
                        in_hs[cs] = false;
                    } else if (hs_idx[cs] == 6) {
                        if (hs_hist[cs][2] == 2 && hs_hist[cs][3] == 0 &&
                            hs_hist[cs][4] == 0 && hs_hist[cs][5] == 0) {
                            st.verify_reply[cs] = rx;
                            st.booted[cs] = (rx == 0x0000073Eu);
                            if (st.booted[cs]) {
                                st.dsp[cs].compile_jit();
                                if (cs == 0 && rt_paced && !rt_clock_started) {
                                    rt_clock_started = true;
                                    rt_origin = std::chrono::steady_clock::now();
                                    rt_base_frames = st.dsp[0].frames;
                                }
                            }
                            std::fprintf(stderr,
                                         "dsp-server: CS%u (%s) boot verify reply=%08x (words=%llu)\n",
                                         cs, cs == 0 ? "Mix" : "FX", rx,
                                         static_cast<unsigned long long>(st.words[cs]));
                            std::fflush(stderr);
                            st.write_stats();
                        }
                        in_hs[cs] = false;
                    }
                }
            } else if (cs < 2) {
                if (!rt_paced) {
                    std::uint64_t step_cyc = kWireSteps;
                    if (rt_state[cs] == 0) {
                        std::uint64_t dt_ns = 0;
                        if (have_rt_t && msg.t_ns > last_rt_t_ns) {
                            dt_ns = msg.t_ns - last_rt_t_ns;
                        }
                        last_rt_t_ns = msg.t_ns;
                        have_rt_t = true;
                        const std::uint64_t raw_c = static_cast<std::uint64_t>(
                            static_cast<double>(dt_ns) * kCclk / 1e9);
                        step_cyc = std::clamp(raw_c, kWireSteps, kMaxInterFrameCycles);
                    }
                    runner.advance(step_cyc);
                } else {
                    runner.advance(kWireSteps);
                }
                rx = st.dsp[cs].spi_feed(msg.word);
                ++st.words[cs];

                if (rt_state[cs] == 0) {
                    if (msg.word == 0xFEDCBA98u) rt_state[cs] = 1;
                } else if (rt_state[cs] == 1) {
                    rt_read[cs] = !(msg.word & (1u << 30));
                    rt_state[cs] = 2;
                } else if (rt_state[cs] == 2) {
                    rt_rem[cs] = rt_read[cs] ? (msg.word + 1u) : msg.word;
                    rt_state[cs] = rt_rem[cs] ? 3 : 0;
                } else if (rt_state[cs] == 3) {
                    if (rt_rem[cs] > 0 && --rt_rem[cs] == 0) {
                        rt_state[cs] = 0;
                    }
                }
                maybe_flush_stats();
            }

            if (msg.flags & 1u) {
                if (!write_exact(cli, &rx, sizeof(rx))) {
                    return false;
                }
            }
            return true;
        };

        if (!rt_paced) {
            DspSockMsg msg{};
            while (!g_stop && read_exact(cli, &msg, sizeof(msg))) {
                if (!process_msg(msg)) break;
            }
        } else {
            set_sock_nonblock(cli, true);
            std::uint8_t partial[sizeof(DspSockMsg)] = {};
            std::size_t partial_len = 0;
            bool eof = false;
            while (!g_stop && !eof) {
                // 1. Drain a bounded batch of ready socket messages so SPI bursts
                // cannot starve real-time audio pacing.
                for (int batch = 0; batch < 128 && !g_stop; ++batch) {
                    DspSockMsg msg{};
                    const int r = try_read_msg(cli, &msg, partial, &partial_len);
                    if (r < 0) { eof = true; break; }
                    if (r == 0) break;
                    if (!process_msg(msg)) { eof = true; break; }
                }
                if (eof || g_stop) break;

                // 2. Pace 48 kHz real-time audio blocks from output-ring watermark
                // when both DSPs are booted, or steady_clock when input-only.
                if (st.booted[0] && st.booted[1]) {
                    if (st.use_ring) {
                        constexpr std::size_t kTargetFill = 4096;
                        const std::size_t fill = st.ring.size();
                        if (fill < kTargetFill) {
                            const std::uint64_t f_run = std::min<std::uint64_t>(
                                kTargetFill - fill, 256u);
                            runner.advance(f_run * kSampleSteps);
                            maybe_flush_stats();
                            continue;
                        }
                    } else if (rt_clock_started) {
                        const auto now = std::chrono::steady_clock::now();
                        const double elapsed_s =
                            std::chrono::duration<double>(now - rt_origin).count();
                        std::uint64_t target_frames = static_cast<std::uint64_t>(elapsed_s * 48000.0);
                        const std::uint64_t rt_frames_run = st.dsp[0].frames - rt_base_frames;
                        if (target_frames > rt_frames_run + 2304u) {
                            rt_origin = now;
                            rt_base_frames = st.dsp[0].frames;
                            target_frames = kBlockFrames;
                            runner.advance(target_frames * kSampleSteps);
                            maybe_flush_stats();
                            continue;
                        }
                        if (target_frames > rt_frames_run) {
                            const std::uint64_t f_run = std::min<std::uint64_t>(
                                target_frames - rt_frames_run, 256u);
                            runner.advance(f_run * kSampleSteps);
                            maybe_flush_stats();
                            continue;
                        }
                    }
                }

                wait_sock_readable(cli, (st.booted[0] && st.booted[1]) ? 2 : 10);
            }
        }
    }

    st.xlive_close();
    if (st.card_cli != kInvalidSock) close_sock(st.card_cli);
    if (st.card_srv != kInvalidSock) close_sock(st.card_srv);
    st.write_stats();
    st.wav.close();
#ifdef __APPLE__
    ca_in.stop();
    ca_out.stop();
#elif defined(__linux__)
    pa_in.stop();
    pa_out.stop();
#elif defined(_WIN32)
    wm_in.stop();
    wm_out.stop();
#endif
    close_sock(cli);
    close_sock(srv);
    if (!use_tcp) std::remove(opts.sock_path.c_str());
    return 0;
}

} // namespace x32::dsp
