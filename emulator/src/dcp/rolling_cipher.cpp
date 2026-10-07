#include "dcp/rolling_cipher.h"
#include "dcp/md5.h"

#include <cstring>

namespace x32::dcp {

namespace {

constexpr char kSeed[] = " - designed by Thomas Zint - ";

inline std::uint32_t load32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void store32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xff);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xff);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xff);
}

inline std::uint32_t f(std::uint32_t x) { return ((x << 4) ^ (x >> 5)) + x; }

} // namespace

std::array<std::uint8_t, 16> RollingCipher::derive_key(const std::string& rev, const std::string& member_path) {
    Md5 m;
    m.update(rev.data(), rev.size());
    m.update(member_path.data(), member_path.size());
    m.update(kSeed, sizeof(kSeed) - 1);
    return m.finish();
}

void RollingCipher::advance(std::array<std::uint32_t, 4>& k, std::uint32_t step) {
    k[0] += (step >> 24) & 0xff;
    k[1] += (step >> 16) & 0xff;
    k[2] += (step >> 8) & 0xff;
    k[3] += step & 0xff;
}

void RollingCipher::decrypt(std::span<std::uint8_t> buf, const std::array<std::uint8_t, 16>& key, std::uint32_t start_block) {
    std::array<std::uint32_t, 4> k = {load32(key.data()), load32(key.data() + 4), load32(key.data() + 8), load32(key.data() + 12)};
    for (std::size_t off = 0; off + 8 <= buf.size(); off += 8) {
        std::uint32_t v0 = load32(buf.data() + off);
        std::uint32_t v1 = load32(buf.data() + off + 4);
        std::uint32_t sum = kDelta * kRounds;
        for (int i = 0; i < kRounds; ++i) {
            v1 -= f(v0) ^ (sum + k[(sum >> 11) & 3]);
            sum -= kDelta;
            v0 -= f(v1) ^ (sum + k[sum & 3]);
        }
        store32(buf.data() + off, v0);
        store32(buf.data() + off + 4, v1);
        advance(k, start_block);
    }
}

void RollingCipher::encrypt(std::span<std::uint8_t> buf, const std::array<std::uint8_t, 16>& key, std::uint32_t start_block) {
    std::array<std::uint32_t, 4> k = {load32(key.data()), load32(key.data() + 4), load32(key.data() + 8), load32(key.data() + 12)};
    for (std::size_t off = 0; off + 8 <= buf.size(); off += 8) {
        std::uint32_t v0 = load32(buf.data() + off);
        std::uint32_t v1 = load32(buf.data() + off + 4);
        std::uint32_t sum = 0;
        for (int i = 0; i < kRounds; ++i) {
            v0 += f(v1) ^ (sum + k[sum & 3]);
            sum += kDelta;
            v1 += f(v0) ^ (sum + k[(sum >> 11) & 3]);
        }
        store32(buf.data() + off, v0);
        store32(buf.data() + off + 4, v1);
        advance(k, start_block);
    }
}

} // namespace x32::dcp
