#include "emu/qemu_runner.h"
#include "emu/elf32.h"

#include <array>
#include <cstdint>
#include <system_error>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace x32::emu {

namespace {

bool file_exists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

std::string quote(const std::string& s) { return "\"" + s + "\""; }

bool is_windows_qemu(const std::string& qemu) {
    return qemu.find(".exe") != std::string::npos || qemu.rfind("C:\\", 0) == 0 || qemu.find("/mnt/") == 0;
}

// Convert /mnt/<drive>/... to <DRIVE>:\... for a Windows QEMU binary.
std::string to_qemu_path(const std::string& p, bool windows_qemu) {
    if (!windows_qemu) return p;
    if (p.size() > 6 && p.rfind("/mnt/", 0) == 0 && p[6] == '/') {
        std::string out;
        out += static_cast<char>(std::toupper(static_cast<unsigned char>(p[5])));
        out += ":";
        for (std::size_t i = 6; i < p.size(); ++i) {
            out += (p[i] == '/') ? '\\' : p[i];
        }
        return out;
    }
    return p;
}

std::string read_text(const std::string& path, std::size_t max_bytes) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::string out;
    out.resize(max_bytes);
    f.read(out.data(), static_cast<std::streamsize>(max_bytes));
    out.resize(static_cast<std::size_t>(f.gcount()));
    return out;
}

} // namespace

std::string find_qemu_system_arm() {
    if (const char* env = std::getenv("X32_QEMU"); env && *env && file_exists(env)) {
        return env;
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        std::string hq = std::string(home) + "/qemu/build/qemu-system-arm";
        if (file_exists(hq)) return hq;
    }
    // Prefer the project's patched build (fsl_esdhc/fsl_cspi/x32-* devices);
    // the stock QEMU cannot boot the firmware.
    const std::array<const char*, 7> candidates = {
        "/root/qemu/build/qemu-system-arm",
        "/mnt/c/Program Files/qemu/qemu-system-arm.exe",
        "C:\\Program Files\\qemu\\qemu-system-arm.exe",
        "/usr/bin/qemu-system-arm",
        "/usr/local/bin/qemu-system-arm",
        "C:\\Program Files\\qemu\\qemu-system-arm",
        "/opt/qemu/bin/qemu-system-arm",
    };
    for (const char* c : candidates) {
        if (file_exists(c)) return c;
    }
    return "qemu-system-arm"; // rely on PATH
}

QemuRunResult run_imx25(const std::string& qemu_path,
                        const std::vector<std::uint8_t>& image,
                        std::uint32_t load_addr,
                        const std::string& workdir,
                        int timeout_seconds,
                        const std::vector<std::uint8_t>& boot_config,
                        const std::vector<std::string>& extra_args,
                        const QemuDisplayOptions& display) {
    QemuRunResult result;
    std::error_code ec;
    std::filesystem::create_directories(workdir, ec);
    const std::string elf_path = workdir + "/dcpapp.elf";
    const std::string qlog_path = workdir + "/qemu.log";
    const std::string slog_path = workdir + "/serial.log";

    const auto elf = make_elf32_arm(image, load_addr, load_addr,
                                    boot_config.empty() ? 0 : 0x78000000u, boot_config);
    if (!boot_config.empty()) {
        write_file(workdir + "/bootconfig.bin", boot_config);
    }
    if (!write_file(elf_path, elf)) {
        result.stdout_text = "failed to write " + elf_path;
        return result;
    }

    const bool win = is_windows_qemu(qemu_path);
    const std::string elf_q = to_qemu_path(elf_path, win);
    const std::string qlog_q = to_qemu_path(qlog_path, win);
    const std::string slog_q = to_qemu_path(slog_path, win);

    // Build the QEMU command. The generic ARM loader handles the ELF and sets
    // the CPU entry point; we trace unimplemented device accesses.
    std::ostringstream cmd;
    cmd << quote(qemu_path) << " -M imx25-pdk"
        << " -kernel " << quote(elf_q);
    if (display.vnc.empty()) {
        cmd << " -display none";
    } else {
        cmd << " -vnc " << display.vnc;
    }
    if (display.monitor.empty()) {
        cmd << " -monitor none";
    } else {
        cmd << " -monitor " << display.monitor;
    }
    cmd << " -serial file:" << quote(slog_q);
    if (!display.nic.empty()) {
        cmd << " -nic " << display.nic;
    }
    if (display.trace) {
        cmd << " -d guest_errors,unimp"
            << " -D " << quote(qlog_q);
    }
    cmd << " -no-reboot";
    for (const auto& a : extra_args) {
        cmd << " " << a;
    }
    result.command = cmd.str();

    // POSIX timeout wrapper keeps this bounded; on Windows the caller may kill.
    std::ostringstream full;
#if defined(_WIN32)
    full << cmd.str();
#elif defined(__APPLE__)
    if (timeout_seconds > 0) {
        const std::string run_sh = workdir + "/run_qemu.sh";
        std::string sh_body = "#!/bin/sh\nexec " + cmd.str() + "\n";
        write_file(run_sh, std::vector<std::uint8_t>(sh_body.begin(), sh_body.end()));
        full << "python3 -c 'import subprocess,sys\n"
                "p=subprocess.Popen([\"/bin/sh\", sys.argv[2]])\n"
                "rc=137\n"
                "try:\n"
                " rc=p.wait(timeout=int(sys.argv[1]))\n"
                "except subprocess.TimeoutExpired:\n"
                " p.kill(); p.wait()\n"
                "sys.exit(rc)' "
             << timeout_seconds << " " << quote(run_sh);
    } else {
        full << cmd.str();
    }
#else
    if (timeout_seconds > 0) {
        full << "timeout --signal=KILL " << timeout_seconds << " ";
    }
    full << cmd.str();
#endif

#ifdef _WIN32
    FILE* pipe = ::_popen(full.str().c_str(), "r");
    if (!pipe) {
        result.stdout_text = "failed to launch qemu";
        return result;
    }
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        result.stdout_text += buffer;
    }
    const int rc = ::_pclose(pipe);
#else
    FILE* pipe = ::popen(full.str().c_str(), "r");
    if (!pipe) {
        result.stdout_text = "failed to launch qemu";
        return result;
    }
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        result.stdout_text += buffer;
    }
    const int rc = ::pclose(pipe);
#endif
    result.exit_code = rc;
#if !defined(_WIN32)
    // timeout(1) conventions; through popen the wait status may be shifted (124<<8).
    result.timed_out = (rc == 124 || rc == 137 || rc == (124 << 8) || rc == (137 << 8));
#endif
    result.qemu_log = read_text(qlog_path, 1 << 18);
    result.serial_log = read_text(slog_path, 1 << 16);
    return result;
}

} // namespace x32::emu
