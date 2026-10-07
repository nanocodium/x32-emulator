#include "dcp/container.h"
#include "dcp/rolling_cipher.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace x32::dcp {

namespace {

constexpr std::size_t kHeaderSize = 128;
constexpr std::size_t kEntrySize = 128;
constexpr std::size_t kBlockSize = 512;
constexpr char kMd5String[] = "DCP bootloader";
constexpr char kSeed[] = " - designed by Thomas Zint - ";

inline std::uint32_t read_u32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}


} // namespace

bool Container::load(const std::string& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    f.seekg(0, std::ios::end);
    const std::streamoff len = f.tellg();
    f.seekg(0, std::ios::beg);
    if (len < static_cast<std::streamoff>(kHeaderSize)) {
        if (error) *error = "file too small";
        return false;
    }
    blob_.resize(static_cast<std::size_t>(len));
    f.read(reinterpret_cast<char*>(blob_.data()), len);
    if (!f) {
        if (error) *error = "read error";
        return false;
    }

    rev_.assign(reinterpret_cast<const char*>(blob_.data()), ::strnlen(reinterpret_cast<const char*>(blob_.data()), 88));
    const std::uint32_t nfiles = read_u32(blob_.data() + 88);
    packsize_ = read_u32(blob_.data() + 92);
    std::memcpy(img_md5_.data(), blob_.data() + 96, 16);
    std::memcpy(dir_md5_.data(), blob_.data() + 112, 16);

    if (nfiles > 4096) {
        if (error) *error = "implausible member count";
        return false;
    }
    members_.clear();
    for (std::uint32_t i = 0; i < nfiles; ++i) {
        const std::size_t off = kHeaderSize + i * kEntrySize;
        if (off + kEntrySize > blob_.size()) {
            if (error) *error = "member table runs past end of file";
            return false;
        }
        Member m;
        m.index = i;
        m.entry_offset = off;
        m.path.assign(reinterpret_cast<const char*>(blob_.data() + off),
                      ::strnlen(reinterpret_cast<const char*>(blob_.data() + off), 88));
        m.block = read_u32(blob_.data() + off + 88);
        m.size = read_u32(blob_.data() + off + 92);
        std::memcpy(m.md5_first512.data(), blob_.data() + off + 96, 16);
        std::memcpy(m.md5_full.data(), blob_.data() + off + 112, 16);
        const std::uint64_t end = static_cast<std::uint64_t>(m.block) * kBlockSize + m.size;
        if (end > blob_.size()) {
            if (error) *error = "member " + m.path + " runs past end of file";
            return false;
        }
        members_.push_back(std::move(m));
    }
    return true;
}

bool Container::save(const std::string& path, std::string* error) const {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    f.write(reinterpret_cast<const char*>(blob_.data()), static_cast<std::streamsize>(blob_.size()));
    if (!f) {
        if (error) *error = "write error";
        return false;
    }
    return true;
}

bool Container::verify_header(std::string* error) const {
    const std::size_t dir_size = kHeaderSize + members_.size() * kEntrySize;
    const std::size_t dir_padded = (dir_size + kBlockSize - 1) / kBlockSize * kBlockSize;
    if (dir_padded > blob_.size()) {
        if (error) *error = "directory larger than image";
        return false;
    }
    std::vector<std::uint8_t> d(blob_.begin(), blob_.begin() + static_cast<std::ptrdiff_t>(dir_padded));
    std::memset(d.data() + 96, 0, 16);
    auto placeholder = Md5::hash(kMd5String, sizeof(kMd5String) - 1);
    std::memcpy(d.data() + 112, placeholder.data(), 16);
    const auto calc_dir = Md5::hash(d.data(), d.size());
    if (calc_dir != dir_md5_) {
        if (error) *error = "directory MD5 mismatch";
        return false;
    }
    auto body = blob_;
    std::memset(body.data() + 96, 0, 16);
    Md5 m;
    m.update(kSeed, sizeof(kSeed) - 1);
    m.update(body.data(), body.size());
    const auto calc_img = m.finish();
    if (calc_img != img_md5_) {
        if (error) *error = "image MD5 mismatch";
        return false;
    }
    return true;
}

