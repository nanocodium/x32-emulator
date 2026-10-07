#include "emu/elf32.h"

#include <cstring>
#include <fstream>

namespace x32::emu {

namespace {

void put16(std::vector<std::uint8_t>& v, std::size_t off, std::uint16_t x) {
    v[off] = static_cast<std::uint8_t>(x & 0xff);
    v[off + 1] = static_cast<std::uint8_t>((x >> 8) & 0xff);
}
void put32(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t x) {
    v[off] = static_cast<std::uint8_t>(x & 0xff);
    v[off + 1] = static_cast<std::uint8_t>((x >> 8) & 0xff);
    v[off + 2] = static_cast<std::uint8_t>((x >> 16) & 0xff);
    v[off + 3] = static_cast<std::uint8_t>((x >> 24) & 0xff);
}

} // namespace

std::vector<std::uint8_t> make_elf32_arm(const std::vector<std::uint8_t>& image,
                                         std::uint32_t load_addr,
                                         std::uint32_t entry_addr,
                                         std::uint32_t extra_addr,
                                         const std::vector<std::uint8_t>& extra) {
    constexpr std::size_t kEhdr = 52;
    constexpr std::size_t kPhdr = 32;
    constexpr std::size_t kDataOff = 0x1000;
    const bool has_extra = extra_addr != 0 && !extra.empty();
    const std::size_t extra_off = (kDataOff + image.size() + 0xfff) & ~static_cast<std::size_t>(0xfff);

    std::vector<std::uint8_t> elf(has_extra ? extra_off + extra.size() : kDataOff + image.size(), 0);
    elf[0] = 0x7f;
    elf[1] = 'E';
    elf[2] = 'L';
    elf[3] = 'F';
    elf[4] = 1; // ELFCLASS32
    elf[5] = 1; // ELFDATA2LSB
    elf[6] = 1; // EV_CURRENT
    // e_ident padding already zero
    put16(elf, 16, 2);         // e_type = ET_EXEC
    put16(elf, 18, 40);        // e_machine = EM_ARM
    put32(elf, 20, 1);         // e_version
    put32(elf, 24, entry_addr); // e_entry
    put32(elf, 28, kEhdr);     // e_phoff
    put32(elf, 32, 0);         // e_shoff
    put32(elf, 36, 0);         // e_flags
    put16(elf, 40, kEhdr);     // e_ehsize
    put16(elf, 42, kPhdr);     // e_phentsize
    put16(elf, 44, has_extra ? 2 : 1); // e_phnum
    put16(elf, 46, 0);         // e_shentsize
    put16(elf, 48, 0);         // e_shnum
    put16(elf, 50, 0);         // e_shstrndx

    const std::size_t p = kEhdr;
    put32(elf, p + 0, 1);                  // PT_LOAD
    put32(elf, p + 4, kDataOff);           // p_offset
    put32(elf, p + 8, load_addr);          // p_vaddr
    put32(elf, p + 12, load_addr);         // p_paddr
    put32(elf, p + 16, static_cast<std::uint32_t>(image.size())); // p_filesz
    put32(elf, p + 20, static_cast<std::uint32_t>(image.size())); // p_memsz
    put32(elf, p + 24, 7);                 // p_flags = RWX
    put32(elf, p + 28, 0x1000);            // p_align

    if (has_extra) {
        const std::size_t q = kEhdr + kPhdr;
        put32(elf, q + 0, 1);              // PT_LOAD
        put32(elf, q + 4, static_cast<std::uint32_t>(extra_off));
        put32(elf, q + 8, extra_addr);
        put32(elf, q + 12, extra_addr);
        put32(elf, q + 16, static_cast<std::uint32_t>(extra.size()));
        put32(elf, q + 20, static_cast<std::uint32_t>(extra.size()));
        put32(elf, q + 24, 6);             // p_flags = RW
        put32(elf, q + 28, 0x1000);
        std::memcpy(elf.data() + extra_off, extra.data(), extra.size());
    }

    std::memcpy(elf.data() + kDataOff, image.data(), image.size());
    return elf;
}

bool write_file(const std::string& path, const std::vector<std::uint8_t>& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(f);
}

} // namespace x32::emu
