#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace x32::model {

// The DCP bootloader normally hands the application a small configuration blob
// in IRAM at 0x78000000 before starting it:
//
//   ":CFG" <4 uppercase hex digits of CRC-16/XMODEM(payload)> ":" <payload>
//
// where payload is "KEY=VALUE:KEY=VALUE:...". The application validates the
// magic and CRC, then reads at least LCD, MDL and MAC.
std::vector<std::uint8_t> build_boot_config(const std::string& payload);
std::string default_x32_boot_config();

} // namespace x32::model
