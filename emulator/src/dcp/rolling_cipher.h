#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace x32::dcp {

// Rolling XTEA variant used by the DCP container (reversed in the teardown).
//
//   key16   = MD5(rev || member_path || SEED)
//   rounds  = 4, delta = 0x9E3779B9, sum walks from 4*delta down to 0
//   after each 64-bit pair: k[i] += byte_i(start_block)  (byte 0 = MSB)
//
class RollingCipher {
public:
    static constexpr std::uint32_t kDelta = 0x9E3779B9u;
    static constexpr int kRounds = 4;

    static std::array<std::uint8_t, 16> derive_key(const std::string& rev, const std::string& member_path);

    // buf.size() must be a multiple of 8 (a 512-byte aligned span).
    static void decrypt(std::span<std::uint8_t> buf, const std::array<std::uint8_t, 16>& key, std::uint32_t start_block);
    static void encrypt(std::span<std::uint8_t> buf, const std::array<std::uint8_t, 16>& key, std::uint32_t start_block);

private:
    static void advance(std::array<std::uint32_t, 4>& k, std::uint32_t step);
};

} // namespace x32::dcp
