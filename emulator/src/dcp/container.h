#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dcp/md5.h"

namespace x32::dcp {

struct Member {
    std::size_t index = 0;
    std::string path;
    std::uint32_t block = 0;
    std::uint32_t size = 0;
    std::array<std::uint8_t, 16> md5_first512{};
    std::array<std::uint8_t, 16> md5_full{};
    std::size_t entry_offset = 0;
};

class Container {
public:
    bool load(const std::string& path, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;

    const std::string& revision() const { return rev_; }
    std::uint32_t packsize_blocks() const { return packsize_; }
    std::uint32_t total_blocks() const { return static_cast<std::uint32_t>(blob_.size() / 512); }
    const std::vector<Member>& members() const { return members_; }
    const std::array<std::uint8_t, 16>& image_md5() const { return img_md5_; }
    const std::array<std::uint8_t, 16>& directory_md5() const { return dir_md5_; }

    bool verify_header(std::string* error = nullptr) const;
    bool verify_members(std::vector<std::string>* failures = nullptr) const;

    std::vector<std::uint8_t> decrypt_member(const Member& m) const;
    void encrypt_member(Member& m, const std::vector<std::uint8_t>& plaintext);
    void reseal();

    bool extract(const std::string& outdir, std::vector<std::string>* report = nullptr) const;

    const std::vector<std::uint8_t>& raw() const { return blob_; }

private:
    std::vector<std::uint8_t> blob_;
    std::string rev_;
    std::uint32_t packsize_ = 0;
    std::array<std::uint8_t, 16> img_md5_{};
    std::array<std::uint8_t, 16> dir_md5_{};
    std::vector<Member> members_;
};

} // namespace x32::dcp
