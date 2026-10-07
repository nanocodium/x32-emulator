#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace x32::emu {

struct QemuRunResult {
    int exit_code = -1;
    std::string command;
    std::string stdout_text;
    std::string qemu_log;
    std::string serial_log;
    bool timed_out = false;
};

// Locate qemu-system-arm: X32_QEMU env var, PATH, or common install dirs.
std::string find_qemu_system_arm();

// Display/monitor/network options for the emulated console.
struct QemuDisplayOptions {
    std::string vnc;     // e.g. "0.0.0.0:0"; empty = headless
    std::string monitor; // e.g. "tcp:127.0.0.1:4590,server,nowait"; empty = none
    std::string nic;     // e.g. "user,hostfwd=udp::10023-:10023"; empty = none
    bool trace = true;   // -d guest_errors,unimp
};

// Boot a raw ARM image on the i.MX25 machine under QEMU.
// boot_config, when non-empty, is loaded at 0x78000000 (the DCP bootloader
// hand-off area). extra_args are appended to the QEMU command line.
// timeout_seconds <= 0 runs without a timeout wrapper (interactive use).
QemuRunResult run_imx25(const std::string& qemu_path,
                        const std::vector<std::uint8_t>& image,
                        std::uint32_t load_addr,
                        const std::string& workdir,
                        int timeout_seconds = 20,
                        const std::vector<std::uint8_t>& boot_config = {},
                        const std::vector<std::string>& extra_args = {},
                        const QemuDisplayOptions& display = {});

} // namespace x32::emu
