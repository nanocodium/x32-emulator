#include "launcher/launcher_core.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>

#ifdef _WIN32
  #include <commdlg.h>
  #include <shellapi.h>
#elif defined(__APPLE__)
  #include <mach-o/dyld.h>
  #include <fcntl.h>
  #include <sys/wait.h>
  #include <unistd.h>
#else
  #include <fcntl.h>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

namespace x32::launcher {

namespace {

std::string env_or_empty(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string exe_suffix() {
#ifdef _WIN32
    return ".exe";
#else
    return "";
#endif
}

std::string trim_newlines(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string json_str(const std::string& s) { return "\"" + json_escape(s) + "\""; }

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    bool parse_flat_object(std::map<std::string, std::string>& strings,
                           std::map<std::string, double>& numbers,
                           std::map<std::string, bool>& bools) {
        skip_ws();
        if (!consume('{')) return false;
        skip_ws();
        if (peek() == '}') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            skip_ws();
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (!consume(':')) return false;
            skip_ws();
            char ch = peek();
            if (ch == '"') {
                std::string val;
                if (!parse_string(val)) return false;
                strings[key] = val;
            } else if (ch == 't' && s_.compare(pos_, 4, "true") == 0) {
                pos_ += 4;
                bools[key] = true;
            } else if (ch == 'f' && s_.compare(pos_, 5, "false") == 0) {
                pos_ += 5;
                bools[key] = false;
            } else if (ch == 'n' && s_.compare(pos_, 4, "null") == 0) {
                pos_ += 4;
            } else if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
                std::size_t start = pos_;
                if (peek() == '-') ++pos_;
                while (pos_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '.')) ++pos_;
                numbers[key] = std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr);
            } else {
                while (pos_ < s_.size() && s_[pos_] != ',' && s_[pos_] != '}') ++pos_;
            }
            skip_ws();
            if (consume(',')) continue;
            if (consume('}')) return true;
            return false;
        }
        return false;
    }

private:
    const std::string& s_;
    std::size_t pos_ = 0;

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    void skip_ws() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    bool consume(char c) {
        if (peek() == c) { ++pos_; return true; }
        return false;
    }
    bool parse_string(std::string& out) {
        if (!consume('"')) return false;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\' && pos_ < s_.size()) {
                char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
};

std::string find_in_path(const std::string& name) {
    std::string path_env = env_or_empty("PATH");
    if (path_env.empty()) return "";
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, sep)) {
        if (dir.empty()) continue;
        fs::path cand = fs::path(dir) / name;
        if (is_file(cand.string())) return cand.string();
    }
    return "";
}

std::string first_existing(const std::vector<fs::path>& candidates) {
    for (const auto& c : candidates) {
        std::error_code ec;
        if (!c.empty() && fs::is_regular_file(c, ec)) {
            fs::path norm = fs::weakly_canonical(c, ec);
            return ec ? c.string() : norm.string();
        }
    }
    return "";
}

#ifdef _WIN32
std::string win_quote_arg(const std::string& s) {
    if (s.find_first_of(" \t\"") == std::string::npos && !s.empty()) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out += "\"";
    return out;
}
#else
std::string shell_quote_posix(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out += "'";
    return out;
}
#endif

