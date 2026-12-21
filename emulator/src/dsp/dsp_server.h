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
    std::string card_bridge_spec;   // "tcp:HOST:PORT" 32x32 card PCM bridge (Dante/MADI/ADAT/WSG/etc.)
    std::string xlive_dir;          // Directory for X-LIVE / DN32-LIVE 32-ch WAV session rec/play
    bool verbose = false;
};

void list_audio_devices();
int run_dsp_bench(const std::string& rec_path, double seconds,
                  bool verbose = false);
int run_dsp_server(const DspServerOptions& opts);

} // namespace x32::dsp
