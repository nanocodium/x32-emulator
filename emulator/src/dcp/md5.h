#pragma once
#include <cstddef>
#include <cstdint>
#include <array>
#include <string>

namespace x32::dcp {

// RFC 1321 MD5, self-contained.
class Md5 {
public:
    Md5() { reset(); }
    void reset();
    void update(const void* data, std::size_t len);
    std::array<std::uint8_t, 16> finish();

    static std::array<std::uint8_t, 16> hash(const void* data, std::size_t len);
    static std::array<std::uint8_t, 16> hash(const std::string& s);
    static std::string hex(const std::array<std::uint8_t, 16>& d);

private:
    void process_block(const std::uint8_t* p);
    std::uint32_t state_[4];
    std::uint64_t bit_count_;
    std::uint8_t buffer_[64];
    std::size_t buffer_len_;
};

} // namespace x32::dcp