int run_capture(const std::vector<std::string>& args, std::string& output) {
    output.clear();
#ifdef _WIN32
    std::string cmdline;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i) cmdline += ' ';
        cmdline += win_quote_arg(args[i]);
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!::CreatePipe(&rd, &wr, &sa, 0)) {
        output = "Failed to create pipe.";
        return -1;
    }
    ::SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    std::vector<char> mut(cmdline.begin(), cmdline.end());
    mut.push_back('\0');
    BOOL ok = ::CreateProcessA(nullptr, mut.data(), nullptr, nullptr, TRUE,
                               CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    ::CloseHandle(wr);
    if (!ok) {
        ::CloseHandle(rd);
        output = "Failed to execute: " + args[0];
        return -1;
    }
    char buf[1024];
    DWORD n = 0;
    while (::ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n > 0) output.append(buf, n);
    ::CloseHandle(rd);
    ::WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    ::GetExitCodeProcess(pi.hProcess, &code);
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    return static_cast<int>(code);
#else
    int pfd[2];
    if (::pipe(pfd) != 0) { output = "Failed to create pipe."; return -1; }
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pfd[0]);
        ::close(pfd[1]);
        output = "fork() failed.";
        return -1;
    }
    if (pid == 0) {
        ::close(pfd[0]);
        ::dup2(pfd[1], STDOUT_FILENO);
        ::dup2(pfd[1], STDERR_FILENO);
        ::close(pfd[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }
    ::close(pfd[1]);
    char buf[1024];
    for (;;) {
        ssize_t n = ::read(pfd[0], buf, sizeof(buf));
        if (n <= 0) break;
        output.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pfd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

std::string parse_vnc_port(const std::string& vnc) {
    auto colon = vnc.rfind(':');
    if (colon == std::string::npos || colon + 1 >= vnc.size()) return "5932";
    int n = std::atoi(vnc.substr(colon + 1).c_str());
    if (n <= 0) return "5932";
    if (n < 100) n += 5900;
    return std::to_string(n);
}

void check_one(ProcessHandle& ph) {
    if (!ph.valid()) return;
#ifdef _WIN32
    if (::WaitForSingleObject(ph.handle, 0) == WAIT_OBJECT_0) {
        ::CloseHandle(ph.handle);
        ph.handle = nullptr;
        ph.pid = 0;
    }
#else
    int status = 0;
    pid_t r = ::waitpid(ph.pid, &status, WNOHANG);
    if (r == ph.pid || r < 0) ph.pid = -1;
#endif
}

void kill_one(ProcessHandle& ph) {
    if (!ph.valid()) return;
#ifdef _WIN32
    ::TerminateProcess(ph.handle, 0);
    ::WaitForSingleObject(ph.handle, 2000);
    ::CloseHandle(ph.handle);
    ph.handle = nullptr;
    ph.pid = 0;
#else
    if (::kill(-ph.pid, SIGTERM) != 0) ::kill(ph.pid, SIGTERM);
    for (int i = 0; i < 20; ++i) {
        int st = 0;
        if (::waitpid(ph.pid, &st, WNOHANG) == ph.pid) { ph.pid = -1; return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (::kill(-ph.pid, SIGKILL) != 0) ::kill(ph.pid, SIGKILL);
    int st = 0;
    ::waitpid(ph.pid, &st, 0);
    ph.pid = -1;
#endif
}

} // namespace

std::string platform_name() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "Linux";
#endif
}

bool is_file(const std::string& p) {
    if (p.empty()) return false;
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

fs::path get_exe_dir(const char* argv0) {
    std::error_code ec;
#ifdef _WIN32
    char buf[MAX_PATH * 4];
    DWORD len = ::GetModuleFileNameA(nullptr, buf, sizeof(buf));
    if (len > 0 && len < sizeof(buf)) return fs::path(buf).parent_path();
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        std::string buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) == 0) {
            fs::path p = fs::weakly_canonical(fs::path(buf.c_str()), ec);
            if (!ec) return p.parent_path();
        }
    }
#elif defined(__linux__)
    if (fs::exists("/proc/self/exe", ec)) {
        return fs::read_symlink("/proc/self/exe", ec).parent_path();
    }
#endif
    if (argv0 && *argv0) {
        fs::path p = fs::absolute(argv0, ec);
        if (!ec) return p.parent_path();
    }
    return fs::current_path(ec);
}

fs::path get_config_path() {
#ifdef _WIN32
    std::string appdata = env_or_empty("APPDATA");
    if (appdata.empty()) appdata = env_or_empty("USERPROFILE");
    return fs::path(appdata) / "x32launcher" / "config.json";
#elif defined(__APPLE__)
    return fs::path(env_or_empty("HOME")) / "Library" / "Application Support" / "x32launcher" / "config.json";
#else
    std::string xdg = env_or_empty("XDG_CONFIG_HOME");
    if (!xdg.empty()) return fs::path(xdg) / "x32launcher" / "config.json";
    return fs::path(env_or_empty("HOME")) / ".config" / "x32launcher" / "config.json";
#endif
}

fs::path get_work_dir() {
    std::error_code ec;
    fs::path d = fs::temp_directory_path(ec) / "x32-console";
    fs::create_directories(d, ec);
    return d;
}

void save_config(const Config& c) {
    const fs::path p = get_config_path();
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return;
    f << "{\n"
      << "  \"x32emu_path\": " << json_str(c.x32emu_path) << ",\n"
      << "  \"x32panel_path\": " << json_str(c.x32panel_path) << ",\n"
      << "  \"qemu_path\": " << json_str(c.qemu_path) << ",\n"
      << "  \"firmware_path\": " << json_str(c.firmware_path) << ",\n"
      << "  \"sd_path\": " << json_str(c.sd_path) << ",\n"
      << "  \"elf_path\": " << json_str(c.elf_path) << ",\n"
      << "  \"audio_out\": " << json_str(c.audio_out) << ",\n"
      << "  \"audio_in\": " << json_str(c.audio_in) << ",\n"
      << "  \"audio_out_dev\": " << json_str(c.audio_out_dev) << ",\n"
      << "  \"audio_in_dev\": " << json_str(c.audio_in_dev) << ",\n"
      << "  \"out_tap\": " << json_str(c.out_tap) << ",\n"
      << "  \"audio_in_ch\": " << c.audio_in_ch << ",\n"
      << "  \"tone_ch\": " << c.tone_ch << ",\n"
      << "  \"tone_freq\": " << c.tone_freq << ",\n"
      << "  \"tone_amp\": " << json_str(c.tone_amp) << ",\n"
      << "  \"wav_in\": " << json_str(c.wav_in) << ",\n"
      << "  \"wav_out\": " << json_str(c.wav_out) << ",\n"
      << "  \"pcm_bridge\": " << json_str(c.pcm_bridge) << ",\n"
      << "  \"aes50a_listen\": " << json_str(c.aes50a_listen) << ",\n"
      << "  \"aes50b_listen\": " << json_str(c.aes50b_listen) << ",\n"
      << "  \"xusb_name\": " << json_str(c.xusb_name) << ",\n"
      << "  \"usb_disk_path\": " << json_str(c.usb_disk_path) << ",\n"
      << "  \"card_id\": " << json_str(c.card_id) << ",\n"
      << "  \"midi_sock\": " << json_str(c.midi_sock) << ",\n"
      << "  \"model\": " << json_str(c.model) << ",\n"
      << "  \"vnc\": " << json_str(c.vnc) << ",\n"
      << "  \"osc_port\": " << c.osc_port << ",\n"
      << "  \"launch_panel\": " << (c.launch_panel ? "true" : "false") << ",\n"
      << "  \"xusb\": " << (c.xusb ? "true" : "false") << ",\n"
      << "  \"snapshot\": " << (c.snapshot ? "true" : "false") << "\n"
      << "}\n";
}

void load_config(Config& c) {
    const fs::path p = get_config_path();
    std::ifstream f(p, std::ios::binary);
    if (!f) return;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::map<std::string, std::string> strings;
    std::map<std::string, double> numbers;
    std::map<std::string, bool> bools;
    JsonParser parser(ss.str());
    if (!parser.parse_flat_object(strings, numbers, bools)) return;
    auto set_s = [&](const char* k, std::string& dst) {
        auto it = strings.find(k);
        if (it != strings.end()) dst = it->second;
    };
    set_s("x32emu_path", c.x32emu_path);
    set_s("x32panel_path", c.x32panel_path);
    set_s("qemu_path", c.qemu_path);
    set_s("firmware_path", c.firmware_path);
    set_s("sd_path", c.sd_path);
    set_s("elf_path", c.elf_path);
    set_s("audio_out", c.audio_out);
    set_s("audio_in", c.audio_in);
    set_s("audio_out_dev", c.audio_out_dev);
    set_s("audio_in_dev", c.audio_in_dev);
    set_s("out_tap", c.out_tap);
    set_s("tone_amp", c.tone_amp);
    set_s("wav_in", c.wav_in);
    set_s("wav_out", c.wav_out);
    set_s("pcm_bridge", c.pcm_bridge);
    set_s("aes50a_listen", c.aes50a_listen);
    set_s("aes50b_listen", c.aes50b_listen);
    set_s("xusb_name", c.xusb_name);
    set_s("usb_disk_path", c.usb_disk_path);
    set_s("card_id", c.card_id);
    set_s("midi_sock", c.midi_sock);
    set_s("model", c.model);
    set_s("vnc", c.vnc);
    if (numbers.count("audio_in_ch")) c.audio_in_ch = std::clamp(static_cast<int>(numbers["audio_in_ch"]), 1, 32);
    if (numbers.count("tone_ch")) c.tone_ch = std::clamp(static_cast<int>(numbers["tone_ch"]), 0, 40);
    if (numbers.count("tone_freq")) c.tone_freq = std::clamp(numbers["tone_freq"], 20.0, 20000.0);
    if (numbers.count("osc_port")) c.osc_port = std::clamp(static_cast<int>(numbers["osc_port"]), 1, 65535);
    if (bools.count("launch_panel")) c.launch_panel = bools["launch_panel"];
    if (bools.count("xusb")) c.xusb = bools["xusb"];
    if (bools.count("snapshot")) c.snapshot = bools["snapshot"];
}

void auto_detect(Config& cfg, const fs::path& exe_dir) {
    const std::string ext = exe_suffix();
    std::vector<fs::path> bin_roots = {
        exe_dir,
        exe_dir / ".." / "bin",
        exe_dir / ".." / ".." / ".." / "bin",
        fs::current_path(),
        fs::current_path() / "emulator" / "build",
        fs::current_path() / "build",
        fs::current_path() / "bin",
    };

    if (!is_file(cfg.x32emu_path)) {
        std::vector<fs::path> cands;
        for (const auto& r : bin_roots) cands.push_back(r / ("x32emu" + ext));
        std::string found = first_existing(cands);
        if (found.empty()) found = find_in_path("x32emu" + ext);
        if (!found.empty()) cfg.x32emu_path = found;
    }
    if (!is_file(cfg.x32panel_path)) {
        std::vector<fs::path> cands;
        for (const auto& r : bin_roots) cands.push_back(r / ("x32panel" + ext));
        std::string found = first_existing(cands);
        if (found.empty()) found = find_in_path("x32panel" + ext);
        if (!found.empty()) cfg.x32panel_path = found;
    }
    if (!is_file(cfg.qemu_path)) {
        std::string env_q = env_or_empty("X32_QEMU");
        std::vector<fs::path> cands;
        if (!env_q.empty()) cands.push_back(env_q);
        for (const auto& r : bin_roots) cands.push_back(r / ("qemu-system-arm" + ext));
        std::string home = env_or_empty("HOME");
        if (!home.empty()) cands.push_back(fs::path(home) / "qemu" / "build" / ("qemu-system-arm" + ext));
        cands.push_back("/root/qemu/build/qemu-system-arm");
        cands.push_back("C:\\msys64\\mingw64\\bin\\qemu-system-arm.exe");
        std::string found = first_existing(cands);
        if (found.empty()) found = find_in_path("qemu-system-arm" + ext);
        if (!found.empty()) cfg.qemu_path = found;
    }

    std::vector<fs::path> data_roots = {
        exe_dir / ".." / "data",
        exe_dir / "data",
        fs::current_path() / "firmware",
        fs::current_path() / "data",
        fs::current_path() / "emulator" / "run4",
        fs::current_path() / "emulator" / "run",
    };
    if (!is_file(cfg.firmware_path)) {
        std::string f = first_existing({
            fs::current_path() / "firmware" / "X32_Firmware_4.13.update",
            exe_dir / ".." / "data" / "X32_Firmware_4.13.update",
            exe_dir / "X32_Firmware_4.13.update",
        });
        if (!f.empty()) cfg.firmware_path = f;
    }
    if (!is_file(cfg.sd_path)) {
        std::vector<fs::path> cands;
        for (const auto& r : data_roots) {
            cands.push_back(r / "sd_core.img");
            cands.push_back(r / "sd.img");
        }
        std::string f = first_existing(cands);
        if (!f.empty()) cfg.sd_path = f;
    }
    // Check if an existing ELF actually carries the :CFG / MDL=X32 boot config segment.
    auto elf_has_cfg = [](const std::string& p) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        std::string buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return buf.find("MDL=") != std::string::npos;
    };
    if (!is_file(cfg.elf_path) || !elf_has_cfg(cfg.elf_path)) {
        cfg.elf_path.clear();
        for (const auto& r : data_roots) {
            fs::path cand = r / "dcpapp.elf";
            if (is_file(cand.string()) && elf_has_cfg(cand.string())) {
                cfg.elf_path = cand.string();
                break;
            }
        }
    }
}

