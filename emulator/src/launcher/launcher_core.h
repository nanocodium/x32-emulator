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
