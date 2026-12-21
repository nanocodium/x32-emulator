#pragma once

#include <string>

namespace x32::stagebox {

struct S16ServerOptions {
    std::string ctl_spec;          // tcp:HOST:PORT text control listener
    std::string pcm_spec;          // tcp:HOST:PORT analog/digital PCM listener
    std::string stats_path;
    std::string aes50a_connect;    // optional initial tcp:HOST:PORT peer
    std::string aes50b_connect;    // optional initial tcp:HOST:PORT peer
    std::string aes50b_listen;     // optional tcp:HOST:PORT downstream AES50-B listener
    std::string fpga_bridge_path;  // UNIX socket accepting QEMU genuine-firmware FPGA transactions
    std::string headamp_connect;   // tcp:HOST:PORT QEMU USART2 headamp-control endpoint
    std::string mode = "standard";
    std::string firmware_path;     // user-supplied updater/archive (provisioning metadata)
    int tone_ch = 0;               // 1-based local input carrying a test tone; 0 = off
    double tone_freq = 1000.0;
    double tone_amp = 0.25;
    bool verbose = false;
};

int run_s16_server(const S16ServerOptions& opts);

} // namespace x32::stagebox