AudioDevices scan_audio_devices(const std::string& x32emu_path) {
    AudioDevices res;
    auto push_unique = [](std::vector<std::string>& v, const std::string& s) {
        if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    };
#if defined(__linux__)
    if (!find_in_path("pactl").empty()) {
        std::string src, snk;
        run_capture({"pactl", "list", "short", "sources"}, src);
        run_capture({"pactl", "list", "short", "sinks"}, snk);
        auto parse_pactl = [&](const std::string& text, std::vector<std::string>& dst) {
            std::istringstream iss(text);
            std::string line;
            while (std::getline(iss, line)) {
                std::istringstream ls(line);
                std::string idx, name;
                if (ls >> idx >> name) push_unique(dst, name);
            }
        };
        parse_pactl(src, res.inputs);
        parse_pactl(snk, res.outputs);
        res.raw = "=== Audio Inputs (Sources) ===\n" + src + "\n=== Audio Outputs (Sinks) ===\n" + snk;
    }
#endif
    if (res.inputs.empty() && res.outputs.empty() && is_file(x32emu_path)) {
        run_capture({x32emu_path, "dsp-server", "--list-audio"}, res.raw);
        std::istringstream iss(res.raw);
        std::string line;
        while (std::getline(iss, line)) {
            auto p_in = line.find("IN [");
            if (p_in != std::string::npos) {
                auto col = line.find(": ", p_in);
                if (col != std::string::npos) {
                    std::string name = line.substr(col + 2);
                    auto par = name.rfind(" (ch=");
                    if (par != std::string::npos) name = name.substr(0, par);
                    push_unique(res.inputs, trim_newlines(name));
                }
            }
            auto p_out = line.find("OUT[");
            if (p_out != std::string::npos) {
                auto col = line.find(": ", p_out);
                if (col != std::string::npos) {
                    std::string name = line.substr(col + 2);
                    auto par = name.rfind(" (ch=");
                    if (par != std::string::npos) name = name.substr(0, par);
                    push_unique(res.outputs, trim_newlines(name));
                }
            }
#ifdef __APPLE__
            if (line.size() >= 12 && (line[0] == '*' || line[0] == ' ') &&
                (line[5] == '*' || line[5] == ' ') && line.find("IN_CH") == std::string::npos) {
                std::string name = line.substr(10, std::min<std::size_t>(34, line.size() - 10));
                while (!name.empty() && name.back() == ' ') name.pop_back();
                if (!name.empty()) {
                    push_unique(res.inputs, name);
                    push_unique(res.outputs, name);
                }
            }
#endif
        }
    }
    return res;
}

