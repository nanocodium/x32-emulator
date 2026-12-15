#include "xusb_usbip.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifndef _WIN32
extern "C" {
#include "usbip_server_api.h"
}
#endif

namespace x32emu {

#ifndef _WIN32 // the USB/IP server is built on Linux's eventfd and usb headers

#include "xusb_descriptors.inc"

namespace {

constexpr uint8_t EP_PLAYBACK_OUT = 0x01;
constexpr uint8_t EP_FEEDBACK_IN = 0x01;
constexpr uint8_t EP_CAPTURE_IN = 0x02;
constexpr uint8_t EP_MIDI_OUT = 0x02;
constexpr uint8_t EP_MIDI_IN = 0x03;

UsbIpXUsbCard* g_card = nullptr;

const uint8_t kDeviceDescriptor[] = {
    18, 1, 0x00, 0x02,       // USB 2.0
    239, 2, 1,               // miscellaneous / interface association
    64,
    0x97, 0x13,              // BEHRINGER 1397
    0xd3, 0x00,              // X-USB 00d3
    0x10, 0x00,              // bcdDevice 0.10
    12, 7, 13,
    1,                       // one exported configuration (the real second one is identical)
};

const uint8_t kLangIdDescriptor[] = {4, 3, 0x09, 0x04};

const usb_string_t kUsbStrings[] = {
    {2, "Input"},
    {3, "Audio Input Terminal"},
    {4, "Output"},
    {5, "Audio Output Terminal"},
    {7, "X-USB"},
    {8, "X-USB Audio Out"},
    {9, "X-USB Audio Out"},
    {10, "X-USB Audio In"},
    {11, "X-USB Audio In"},
    {12, "BEHRINGER"},
    {13, ""},
    {14, "Input Volume Control"},
    {15, "Output Volume Control"},
    {16, "Internal Clock"},
    {18, "Out 1"},
    {50, "In 1"},
    {82, "X-USB MIDI IN"},
    {83, "X-USB MIDI OUT"},
    {0, nullptr},
};

inline void put_le16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

inline void put_le32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

inline uint32_t get_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void control_data(const uint8_t* setup, const uint8_t* data, size_t data_length) {
    (void)data_length;
    UsbIpXUsbCard* card = g_card;
    if (card == nullptr || setup == nullptr) return;

    const uint8_t request_type = setup[0];
    const uint8_t request = setup[1];
    const uint16_t index = (uint16_t)setup[4] | ((uint16_t)setup[5] << 8);
    const uint8_t interface_no = setup[4];

    // Standard interface requests. Alternate setting 1 enables the streaming interfaces.
    if (request_type == 0x01 && request == 0x0b) { // SET_INTERFACE
        if (interface_no < 6) card->set_alt_setting(interface_no, setup[2]);
        return;
    }
    if (request_type == 0x81 && request == 0x0a) { // GET_INTERFACE
        uint8_t alt = interface_no < 6 ? (uint8_t)card->alt_setting(interface_no) : 0;
        usbip_device_transmit(0, &alt, 1);
        return;
    }
    if (request_type == 0x00 && request == 0x09) { // SET_CONFIGURATION
        card->reset_audio();
        return;
    }

    // UAC2 class-specific interface requests.
    if ((request_type & 0x60) != 0x20 || (index >> 8) != 0)
        return;
    const uint8_t control_selector = setup[3];
    const uint8_t entity_id = setup[5];
    uint8_t response[32] = {};

    if (entity_id == 40) { // internal clock source
        if (control_selector == 1) { // clock frequency control
            uint32_t rate = card->sample_rate();
            switch (request) {
            case 0x81: // GET_CUR
                put_le32(response, rate);
                usbip_device_transmit(0, response, 4);
                return;
            case 0x82: // GET_MIN
            case 0x83: // GET_MAX
                put_le32(response, 48000);
                usbip_device_transmit(0, response, 4);
                return;
            case 0x84: // GET_RES
                put_le32(response, 1);
                usbip_device_transmit(0, response, 4);
                return;
            case 0x85: // GET_LEN
                put_le16(response, 4);
                usbip_device_transmit(0, response, 2);
                return;
            case 0x01: // SET_CUR
                if (data_length >= 4) {
                    uint32_t requested = get_le32(data);
                    if (requested == 44100 || requested == 48000) {
                        // The X32 DSP fabric currently runs at 48 kHz internally.  Keep the card clock
                        // locked there rather than falsely accepting a firmware rate the DSP cannot run.
                        if (requested == 48000) card->set_sample_rate(48000);
                    }
                }
                return;
            case 0xff: { // GET_RANGE: one fixed 48 kHz range
                put_le16(response, 1);
                put_le32(response + 2, 48000);
                put_le32(response + 6, 48000);
                put_le32(response + 10, 1);
                usbip_device_transmit(0, response, 14);
                return;
            }
            default:
                return;
            }
        }
        if (control_selector == 2) { // clock validity control
            if (request == 0x81) {
                response[0] = 1;
                usbip_device_transmit(0, response, 1);
            } else if (request == 0x85) {
                put_le16(response, 1);
                usbip_device_transmit(0, response, 2);
            }
        }
    }
}

void endpoint_data(uint8_t ep, const uint8_t* data, size_t data_length) {
    UsbIpXUsbCard* card = g_card;
    if (card == nullptr) return;
    if (ep == EP_PLAYBACK_OUT) {
        if (card->alt_setting(1) != 0) card->push_usb_playback_packet(data, data_length);
    } else if (ep == EP_MIDI_OUT) {
        // MIDI is exposed so the composite identity matches the hardware. Console HUI/MIDI mapping
        // is a separate firmware protocol layer and is intentionally not synthesized here.
    }
}

size_t iso_in_data(uint8_t ep, uint8_t* buffer, size_t max_length) {
    UsbIpXUsbCard* card = g_card;
    if (card == nullptr || buffer == nullptr) return 0;
    if (ep == EP_FEEDBACK_IN) {
        if (max_length < 4) return 0;
        // High-speed explicit feedback: samples per microframe in Q16.16, little-endian on the wire.
        // At 48 kHz this is exactly 6.0 samples per 125 us microframe.
        put_le32(buffer, 6u << 16);
        return 4;
    }
    if (ep == EP_CAPTURE_IN)
        return card->fill_usb_capture_packet(buffer, max_length);
    return 0;
}

void reset_device() {
    if (g_card != nullptr) {
        g_card->reset_audio();
        g_card->set_connected(true);
    }
}

const usbip_device_t kDevice = {
    kDeviceDescriptor,
    kXusbConfigDescriptor,
    kLangIdDescriptor,
    kUsbStrings,
    control_data,
    endpoint_data,
    reset_device,
    iso_in_data,
};

} // namespace
#else
namespace {
UsbIpXUsbCard* g_card = nullptr;
}
#endif

UsbIpXUsbCard::UsbIpXUsbCard() {
    for (auto& a : alt_) a.store(0, std::memory_order_relaxed);
}

UsbIpXUsbCard::~UsbIpXUsbCard() {
    stop();
}

UsbIpXUsbCard* UsbIpXUsbCard::instance() {
    return g_card;
}

bool UsbIpXUsbCard::start(const std::string&) {
#ifdef _WIN32
    std::fprintf(stderr, "X-USB: the virtual USB card is not available on Windows\n");
    return false;
#else
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
        return true;
    g_card = this;
    if (!usbip_server_start(&kDevice)) {
        g_card = nullptr;
        started_.store(false, std::memory_order_release);
        std::fprintf(stderr, "X-USB: unable to start USB/IP device server on tcp/3240\n");
        return false;
    }
    const char* port = std::getenv("USBIP_PORT");
    std::fprintf(stderr, "X-USB: USB/IP device server ready on port %s (attach with usbip attach -r <host> -b 1-1)\n", port && *port ? port : "3240");
    return true;
#endif
}

void UsbIpXUsbCard::stop() {
    bool expected = true;
    if (!started_.compare_exchange_strong(expected, false, std::memory_order_acq_rel))
        return;
#ifndef _WIN32
    usbip_server_stop();
#endif
    connected_.store(false, std::memory_order_relaxed);
    if (g_card == this) g_card = nullptr;
}

void UsbIpXUsbCard::push_host_frame(int ch, const float* samples, int n) {
    host_to_card_.push(ch, samples, n);
}

int UsbIpXUsbCard::pop_card_frame(int ch, float* samples, int n) {
    return host_to_card_.pop(ch, samples, n);
}

void UsbIpXUsbCard::push_card_frame(int ch, const float* samples, int n) {
    card_to_host_.push(ch, samples, n);
}

int UsbIpXUsbCard::pop_host_frame(int ch, float* samples, int n) {
    return card_to_host_.pop(ch, samples, n);
}

void UsbIpXUsbCard::push_card_frame_interleaved(const float* frame) {
    if (frame == nullptr) return;
    for (int ch = 0; ch < channels; ++ch) push_card_frame(ch, frame + ch, 1);
}

void UsbIpXUsbCard::pop_host_frames_interleaved(float* dst, int frames) {
    if (dst == nullptr || frames <= 0) return;
    float tmp[1024];
    int done = 0;
    while (done < frames) {
        int chunk = std::min(frames - done, (int)(sizeof(tmp) / sizeof(tmp[0])));
        for (int ch = 0; ch < channels; ++ch) {
            int got = pop_card_frame(ch, tmp, chunk);
            for (int i = 0; i < chunk; ++i)
                dst[(size_t)(done + i) * channels + ch] = i < got ? tmp[i] : 0.0f;
        }
        done += chunk;
    }
}

void UsbIpXUsbCard::push_usb_playback_packet(const uint8_t* data, size_t bytes) {
    if (data == nullptr || bytes < (size_t)(channels * 4)) return;
    int frames = (int)(bytes / (channels * 4));
    int active = (int)active_in_ch.load(std::memory_order_relaxed);
    float channel_samples[1024];
    for (int ch = 0; ch < channels && ch < active; ++ch) {
        int n = std::min(frames, (int)(sizeof(channel_samples) / sizeof(channel_samples[0])));
        for (int f = 0; f < n; ++f) {
            const uint8_t* p = data + ((size_t)f * channels + ch) * 4;
            int32_t v = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
            channel_samples[f] = (float)((double)v / 2147483648.0);
        }
        host_to_card_.push(ch, channel_samples, n);
        rx_frames.fetch_add((uint64_t)n, std::memory_order_relaxed);
    }
    rx_packets.fetch_add(1, std::memory_order_relaxed);
}

size_t UsbIpXUsbCard::fill_usb_capture_packet(uint8_t* data, size_t max_bytes) {
    if (data == nullptr || max_bytes < (size_t)(channels * 4)) return 0;
    size_t frames = max_bytes / (channels * 4);
    // Keep host capture isochronous packets aligned to one microframe at 48 kHz.
    frames = std::min<size_t>(frames, 6);
    if (frames == 0) return 0;
    int active = (int)active_out_ch.load(std::memory_order_relaxed);
    float samples[8];
    bool any = false;
    for (int ch = 0; ch < channels; ++ch) {
        int got = 0;
        if (ch < active) got = card_to_host_.pop(ch, samples, (int)frames);
        if (got > 0) any = true;
        for (size_t f = 0; f < frames; ++f) {
            float x = f < (size_t)got ? samples[f] : 0.0f;
            x = std::max(-1.0f, std::min(1.0f, x));
            int32_t v = (int32_t)(x * 2147483648.0f);
            v &= ~0xff; // 24 significant bits are left-justified in the 32-bit USB subslot
            uint8_t* p = data + (f * channels + ch) * 4;
            p[0] = (uint8_t)v;
            p[1] = (uint8_t)(v >> 8);
            p[2] = (uint8_t)(v >> 16);
            p[3] = (uint8_t)(v >> 24);
        }
    }
    tx_frames.fetch_add(frames * channels, std::memory_order_relaxed);
    tx_packets.fetch_add(1, std::memory_order_relaxed);
    (void)any;
    return frames * channels * 4;
}

void UsbIpXUsbCard::reset_audio() {
    host_to_card_.reset();
    card_to_host_.reset();
    for (auto& a : alt_) a.store(0, std::memory_order_relaxed);
}

void UsbIpXUsbCard::set_xusb_mode(int mode) {
    static const int host_to_x32[] = {32, 16, 32, 8, 8, 2};
    static const int x32_to_host[] = {32, 16, 8, 32, 8, 2};
    if (mode < 0 || mode > 5) return;
    active_in_ch.store((unsigned)host_to_x32[mode], std::memory_order_relaxed);
    active_out_ch.store((unsigned)x32_to_host[mode], std::memory_order_relaxed);
    mode_idx.store((unsigned)mode, std::memory_order_relaxed);
}

void UsbIpXUsbCard::set_alt_setting(int interface_no, int alt) {
    if (interface_no < 0 || interface_no >= (int)alt_.size()) return;
    alt_[interface_no].store(alt, std::memory_order_relaxed);
    if (alt == 0 && (interface_no == 1 || interface_no == 2)) reset_audio();
}

int UsbIpXUsbCard::alt_setting(int interface_no) const {
    if (interface_no < 0 || interface_no >= (int)alt_.size()) return 0;
    return alt_[interface_no].load(std::memory_order_relaxed);
}

bool start_xusb_usbip_device(UsbIpXUsbCard* card) {
    return card != nullptr && card->start();
}

void stop_xusb_usbip_device() {
#ifndef _WIN32
    usbip_server_stop();
#endif
}

} // namespace x32emu
