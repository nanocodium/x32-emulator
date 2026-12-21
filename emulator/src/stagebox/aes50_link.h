#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace x32::stagebox {

/**
 * Virtual point-to-point AES50/SuperMAC data plane used by the emulator.
 *
 * The wire format is intentionally simple and emulator-private: TCP carries
 * fixed 6-sample SuperMAC frames, each with 48x32-bit channels in both
 * directions plus a small variable auxiliary byte stream.  It preserves the
 * useful AES50 semantics for device emulation (frame-aligned 48-channel full
 * duplex audio, sequence ordering, link state, auxiliary control bytes) while
 * avoiding an Ethernet/serdes simulation that would add latency without
 * changing observable behavior.
 */
class Aes50Link {
public:
    static constexpr unsigned kChannels = 48;
    static constexpr unsigned kFrameSamples = 6;
    static constexpr std::uint32_t kMagic = 0x41353056u; // 'A50V' little-endian bytes
    static constexpr std::uint16_t kVersion = 1;

    struct Stats {
        std::uint64_t tx_frames = 0;
        std::uint64_t rx_frames = 0;
        std::uint64_t tx_packets = 0;
        std::uint64_t rx_packets = 0;
        std::uint64_t rx_dropped = 0;
        std::uint64_t rx_underruns = 0;
        std::uint64_t aux_tx_bytes = 0;
        std::uint64_t aux_rx_bytes = 0;
        std::uint64_t connects = 0;
        std::uint64_t disconnects = 0;
    };

    Aes50Link() = default;
    explicit Aes50Link(std::string label) : label_(std::move(label)) {}
    ~Aes50Link();

    Aes50Link(const Aes50Link&) = delete;
    Aes50Link& operator=(const Aes50Link&) = delete;

    /** Start a persistent listener. spec is tcp:HOST:PORT or HOST:PORT. */
    bool listen(const std::string& spec, std::string label = {});
    /** Start a reconnecting client. spec is tcp:HOST:PORT or HOST:PORT. */
    bool connect_to(const std::string& spec, std::string label = {});
    /** Drop the current peer and stop reconnecting (the client role remains idle). */
    void disconnect_peer();
    void close();

    bool enabled() const { return enabled_.load(std::memory_order_acquire); }
    bool connected() const { return connected_.load(std::memory_order_acquire); }
    bool server_mode() const { return server_mode_; }
    std::string label() const { return label_; }
    std::string peer_spec() const;

    /** Push one 48 kHz sample frame (48 interleaved float channels). */
    void push_tx_frame(const float* ch48);

    /**
     * Pop exactly n 48 kHz frames into out[n][48].  Missing input is zeroed.
     * The jitter target is deliberately small (about 0.5 ms on loopback) and
     * the buffer is capped near 2 ms so a pause cannot accumulate audible delay.
     */
    std::size_t pop_rx_frames(float* out, std::size_t n);

    void send_aux(const void* data, std::size_t len);
    std::size_t poll_aux(void* data, std::size_t max_len);

    Stats stats() const;
    void reset_stats();

private:
    struct TxPacket {
        std::uint32_t seq = 0;
        std::int32_t samples[kFrameSamples * kChannels] = {};
        std::vector<std::uint8_t> aux;
    };

    struct RxRing {
        static constexpr std::size_t kCapFrames = 4096;
        float data[kCapFrames * kChannels] = {};
        std::atomic<std::size_t> wr{0};
        std::atomic<std::size_t> rd{0};
        bool prefilled = false;

        void reset();
        std::size_t size() const;
        void push_frames(const float* src, std::size_t n);
        std::size_t pop_frames(float* out, std::size_t n, std::atomic<std::uint64_t>& underruns);
    };

    void ensure_thread();
    void thread_main();
    bool open_listener();
    bool open_client();
    void close_peer_socket(bool count_disconnect);
    void service_socket();
    void flush_tx();
    bool send_all(const void* data, std::size_t len);
    void parse_rx();
    void reset_audio_state();

    static bool parse_tcp_spec(const std::string& spec, std::string& host, int& port);
    static void close_socket(intptr_t fd);
    static bool set_nonblock(intptr_t fd, bool nb);
    static int wait_readable(intptr_t fd, int timeout_ms, bool write_too = false);

    std::string label_ = "aes50";
    std::atomic<bool> enabled_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    bool server_mode_ = false;

    mutable std::mutex cfg_mu_;
    std::string host_;
    int port_ = 0;

    intptr_t listen_fd_ = -1;
    intptr_t sock_ = -1;
    std::thread th_;

    std::mutex tx_mu_;
    std::deque<TxPacket> txq_;
    std::vector<std::uint8_t> tx_aux_pending_;
    float tx_acc_[kFrameSamples * kChannels] = {};
    unsigned tx_acc_pos_ = 0;
    std::uint32_t tx_seq_ = 0;

    RxRing rx_ring_;
    std::vector<std::uint8_t> rx_bytes_;
    std::vector<std::uint8_t> rx_aux_pending_;
    std::mutex aux_mu_;
    std::uint32_t rx_next_seq_ = 0;
    bool rx_seq_valid_ = false;

    mutable std::mutex stats_mu_;
    Stats stats_;
    std::atomic<std::uint64_t> rx_underruns_atomic_{0};
};

} // namespace x32::stagebox