std::string open_file_dialog(const std::string& filter,
                             const std::string& current,
                             std::string& err) {
    err.clear();
#ifdef _WIN32
    char file_buf[MAX_PATH * 4]{};
    if (!current.empty() && current.size() < sizeof(file_buf)) {
        std::strncpy(file_buf, current.c_str(), sizeof(file_buf) - 1);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = sizeof(file_buf);
    if (filter == "update") ofn.lpstrFilter = "Firmware Update (*.update)\0*.update\0All Files (*.*)\0*.*\0";
    else if (filter == "img") ofn.lpstrFilter = "SD Card Image (*.img)\0*.img\0All Files (*.*)\0*.*\0";
    else if (filter == "elf") ofn.lpstrFilter = "ELF Binary (*.elf)\0*.elf\0All Files (*.*)\0*.*\0";
    else if (filter == "wav") ofn.lpstrFilter = "WAV Audio (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
    else if (filter == "exe") ofn.lpstrFilter = "Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
    else ofn.lpstrFilter = "All Files (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetOpenFileNameA(&ofn)) return std::string(file_buf);
    return "";
#elif defined(__APPLE__)
    std::string out;
    int rc = run_capture({
        "osascript", "-e",
        "try\nPOSIX path of (choose file with prompt \"Select file\")\non error\nreturn \"\"\nend try"
    }, out);
    if (rc != 0) { err = "Failed to open macOS file dialog."; return ""; }
    return trim_newlines(out);
#else
    std::string out;
    if (!find_in_path("zenity").empty()) {
        std::vector<std::string> cmd = {"zenity", "--file-selection", "--title=Select file"};
        if (!current.empty()) cmd.push_back("--filename=" + current);
        if (filter == "update") cmd.push_back("--file-filter=Firmware (*.update) | *.update");
        else if (filter == "img") cmd.push_back("--file-filter=SD Image (*.img) | *.img");
        else if (filter == "elf") cmd.push_back("--file-filter=ELF (*.elf) | *.elf");
        else if (filter == "wav") cmd.push_back("--file-filter=WAV Audio (*.wav) | *.wav");
        if (filter != "all" && filter != "exe") cmd.push_back("--file-filter=All files | *");
        int rc = run_capture(cmd, out);
        if (rc == 0) return trim_newlines(out);
        if (rc == 1) return "";
    }
    if (!find_in_path("kdialog").empty()) {
        std::vector<std::string> cmd = {"kdialog", "--getopenfilename"};
        cmd.push_back(!current.empty() ? fs::path(current).parent_path().string() : ".");
        int rc = run_capture(cmd, out);
        if (rc == 0) return trim_newlines(out);
        if (rc == 1) return "";
    }
    err = "No native file picker (zenity/kdialog) found. Type the path directly.";
    return "";
#endif
}

void open_url(const std::string& url) {
#ifdef _WIN32
    ::ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    std::string cmd = "open " + shell_quote_posix(url) + " >/dev/null 2>&1 &";
    std::system(cmd.c_str());
#else
    if (!find_in_path("xdg-open").empty()) {
        std::string cmd = "xdg-open " + shell_quote_posix(url) + " >/dev/null 2>&1 &";
        std::system(cmd.c_str());
    }
#endif
}

bool prepare_firmware(const std::string& mode, Config& cfg, std::string& output, std::string& err) {
    output.clear();
    err.clear();
    if (!is_file(cfg.x32emu_path)) { err = "x32emu executable not found."; return false; }
    if (!is_file(cfg.firmware_path)) { err = "Select your firmware .update file first."; return false; }

    fs::path default_dir = fs::path(cfg.firmware_path).parent_path() / "x32-data";
    std::error_code ec;
    if (mode == "verify") {
        std::string out;
        int rc = run_capture({cfg.x32emu_path, "verify", cfg.firmware_path}, out);
        output += "$ x32emu verify\n" + out + "\n";
        if (rc != 0) { err = "Firmware verification failed."; return false; }
    }
    if (mode == "sd" || mode == "both") {
        if (cfg.sd_path.empty()) {
            fs::create_directories(default_dir, ec);
            cfg.sd_path = (default_dir / "sd_core.img").string();
        } else {
            fs::path parent = fs::path(cfg.sd_path).parent_path();
            if (!parent.empty()) fs::create_directories(parent, ec);
        }
        std::string out;
        int rc = run_capture({cfg.x32emu_path, "mk-sd", cfg.firmware_path, cfg.sd_path}, out);
        output += "$ x32emu mk-sd\n" + out + "\n";
        if (rc != 0) { err = "Could not build the virtual SD card from that file."; return false; }
    }
    if (mode == "elf" || mode == "both") {
        if (cfg.elf_path.empty()) {
            fs::create_directories(default_dir, ec);
            cfg.elf_path = (default_dir / "dcpapp.elf").string();
        } else {
            fs::path parent = fs::path(cfg.elf_path).parent_path();
            if (!parent.empty()) fs::create_directories(parent, ec);
        }
        std::string out;
        std::vector<std::string> elf_args = {cfg.x32emu_path, "mk-elf", cfg.firmware_path, cfg.elf_path};
        if (!cfg.model.empty() && cfg.model != "X32") {
            elf_args.push_back("--config");
            elf_args.push_back("MDL=" + cfg.model);
        }
        int rc = run_capture(elf_args, out);
        output += "$ x32emu mk-elf\n" + out + "\n";
        if (rc != 0) { err = "Could not prepare the X32 software from that file."; return false; }
    }
    save_config(cfg);
    return true;
}

std::string read_tail(const fs::path& p, std::size_t max_bytes) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    f.seekg(0, std::ios::end);
    std::streamoff size = f.tellg();
    if (size <= 0) return "";
    std::streamoff start = (static_cast<std::size_t>(size) > max_bytes)
                               ? (size - static_cast<std::streamoff>(max_bytes))
                               : 0;
    f.seekg(start, std::ios::beg);
    std::string out(static_cast<std::size_t>(size - start), '\0');
    f.read(out.data(), static_cast<std::streamsize>(out.size()));
    return out;
}

