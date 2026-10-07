#include "model/boot_config.h"

#include <cstdio>

namespace x32::model {

namespace {

std::uint16_t crc16_xmodem(const std::uint8_t* data, std::size_t len)
{
    std::uint16_t crc = 0;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= static_cast<std::uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000) ? static_cast<std::uint16_t>((crc << 1) ^ 0x1021)
                                 : static_cast<std::uint16_t>(crc << 1);
        }
    }
    return crc;
}

} // namespace

std::vector<std::uint8_t> build_boot_config(const std::string& payload)
{
    char crc[8];
    std::snprintf(crc, sizeof(crc), "%04X",
                  crc16_xmodem(reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size()));
    std::string blob = std::string(":CFG") + crc + ":" + payload;
    return std::vector<std::uint8_t>(blob.begin(), blob.end());
}

std::string default_x32_boot_config()
{
    // LCD value fields are comma separated (width,height,...); MDL selects the
    // console model; MAC is six comma separated hex bytes.
    return "LCD=800,480,0,80:MDL=X32:MAC=00,11,22,33,44,55";
}

} // namespace x32::model
