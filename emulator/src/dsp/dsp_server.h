#pragma once

#include <cstdint>
#include <string>

namespace x32::dsp {

struct DspServerOptions {
    std::string sock_path;
    int tone_ch = 1;         // 1-based channel (0 = silence, 1..40 = Q31 input)
    double tone_freq = 1000.0;
    double tone_amp = 0.25;  // -12.04 dBFS default
    std::string wav_path;
    std::string wav_in_path;
    std::string stats_path;
    std::string audio_out = "none"; // "none", "auto", "coreaudio", or "pulse"
    std::string audio_in = "none";  // "none", "auto", "coreaudio", or "pulse"
    std::string audio_out_dev;      // substring match on audio device name
    std::string audio_in_dev;       // substring match on audio device name
    unsigned audio_in_ch = 1;       // 1-based starting Mix channel (L, R)
    std::string out_tap = "main";   // "main" (SP5B slot 6/7) or "monitor" (SP7A slot 6/7)
    std::string pcm_bridge_spec;    // e.g. "tcp:127.0.0.1:47320" for 32-in / 16-out 48 kHz bridge
    std::string aes50a_listen;      // tcp:HOST:PORT virtual AES50-A endpoint (listens for a stage box)
    std::string aes50b_listen;      // tcp:HOST:PORT virtual AES50-B endpoint (listens for a stage box)
    std::string aes50_control_osc;  // host:port used to mirror X32 OSC remote-headamp state into AES50 control
    unsigned aes50_control_channels = 16;
    bool xusb = false;              // Emulate Behringer X-USB 32x32 expansion card on host PipeWire
    std::string xusb_name = "alsa_xusb.usb-BEHRINGER_X-USB-00"; // PipeWire base node name prefix
    bool verbose = false;
};

void list_audio_devices();
int run_dsp_bench(const std::string& rec_path, double seconds,
                  bool verbose = false);
int run_dsp_server(const DspServerOptions& opts);

} // namespace x32::dsp