EmulatorStack::~EmulatorStack() { stop(); }

bool EmulatorStack::is_running() {
    std::lock_guard<std::mutex> lk(mu_);
    reap_locked();
    return qemu_.valid() || dsp_.valid() || panel_.valid();
}

fs::path EmulatorStack::log_path() const { return get_work_dir() / "launcher.log"; }

bool EmulatorStack::start(Config& cfg, std::string& err) {
    // Auto-prepare SD card image and ARM ELF if missing and user chose a .update file.
    if ((!is_file(cfg.sd_path) || !is_file(cfg.elf_path)) && is_file(cfg.firmware_path) && is_file(cfg.x32emu_path)) {
        std::string prep_out, prep_err;
        if (!is_file(cfg.sd_path) && !is_file(cfg.elf_path)) {
            if (!prepare_firmware("both", cfg, prep_out, prep_err)) { err = prep_err; return false; }
        } else if (!is_file(cfg.sd_path)) {
            if (!prepare_firmware("sd", cfg, prep_out, prep_err)) { err = prep_err; return false; }
        } else {
            if (!prepare_firmware("elf", cfg, prep_out, prep_err)) { err = prep_err; return false; }
        }
    }
    std::lock_guard<std::mutex> lk(mu_);
    reap_locked();
    if (qemu_.valid() || dsp_.valid() || panel_.valid()) {
        err = "Emulator is already running.";
        return false;
    }
    if (!is_file(cfg.x32emu_path)) { err = "Emulator engine (x32emu) not found. Open Advanced Setup to pick it."; return false; }
    if (!is_file(cfg.qemu_path)) { err = "QEMU (qemu-system-arm) not found. Open Advanced Setup to pick it."; return false; }
    if (!is_file(cfg.sd_path) || !is_file(cfg.elf_path)) {
        err = "Please pick your X32 firmware (.update) file in Step 1 first.";
        return false;
    }

    fs::path work = get_work_dir();
    std::error_code ec;
    fs::create_directories(work, ec);
    fs::path log_file = work / "launcher.log";
    {
        std::ofstream trunc(log_file, std::ios::binary | std::ios::trunc);
        trunc << "=== X32 Emulator Launcher session ===\n";
    }

#ifdef _WIN32
    std::string dsp_sock = "tcp:127.0.0.1:10025";
    std::string surf_sock = "tcp:127.0.0.1:10026";
#else
    std::string dsp_sock = (work / "dsp.sock").string();
    std::string surf_sock = (work / "surface.sock").string();
    fs::remove(dsp_sock, ec);
    fs::remove(surf_sock, ec);
#endif
    const std::string vnc_port = parse_vnc_port(cfg.vnc);
    const std::string stats_path = (work / "stats.txt").string();
    const std::string serial_log = (work / "serial.log").string();

    std::vector<std::string> dsp_args = {
        cfg.x32emu_path, "dsp-server",
        "--sock", dsp_sock,
        "--audio-out", cfg.audio_out.empty() ? "auto" : cfg.audio_out,
        "--audio-in", cfg.audio_in.empty() ? "auto" : cfg.audio_in,
        "--audio-in-ch", std::to_string(std::clamp(cfg.audio_in_ch, 1, 32)),
        "--out-tap", cfg.out_tap.empty() ? "main" : cfg.out_tap,
        "--tone-ch", std::to_string(std::clamp(cfg.tone_ch, 0, 40)),
        "--tone-freq", std::to_string(cfg.tone_freq),
        "--tone-amp", cfg.tone_amp.empty() ? "0.25" : cfg.tone_amp,
        "--stats", stats_path
    };
    if (!cfg.audio_in_dev.empty()) { dsp_args.push_back("--audio-in-dev"); dsp_args.push_back(cfg.audio_in_dev); }
    if (!cfg.audio_out_dev.empty()) { dsp_args.push_back("--audio-out-dev"); dsp_args.push_back(cfg.audio_out_dev); }
    if (!cfg.wav_in.empty()) { dsp_args.push_back("--wav-in"); dsp_args.push_back(cfg.wav_in); }
    if (!cfg.wav_out.empty()) { dsp_args.push_back("--wav-out"); dsp_args.push_back(cfg.wav_out); }
    if (!cfg.pcm_bridge.empty()) { dsp_args.push_back("--pcm-bridge"); dsp_args.push_back(cfg.pcm_bridge); }
    if (!cfg.aes50a_listen.empty()) { dsp_args.push_back("--aes50a-listen"); dsp_args.push_back(cfg.aes50a_listen); }
    if (!cfg.aes50b_listen.empty()) { dsp_args.push_back("--aes50b-listen"); dsp_args.push_back(cfg.aes50b_listen); }
    if (cfg.xusb) {
        dsp_args.push_back("--xusb");
        if (!cfg.xusb_name.empty()) { dsp_args.push_back("--xusb-name"); dsp_args.push_back(cfg.xusb_name); }
    }

    dsp_ = spawn_process(dsp_args, {}, log_file, err);
    if (!dsp_.valid()) { stop_locked(); return false; }

#ifndef _WIN32
    for (int i = 0; i < 60 && !fs::exists(dsp_sock, ec); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
#endif

    std::vector<std::string> qemu_args = {
        cfg.qemu_path, "-M", "imx25-pdk",
        "-kernel", cfg.elf_path,
        "-vnc", cfg.vnc.empty() ? "127.0.0.1:32" : cfg.vnc,
        "-monitor", "tcp:127.0.0.1:4590,server,nowait",
        "-serial", "file:" + serial_log,
        "-nic", "user,hostfwd=udp::" + std::to_string(cfg.osc_port) + "-:10023",
        "-drive", "if=sd,index=0,format=raw,file=" + cfg.sd_path,
        "-no-reboot"
    };
    if (cfg.snapshot) {
        qemu_args.push_back("-snapshot");
    }
    if (!cfg.usb_disk_path.empty() && is_file(cfg.usb_disk_path)) {
        qemu_args.push_back("-drive");
        qemu_args.push_back("if=none,id=usbstick,format=raw,file=" + cfg.usb_disk_path);
        qemu_args.push_back("-device");
        qemu_args.push_back("usb-storage,id=u1,bus=usb-bus.1,drive=usbstick");
    }
    std::map<std::string, std::string> qemu_env = {
        {"X32_DSP_SOCK", dsp_sock},
        {"X32_SURFACE_SOCK", surf_sock}
    };
    if (!cfg.card_id.empty()) qemu_env["X32_CARD_ID"] = cfg.card_id;
    if (!cfg.midi_sock.empty()) qemu_env["X32_MIDI_SOCK"] = cfg.midi_sock;
    qemu_ = spawn_process(qemu_args, qemu_env, log_file, err);
    if (!qemu_.valid()) { stop_locked(); return false; }

    if (cfg.launch_panel && is_file(cfg.x32panel_path)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        std::string vnc_host = "127.0.0.1";
        if (!cfg.vnc.empty()) {
            const auto col = cfg.vnc.rfind(':');
            if (col != std::string::npos && col > 0) {
                vnc_host = cfg.vnc.substr(0, col);
                if (vnc_host == "0.0.0.0") vnc_host = "127.0.0.1";
            }
        }
        std::vector<std::string> panel_args = {
            cfg.x32panel_path,
            "--surface", surf_sock,
            "--vnc", vnc_host + ":" + vnc_port
        };
        std::string perr;
        panel_ = spawn_process(panel_args, {}, log_file, perr);
        if (!panel_.valid()) {
            std::ofstream lf(log_file, std::ios::app);
            lf << "[launcher] warning: failed to launch x32panel: " << perr << "\n";
        }
    }

    {
        std::ofstream lf(log_file, std::ios::app);
        lf << "[launcher] Started DSP server, QEMU (VNC " << cfg.vnc
           << ", OSC UDP " << cfg.osc_port << ")"
           << (panel_.valid() ? ", and x32panel" : "") << ".\n";
    }
    return true;
}

void EmulatorStack::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    stop_locked();
}

