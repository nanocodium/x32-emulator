#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace x32::emu {

// Wrap a raw ARM image into a minimal ELF32 executable so that QEMU's generic
// ARM loader will place it at load_addr and start the CPU at the entry point.
// An optional second segment (bootloader handoff data, e.g. the config block at
// 0x78000000) is loaded at extra_addr.
std::vector<std::uint8_t> make_elf32_arm(const std::vector<std::uint8_t>& image,
                                         std::uint32_t load_addr,
                                         std::uint32_t entry_addr,
                                         std::uint32_t extra_addr = 0,
                                         const std::vector<std::uint8_t>& extra = {});

bool write_file(const std::string& path, const std::vector<std::uint8_t>& data);

} // namespace x32::emu
