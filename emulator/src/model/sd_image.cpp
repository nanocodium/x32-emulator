#include "model/sd_image.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

#include "dcp/md5.h"
#include "dcp/rolling_cipher.h"

namespace x32::model {

namespace {

constexpr std::size_t kSector = 512;
// Partition 2 starts at LBA (2048 + 8192 + 2048) = 12288 -> 0x600000.
constexpr std::size_t kPartition2Offset = (2048u + 8192u + 2048u) * kSector;
constexpr std::size_t kImageSize = 128ull * 1024 * 1024;

struct Partition {
    std::uint8_t type;
    std::uint32_t start_lba;
    std::uint32_t sectors;
};

const Partition kPartitions[4] = {
    { 0x0B, 2048u, 8192u },
    { 0x0B, 2048u + 8192u + 2048u, 147456u },
    { 0x0B, 2048u + 8192u + 2048u + 147456u + 2048u, 81920u },
    { 0x0B, 2048u + 8192u + 2048u + 147456u + 2048u + 81920u + 2048u, 8192u },
};

void put_le32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xff);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xff);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xff);
}

bool has_prefix(const std::string& s, const char* prefix) {
    return s.rfind(prefix, 0) == 0;
}

bool is_corefs_member(const std::string& path) {
    return has_prefix(path, "binary/") || has_prefix(path, "libs/") ||
           has_prefix(path, "logo/") || has_prefix(path, "prefs/") ||
           has_prefix(path, "styles/");
}

} // namespace

bool build_sd_image(const x32::dcp::Container& container,
                    const std::string& out_path,
                    const std::string& label,
                    std::string* error) {
    auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };

    std::vector<const x32::dcp::Member*> files;
    for (const auto& m : container.members()) {
        if (is_corefs_member(m.path)) files.push_back(&m);
    }
    if (files.empty()) return fail("no corefs members in container");
    std::sort(files.begin(), files.end(),
              [](const x32::dcp::Member* a, const x32::dcp::Member* b) {
                  return a->path < b->path;
              });

    const std::size_t n = files.size();
    if (n > 9999) return fail("too many entries for corefs");

    const std::size_t dir_sectors = 1 + (n > 3 ? (n - 3 + 3) / 4 : 0);
    const std::uint32_t data_start = static_cast<std::uint32_t>(dir_sectors);

    std::vector<std::vector<std::uint8_t>> entries(
        n, std::vector<std::uint8_t>(128, 0));
    std::vector<std::uint8_t> data;

    for (std::size_t i = 0; i < n; ++i) {
        const auto& m = *files[i];
        if (m.path.size() >= 0x58) return fail("corefs name too long: " + m.path);

        std::vector<std::uint8_t> blob = container.decrypt_member(m);
        if (blob.size() != m.size) {
            return fail("member size mismatch: " + m.path);
        }
        const std::size_t raw_size = blob.size();
        std::size_t padded = (raw_size + kSector - 1) / kSector * kSector;
        if (padded == 0) padded = kSector;
        blob.resize(padded, 0);

        const std::uint32_t start =
            data_start + static_cast<std::uint32_t>(data.size() / kSector);
        const auto digest = x32::dcp::Md5::hash(blob.data(), kSector);

        std::memcpy(entries[i].data(), m.path.data(), m.path.size());
        put_le32(entries[i].data() + 0x58, start);
        put_le32(entries[i].data() + 0x5C, static_cast<std::uint32_t>(raw_size));
        std::memcpy(entries[i].data() + 0x60, digest.data(), 16);

        const auto key = x32::dcp::RollingCipher::derive_key(label, m.path);
        x32::dcp::RollingCipher::encrypt(blob, key, start);
        data.insert(data.end(), blob.begin(), blob.end());
    }

    const std::uint32_t total_sectors = std::max<std::uint32_t>(
        2, data_start + static_cast<std::uint32_t>(data.size() / kSector));

    std::vector<std::vector<std::uint8_t>> dirs;
    {
        std::vector<std::uint8_t> sec(kSector, 0);
        if (label.size() >= 0x58) {
            return fail("corefs volume label exceeds 87 bytes");
        }
        std::memcpy(sec.data(), label.data(), label.size());
        put_le32(sec.data() + 0x58, static_cast<std::uint32_t>(n));
        put_le32(sec.data() + 0x5C, total_sectors);
        for (std::size_t i = 0; i < std::min<std::size_t>(n, 3); ++i) {
            std::memcpy(sec.data() + 0x80 + i * 128, entries[i].data(), 128);
        }
        dirs.push_back(std::move(sec));

        std::size_t idx = 3;
        while (idx < n) {
            std::vector<std::uint8_t> s(kSector, 0);
            for (std::size_t i = 0; i < 4 && idx + i < n; ++i) {
                std::memcpy(s.data() + i * 128, entries[idx + i].data(), 128);
            }
            dirs.push_back(std::move(s));
            idx += 4;
        }
    }

    {
        const auto dev_magic = x32::dcp::Md5::hash(std::string("DCP bootloader"));
        x32::dcp::Md5 h;
        for (std::size_t i = 0; i < dirs.size(); ++i) {
            if (i == 0) {
                std::vector<std::uint8_t> tmp = dirs[0];
                std::memcpy(tmp.data() + 0x70, dev_magic.data(), 16);
                h.update(tmp.data(), tmp.size());
            } else {
                h.update(dirs[i].data(), dirs[i].size());
            }
        }
        const auto dir_hash = h.finish();
        std::memcpy(dirs[0].data() + 0x70, dir_hash.data(), 16);
    }

    std::vector<std::uint8_t> img(kImageSize, 0);
    img[510] = 0x55;
    img[511] = 0xAA;
    for (int i = 0; i < 4; ++i) {
        std::uint8_t* e = img.data() + 0x1BE + i * 16;
        e[0] = 0x00;
        e[4] = kPartitions[i].type;
        put_le32(e + 8, kPartitions[i].start_lba);
        put_le32(e + 12, kPartitions[i].sectors);
    }

    const std::size_t p2_bytes = static_cast<std::size_t>(kPartitions[1].sectors) * kSector;
    if (dirs.size() * kSector + data.size() > p2_bytes ||
        kPartition2Offset + dirs.size() * kSector + data.size() > img.size()) {
        return fail("corefs payload exceeds partition 2 capacity");
    }
    std::size_t off = kPartition2Offset;
    for (const auto& s : dirs) {
        std::memcpy(img.data() + off, s.data(), s.size());
        off += s.size();
    }
    std::memcpy(img.data() + off, data.data(), data.size());

    std::ofstream f(out_path, std::ios::binary);
    if (!f) return fail("cannot open output: " + out_path);
    f.write(reinterpret_cast<const char*>(img.data()),
            static_cast<std::streamsize>(img.size()));
    if (!f) return fail("write failed: " + out_path);

    if (error) {
        error->clear();
    }
    return true;
}

} // namespace x32::model