ProcessHandle EmulatorStack::spawn_process(const std::vector<std::string>& args,
                                           const std::map<std::string, std::string>& extra_env,
                                           const fs::path& log_file,
                                           std::string& err) {
    ProcessHandle ph;
#ifdef _WIN32
    for (const auto& kv : extra_env) ::SetEnvironmentVariableA(kv.first.c_str(), kv.second.c_str());
    std::string cmdline;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i) cmdline += ' ';
        cmdline += win_quote_arg(args[i]);
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE lf = ::CreateFileA(log_file.string().c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = (lf != INVALID_HANDLE_VALUE) ? lf : nullptr;
    si.hStdError = (lf != INVALID_HANDLE_VALUE) ? lf : nullptr;
    PROCESS_INFORMATION pi{};
    std::vector<char> mut(cmdline.begin(), cmdline.end());
    mut.push_back('\0');
    DWORD flags = CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
    if (args[0].find("x32panel") != std::string::npos) flags = CREATE_NEW_PROCESS_GROUP;
    BOOL ok = ::CreateProcessA(nullptr, mut.data(), nullptr, nullptr, TRUE,
                               flags, nullptr, nullptr, &si, &pi);
    if (lf != INVALID_HANDLE_VALUE) ::CloseHandle(lf);
    for (const auto& kv : extra_env) ::SetEnvironmentVariableA(kv.first.c_str(), nullptr);
    if (!ok) {
        err = "Failed to start " + args[0] + " (error " + std::to_string(::GetLastError()) + ")";
        return ph;
    }
    ::CloseHandle(pi.hThread);
    ph.handle = pi.hProcess;
    ph.pid = pi.dwProcessId;
#else
    pid_t pid = ::fork();
    if (pid < 0) { err = "fork() failed for " + args[0]; return ph; }
    if (pid == 0) {
        ::setpgid(0, 0);
        int fd = ::open(log_file.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            ::dup2(fd, STDOUT_FILENO);
            ::dup2(fd, STDERR_FILENO);
            ::close(fd);
        }
        for (const auto& kv : extra_env) ::setenv(kv.first.c_str(), kv.second.c_str(), 1);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }
    ph.pid = pid;
#endif
    return ph;
}

void EmulatorStack::reap_locked() {
    bool qemu_was_valid = qemu_.valid();
    check_one(panel_);
    check_one(qemu_);
    check_one(dsp_);
    // If QEMU exits or crashes, stop the stray DSP server and panel so the UI
    // doesn't stay stuck on "Running" forever.
    if (qemu_was_valid && !qemu_.valid()) {
        stop_locked();
    }
}

void EmulatorStack::stop_locked() {
    kill_one(panel_);
    kill_one(qemu_);
    kill_one(dsp_);
#ifndef _WIN32
    std::error_code ec;
    fs::path work = get_work_dir();
    fs::remove(work / "dsp.sock", ec);
    fs::remove(work / "surface.sock", ec);
#endif
}

} // namespace x32::launcher
