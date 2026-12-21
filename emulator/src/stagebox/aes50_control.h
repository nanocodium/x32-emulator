#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <memory>
#include <thread>
#include <vector>

namespace x32::stagebox {

class Aes50Link;

namespace aes50ctrl {

std::vector<std::uint8_t> make_device_type_packet(char device, const std::array<char, 6>& headamp_groups);
std::vector<std::uint8_t> make_names_packet(char device, const std::string& name);
std::vector<std::uint8_t> make_headamp_packet(char device,
    const std::array<float, 48>& normalized_gains,
    const std::array<bool, 48>& phantom);
std::vector<std::uint8_t> wrap_private_packet(const std::vector<std::uint8_t>& packet);
unsigned s16_gain_index(float normalized);

}

class Aes50ControlPlane {
public:
    struct Options {
        Aes50Link* link = nullptr;
        std::string osc_host;
        int osc_port = 0;
        unsigned osc_base = 32;
        unsigned channels = 16;
        char device = 'C';
        bool verbose = false;
    };

    explicit Aes50ControlPlane(Options opts);
    ~Aes50ControlPlane();

    bool start();
    void stop();
    bool running() const;
    std::uint64_t tx_packets() const { return tx_packets_.load(std::memory_order_relaxed); }
    std::uint64_t tx_headamp_packets() const { return tx_headamp_packets_.load(std::memory_order_relaxed); }
    std::uint64_t osc_replies() const { return osc_replies_.load(std::memory_order_relaxed); }

private:
    struct OscClientState;

    void thread_main();
    void poll_osc();
    void pump_osc_replies();
    void send_wrapped(const std::vector<std::uint8_t>& packet, bool headamp);

    Options opts_;
    std::unique_ptr<OscClientState> osc_;
    std::atomic<bool> stop_{false};
    std::thread th_;
    std::array<float, 48> gains_{};
    std::array<bool, 48> phantom_{};
    std::array<bool, 48> gain_valid_{};
    bool osc_dirty_ = false;
    std::atomic<std::uint64_t> tx_packets_{0};
    std::atomic<std::uint64_t> tx_headamp_packets_{0};
    std::atomic<std::uint64_t> osc_replies_{0};
};

} // namespace x32::stagebox