std::vector<std::uint8_t> Container::decrypt_member(const Member& m) const {
    const std::size_t span = (m.size + kBlockSize - 1) / kBlockSize * kBlockSize;
    std::vector<std::uint8_t> buf(span);
    std::memcpy(buf.data(), blob_.data() + static_cast<std::size_t>(m.block) * kBlockSize, span);
    const auto key = RollingCipher::derive_key(rev_, m.path);
    RollingCipher::decrypt(buf, key, m.block);
    buf.resize(m.size);
    return buf;
}

void Container::encrypt_member(Member& m, const std::vector<std::uint8_t>& plaintext) {
    if (plaintext.size() != m.size) {
        throw std::runtime_error("encrypt_member: size change not supported");
    }
    const std::size_t span = (m.size + kBlockSize - 1) / kBlockSize * kBlockSize;
    std::vector<std::uint8_t> buf(span, 0);
    std::memcpy(buf.data(), plaintext.data(), plaintext.size());
    const auto key = RollingCipher::derive_key(rev_, m.path);
    RollingCipher::encrypt(buf, key, m.block);
    std::memcpy(blob_.data() + static_cast<std::size_t>(m.block) * kBlockSize, buf.data(), span);
    std::vector<std::uint8_t> first(512, 0);
    std::memcpy(first.data(), plaintext.data(), std::min<std::size_t>(512, plaintext.size()));
    m.md5_first512 = Md5::hash(first.data(), first.size());
    m.md5_full = Md5::hash(plaintext.data(), plaintext.size());
    std::memcpy(blob_.data() + m.entry_offset + 96, m.md5_first512.data(), 16);
    std::memcpy(blob_.data() + m.entry_offset + 112, m.md5_full.data(), 16);
}

void Container::reseal() {
    const std::size_t dir_size = kHeaderSize + members_.size() * kEntrySize;
    const std::size_t dir_padded = (dir_size + kBlockSize - 1) / kBlockSize * kBlockSize;
    std::vector<std::uint8_t> d(blob_.begin(), blob_.begin() + static_cast<std::ptrdiff_t>(dir_padded));
    std::memset(d.data() + 96, 0, 16);
    const auto placeholder = Md5::hash(kMd5String, sizeof(kMd5String) - 1);
    std::memcpy(d.data() + 112, placeholder.data(), 16);
    const auto dir_md5 = Md5::hash(d.data(), d.size());
    std::memcpy(blob_.data() + 112, dir_md5.data(), 16);
    dir_md5_ = dir_md5;
    auto body = blob_;
    std::memset(body.data() + 96, 0, 16);
    Md5 m;
    m.update(kSeed, sizeof(kSeed) - 1);
    m.update(body.data(), body.size());
    const auto img_md5 = m.finish();
    std::memcpy(blob_.data() + 96, img_md5.data(), 16);
    img_md5_ = img_md5;
}

bool Container::verify_members(std::vector<std::string>* failures) const {
    bool ok = true;
    for (const auto& m : members_) {
        const auto pt = decrypt_member(m);
        std::array<std::uint8_t, 512> first{};
        const std::size_t first_len = std::min<std::size_t>(512, pt.size());
        std::memcpy(first.data(), pt.data(), first_len);
        const auto full = Md5::hash(pt.data(), pt.size());
        const auto fa = Md5::hash(first.data(), first.size());
        if (full != m.md5_full || fa != m.md5_first512) {
            ok = false;
            if (failures) failures->push_back(m.path);
        }
    }
    return ok;
}

bool Container::extract(const std::string& outdir, std::vector<std::string>* report) const {
    std::error_code ec;
    bool ok = true;
    for (const auto& m : members_) {
        const auto pt = decrypt_member(m);
        std::array<std::uint8_t, 512> first{};
        std::memcpy(first.data(), pt.data(), std::min<std::size_t>(512, pt.size()));
        const bool good = Md5::hash(pt.data(), pt.size()) == m.md5_full && Md5::hash(first.data(), first.size()) == m.md5_first512;
        if (!good) ok = false;
        if (report) report->push_back((good ? "OK  " : "BAD ") + m.path);
        const std::filesystem::path dst = std::filesystem::path(outdir) / std::filesystem::path(m.path);
        std::filesystem::create_directories(dst.parent_path(), ec);
        std::ofstream f(dst, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(pt.data()), static_cast<std::streamsize>(pt.size()));
    }
    return ok;
}

} // namespace x32::dcp
