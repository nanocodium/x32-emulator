#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>

namespace x32emu {

// User-space USB/IP implementation of the Behringer X-USB expansion card.
// It exposes a genuine USB device to the Linux USB core through vhci-hcd instead
// of creating a PipeWire-only virtual node.
class UsbIpXUsbCard {
public:
    static constexpr int channels = 32;
    static constexpr int ring_capacity = 16384;

    UsbIpXUsbCard();
    ~UsbIpXUsbCard();

    bool start(const std::string& ignored_name = std::string());
    void stop();

    void push_host_frame(int ch, const float* samples, int n);
    int pop_card_frame(int ch, float* samples, int n);
    void push_card_frame(int ch, const float* samples, int n);
    int pop_host_frame(int ch, float* samples, int n);
    void push_card_frame_interleaved(const float* frame);
    void pop_host_frames_interleaved(float* dst, int frames);

    void push_usb_playback_packet(const uint8_t* data, size_t bytes);
    size_t fill_usb_capture_packet(uint8_t* data, size_t max_bytes);

    void reset_audio();
    void set_xusb_mode(int mode);
    void set_alt_setting(int interface_no, int alt);
    int alt_setting(int interface_no) const;

    void set_connected(bool v) { connected_.store(v, std::memory_order_relaxed); }
    void set_sample_rate(uint32_t rate) { sample_rate_.store(rate, std::memory_order_relaxed); }
    uint32_t sample_rate() const { return sample_rate_.load(std::memory_order_relaxed); }
    bool connected() const { return connected_.load(std::memory_order_relaxed); }
    bool active() const { return started_.load(std::memory_order_relaxed); }

    std::atomic<unsigned> active_in_ch{32};
    std::atomic<unsigned> active_out_ch{32};
    std::atomic<unsigned> mode_idx{0};
    std::atomic<uint64_t> rx_frames{0};
    std::atomic<uint64_t> tx_frames{0};
    std::atomic<uint64_t> rx_packets{0};
    std::atomic<uint64_t> tx_packets{0};

    static UsbIpXUsbCard* instance();

private:
    struct Ring {
        static constexpr int cap = ring_capacity;
        std::array<float, channels * cap> buf{};
        std::atomic<uint32_t> rp{0};
        std::atomic<uint32_t> wp{0};

        void reset() {
            rp.store(0, std::memory_order_relaxed);
            wp.store(0, std::memory_order_relaxed);
        }
        int available_frames() const {
            uint32_t w = wp.load(std::memory_order_acquire);
            uint32_t r = rp.load(std::memory_order_acquire);
            return (int)((w - r) & (cap - 1));
        }
        int free_frames() const { return cap - 1 - available_frames(); }
        void push(int ch, const float* samples, int n) {
            if (ch < 0 || ch >= channels || n <= 0) return;
            if (free_frames() < n) {
                uint32_t r = rp.load(std::memory_order_acquire);
                rp.store(r + (uint32_t)(n - free_frames()), std::memory_order_release);
            }
            uint32_t w = wp.load(std::memory_order_relaxed);
            for (int i = 0; i < n; ++i) buf[(size_t)ch * cap + ((w + i) & (cap - 1))] = samples[i];
            wp.store(w + (uint32_t)n, std::memory_order_release);
        }
        int pop(int ch, float* samples, int n) {
            if (ch < 0 || ch >= channels || n <= 0) return 0;
            int have = available_frames();
            int got = have < n ? have : n;
            uint32_t r = rp.load(std::memory_order_relaxed);
            for (int i = 0; i < got; ++i) samples[i] = buf[(size_t)ch * cap + ((r + i) & (cap - 1))];
            for (int i = got; i < n; ++i) samples[i] = 0.0f;
            rp.store(r + (uint32_t)got, std::memory_order_release);
            return got;
        }
    };

    Ring host_to_card_;
    Ring card_to_host_;
    std::atomic<bool> connected_{false};
    std::atomic<bool> started_{false};
    std::array<std::atomic<int>, 6> alt_{};
    std::atomic<uint32_t> sample_rate_{48000};
};

bool start_xusb_usbip_device(UsbIpXUsbCard* card);
void stop_xusb_usbip_device();

} // namespace x32emu
