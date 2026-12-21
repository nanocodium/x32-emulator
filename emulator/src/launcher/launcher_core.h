#pragma once

#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #define NOMINMAX
  #include <windows.h>
#else
  #include <sys/types.h>
#endif

namespace x32::launcher {

namespace fs = std::filesystem;

inline constexpr const char* kBehringerFirmwareUrl =
    "https://www.behringer.com/en/support";

struct ExpansionCardInfo {
    const char* id;     // UART3 *5<id># (or "NONE" for empty slot)
    const char* label;  // Friendly UI name
    bool has_usb_audio; // Uses host 32x32 USB audio (--xusb)
};

// Complete table of all 16 expansion cards recognized by X32/M32 firmware (0x8012e0e8) + empty slot.
inline constexpr ExpansionCardInfo kExpansionCards[] = {
    {"X-USB:A10",      "X-USB (32x32 USB)",                 true},
    {"X-LIVE:A1.0",    "X-LIVE (USB + Dual SD)",            true},
    {"X-UREC:A1.0",    "X-UREC (USB + Dual SD)",            true},
    {"X-UF:A1.0",      "X-UF (FireWire / USB)",             true},
    {"X-UFW:A1.0",     "X-UFW (FireWire / USB)",            true},
    {"X-DANTE:A1.0",   "X-DANTE (32x32 Dante)",             false},
    {"X-ADAT:A1.0",    "X-ADAT (32x32 ADAT)",               false},
    {"X-MADI:A1.0",    "X-MADI (32x32 MADI)",               false},
    {"X-WSG:A1.0",     "X-WSG (Waves SoundGrid)",           false},
    {"DN32-USB:A10",   "DN32-USB (Midas 32x32 USB)",        true},
    {"DN32-LIVE:A1.0", "DN32-LIVE (Midas USB + Dual SD)",   true},
    {"DN32-UREC:A1.0", "DN32-UREC (Midas USB + Dual SD)",   true},
    {"DN32-DANTE:A1.0","DN32-DANTE (Midas 32x32 Dante)",    false},
    {"DN32-ADAT:A1.0", "DN32-ADAT (Midas 32x32 ADAT)",      false},
    {"DN32-MADI:A1.0", "DN32-MADI (Midas 32x32 MADI)",      false},
    {"DN32-WSG:A1.0",  "DN32-WSG (Midas Waves SoundGrid)",  false},
    {"NONE",           "Empty Slot (No Card)",              false},
};

inline constexpr std::size_t kExpansionCardCount =
    sizeof(kExpansionCards) / sizeof(kExpansionCards[0]);

inline const ExpansionCardInfo& find_expansion_card(const std::string& id) {
    if (id.empty()) return kExpansionCards[0];
    for (std::size_t i = 0; i < kExpansionCardCount; ++i) {
        if (id == kExpansionCards[i].id) return kExpansionCards[i];
    }
    return kExpansionCards[0];
}

struct Config {
    std::string x32emu_path;
    std::string x32panel_path;
    std::string qemu_path;
    std::string firmware_path;
    std::string sd_path;
    std::string elf_path;
    std::string audio_out = "auto";
    std::string audio_in = "auto";
    std::string audio_out_dev;
    std::string audio_in_dev;
    std::string out_tap = "main";
    int audio_in_ch = 1;
    int tone_ch = 1;
    double tone_freq = 1000.0;
    std::string tone_amp = "0.25";
    std::string wav_in;
    std::string wav_out;
    std::string pcm_bridge;
    std::string aes50a_listen;
    std::string aes50b_listen;
    std::string xusb_name;
    std::string usb_disk_path;
    std::string card_id;
    std::string midi_sock;
    std::string model = "X32";
    std::string vnc = "127.0.0.1:32";
    int osc_port = 10023;
    bool launch_panel = true;
    bool xusb = false;
    bool snapshot = false;
};

struct AudioDevices {
    std::vector<std::string> inputs;
    std::vector<std::string> outputs;
    std::string raw;
};

std::string platform_name();
bool is_file(const std::string& p);
fs::path get_exe_dir(const char* argv0);
fs::path get_config_path();
fs::path get_work_dir();

void load_config(Config& cfg);
void save_config(const Config& cfg);
void auto_detect(Config& cfg, const fs::path& exe_dir);

AudioDevices scan_audio_devices(const std::string& x32emu_path);
std::string open_file_dialog(const std::string& filter,
                             const std::string& current,
                             std::string& err);
void open_url(const std::string& url);

// Runs verify / mk-sd / mk-elf ("verify", "sd", "elf", "both").
bool prepare_firmware(const std::string& mode,
                      Config& cfg,
                      std::string& output,
                      std::string& err);

std::string read_tail(const fs::path& p, std::size_t max_bytes = 12288);

struct ProcessHandle {
#ifdef _WIN32
    HANDLE handle = nullptr;
    DWORD pid = 0;
#else
    pid_t pid = -1;
#endif
    bool valid() const {
#ifdef _WIN32
        return handle != nullptr;
#else
        return pid > 0;
#endif
    }
};

class EmulatorStack {
public:
    ~EmulatorStack();
    bool is_running();
    fs::path log_path() const;
    bool start(Config& cfg, std::string& err);
    void stop();

private:
    std::mutex mu_;
    ProcessHandle dsp_;
    ProcessHandle qemu_;
    ProcessHandle panel_;

    ProcessHandle spawn_process(const std::vector<std::string>& args,
                                const std::map<std::string, std::string>& extra_env,
                                const fs::path& log_file,
                                std::string& err);
    void reap_locked();
    void stop_locked();
};

} // namespace x32::launcher
