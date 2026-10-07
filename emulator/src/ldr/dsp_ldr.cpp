#include "ldr/dsp_ldr.h"

#include <algorithm>
#include <cstring>

namespace x32::ldr {

namespace {

std::uint32_t rd32(const std::vector<std::uint8_t>& d, std::size_t off) {
    return static_cast<std::uint32_t>(d[off]) |
           (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

bool tag_is_zero(std::uint32_t tag) {
    switch (tag) {
    case 0x01: case 0x02: case 0x03: case 0x07: case 0x08: case 0x09:
    case 0x0A: case 0x0F: case 0x11: case 0x17: case 0x18: case 0x19:
    case 0x1A:
        return true;
    default:
        return false;
    }
}

bool tag_is_init(std::uint32_t tag) {
    switch (tag) {
    case 0x04: case 0x05: case 0x06: case 0x0B: case 0x0C: case 0x0D:
    case 0x0E: case 0x10: case 0x12: case 0x13: case 0x14: case 0x15:
    case 0x16:
        return true;
    default:
        return false;
    }
}

// Bytes of on-disk data per count unit, per tag. Verified against the stock
// 4.13 images for INIT_DM32 (6) and INIT_DM16 (4); other widths follow the
// same scheme (data assembled into 32/48/64-bit transfer words).
std::size_t unit_bytes(std::uint32_t tag) {
    switch (tag) {
    case 0x13: return 2;                          // INIT_PM8_EXT
    case 0x04: case 0x0B: case 0x14: return 4;    // DM16 / PM16 / PM16_EXT
    case 0x05: case 0x0C: case 0x15: return 6;    // DM32 / PM32 / PM32_EXT
    case 0x06: case 0x0D: return 6;               // DM40 / PM40
    case 0x0E: case 0x16: return 6;               // PM48 / PM48_EXT
    case 0x10: case 0x12: return 8;               // DM64 / PM64
    default: return 6;
    }
}

bool tag_valid(std::uint32_t tag) {
    return tag <= 0x1A;
}

} // namespace

std::string BootStream::tag_name(std::uint32_t tag) {
    // Names inferred for the X32-era loader; EE-177's older VDSP 4.5 names
    // are kept in parentheses for tags that were never observed here.
    switch (tag) {
    case 0x00: return "FINAL_INIT";
    case 0x01: return "ZERO16";
    case 0x02: return "ZERO32";
    case 0x04: return "INIT32(data)";
    case 0x05: return "INIT48(code)";
    case 0x03: return "ZERO48?(ee177 DM40)";
    case 0x06: return "INIT16?(ee177 DM40)";
    case 0x07: return "ZERO_PM16(ee177)";
    case 0x08: return "ZERO_PM32(ee177)";
    case 0x09: return "ZERO_PM40(ee177)";
    case 0x0A: return "ZERO_PM48(ee177)";
    case 0x0B: return "INIT_PM16(ee177)";
    case 0x0C: return "INIT_PM32(ee177)";
    case 0x0D: return "INIT_PM40(ee177)";
    case 0x0E: return "INIT_PM48(ee177)";
    case 0x0F: return "ZERO_DM64(ee177)";
    case 0x10: return "INIT_DM64(ee177)";
    case 0x11: return "ZERO_PM64(ee177)";
    case 0x12: return "INIT_PM64(ee177)";
    case 0x13: return "INIT_PM8_EXT(ee177)";
    case 0x14: return "INIT_PM16_EXT(ee177)";
    case 0x15: return "INIT_PM32_EXT(ee177)";
    case 0x16: return "INIT_PM48_EXT(ee177)";
    case 0x17: return "ZERO_PM8_EXT(ee177)";
    case 0x18: return "ZERO_PM16_EXT(ee177)";
    case 0x19: return "ZERO_PM32_EXT(ee177)";
    case 0x1A: return "ZERO_PM48_EXT(ee177)";
    default: return "UNKNOWN";
    }
}

bool BootStream::section_has_data(std::uint32_t tag) const {
    return tag_is_init(tag) || tag == 0;
}

bool BootStream::section_is_final(std::uint32_t tag) const {
    return tag == 0;
}

namespace {

std::int32_t sign_extend(std::uint64_t v, unsigned bits) {
    const std::uint64_t sign = 1ull << (bits - 1);
    return static_cast<std::int32_t>((v ^ sign) - sign);
}

} // namespace

std::uint64_t sharc_decode_instruction(const std::uint8_t* b) {
    // Plain little-endian 48-bit word. (An earlier bytes-2/3 swap was wrong:
    // with plain LE all Type 8 direct targets land in the loaded code and
    // DO-until decodes as DATA(39-24)/RELADDR(23-0) exactly per the PRM.)
    return static_cast<std::uint64_t>(b[0]) |
           (static_cast<std::uint64_t>(b[1]) << 8) |
           (static_cast<std::uint64_t>(b[2]) << 16) |
           (static_cast<std::uint64_t>(b[3]) << 24) |
           (static_cast<std::uint64_t>(b[4]) << 32) |
           (static_cast<std::uint64_t>(b[5]) << 40);
}

std::string sharc_instruction_class(std::uint64_t inst) {
    const unsigned top3 = static_cast<unsigned>((inst >> 45) & 7);
    const unsigned sub5 = static_cast<unsigned>((inst >> 40) & 0x1F);

    switch (top3) {
    case 1: return "T1 compute dreg<->mem";
    case 2: return "T3 compute ureg<->mem/modify";
    case 3: return (inst >> 44) & 1 ? "T5 compute ureg<->ureg"
                                    : "T4 compute dreg<->mem/damod";
    case 4: return (inst >> 44) & 1 ? "T16 immediate -> DM/PM"
                                    : "T6a immediate shift";
    case 5: return "T15 ureg<->mem indirect";
    case 6: return "T10a indirect jmp/compute";
    case 7: return "T10b indirect jmp/compute rel";
    case 0: break;
    default: return "unknown";
    }
    switch (sub5) {
    case 0x00: return (inst >> 39) & 1 ? "T22 idle" : "T21 nop";
    case 0x01: return "T2 compute";
    case 0x02: return "T6b immediate shift";
    case 0x04: return "T7 modify";
    case 0x06:
    case 0x07: return "T8 direct jmp/call";
    case 0x08: return "T9a indirect jmp/compute";
    case 0x09: return "T9b indirect jmp/compute rel";
    case 0x0A: return "T11a return/interrupt";
    case 0x0B: return "T11b return/interrupt";
    case 0x0C: return "T12a do-until";
    case 0x0D: return "T12b do-until (ureg)";
    case 0x0E: return "T13 do-until terminate";
    case 0x0F: return "T17 immediate -> ureg";
    case 0x14: return "T18 sreg bit-manip";
    case 0x16: return "T19 ireg modify/bitrev";
    case 0x17: return "T20 stack/flush";
    case 0x18: return "T25 rframe/cjump";
    default: break;
    }
    if (sub5 >= 0x10 && sub5 <= 0x13) return "T14 ureg<->DM direct";
    return "unassigned";
}

bool sharc_direct_target(std::uint64_t inst, std::uint32_t base,
                         std::uint32_t* target) {
    const unsigned top3 = static_cast<unsigned>((inst >> 45) & 7);
    const unsigned sub5 = static_cast<unsigned>((inst >> 40) & 0x1F);
    if (top3 == 0 && (sub5 == 0x06 || sub5 == 0x07)) {
        if (sub5 == 0x06) { // direct: absolute 24-bit address
            *target = static_cast<std::uint32_t>(inst & 0xFFFFFF);
        } else {            // PC-relative
            const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
            *target = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(base) + rel);
        }
        return true;
    }
    return false;
}

bool sharc_loop_info(std::uint64_t inst, std::uint32_t base,
                     std::uint32_t* count, std::uint32_t* end) {
    const unsigned top3 = static_cast<unsigned>((inst >> 45) & 7);
    const unsigned sub5 = static_cast<unsigned>((inst >> 40) & 0x1F);
    if (top3 == 0 && sub5 == 0x0C) {
        const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
        *count = static_cast<std::uint32_t>((inst >> 24) & 0xFFFF);
        *end = static_cast<std::uint32_t>(
            static_cast<std::int64_t>(base) + rel);
        return true;
    }
    return false;
}

bool parse_boot_stream(const std::vector<std::uint8_t>& image, BootStream* out,
                       std::string* error) {
    if (image.size() < 0x60C) {
        if (error) *error = "image too small";
        return false;
    }

    out->raw = image;
    // The boot kernel is 0x600 bytes for these parts; the sections follow.
    std::size_t pos = 0x600;
    out->sections_start = static_cast<std::uint32_t>(pos);
    const std::size_t n = image.size();

    while (pos + 12 <= n) {
        Section s;
        s.offset = static_cast<std::uint32_t>(pos);
        s.tag = rd32(image, pos);
        s.count = rd32(image, pos + 4);
        s.address = rd32(image, pos + 8);
        if (!tag_valid(s.tag)) break;

        pos += 12;
        if (tag_is_init(s.tag)) {
            const std::size_t unit = unit_bytes(s.tag);
            std::size_t bytes = static_cast<std::size_t>(s.count) * unit;
            // 48-bit-word sections always carry an even number of words.
            if (unit == 6) {
                bytes = (bytes + 11) / 12 * 12;
            }
            if (pos + bytes > n) {
                s.data_offset = static_cast<std::uint32_t>(pos);
                s.data_size = static_cast<std::uint32_t>(n - pos);
                out->sections.push_back(s);
                pos = n;
                break;
            }
            s.data_offset = static_cast<std::uint32_t>(pos);
            s.data_size = static_cast<std::uint32_t>(bytes);
            pos += bytes;
        } else if (s.tag == 0) {
            s.data_offset = static_cast<std::uint32_t>(pos);
            s.data_size = 6;
            pos += 6;
            while ((pos % 4) && pos < n) ++pos;
            out->sections.push_back(s);
            break; // final init stops the section stream
        }
        out->sections.push_back(s);

        // 4-byte alignment (data words are 6 bytes).
        while ((pos % 4) && pos < n) ++pos;
    }

    out->parsed_end = static_cast<std::uint32_t>(pos);
    if (error) error->clear();
    return true;
}

bool build_memory_map(const BootStream& bs, std::vector<MemorySegment>* out,
                      std::string* error) {
    out->clear();
    // The 0x600-byte boot kernel is 256 48-bit instructions resident at
    // 0x90000-0x900FF, immediately below the user program at 0x90100; the
    // firmware calls helper routines inside it (e.g. the FX reset handler
    // calls 0x900EF), so load it as program memory.
    // FINAL_INIT: its payload is 256 48-bit words (0x600 bytes, previously
    // mistaken for a "trailing block") that overwrite the kernel area at
    // 0x90000-0x900FF with the user IVT/startup stubs at the end of boot.
    for (const auto& s : bs.sections) {
        if (s.tag == 0 && s.data_offset + 0x600 <= bs.raw.size()) {
            MemorySegment f;
            f.address = 0x90000;
            f.count = 0x100;
            f.word_bytes = 6;
            f.data_offset = s.data_offset;
            f.data_size = 0x600;
            out->push_back(f);
        }
    }
    for (const auto& s : bs.sections) {
        if (s.tag == 0) continue; // handled above
        MemorySegment seg;
        seg.address = s.address;
        seg.count = s.count;
        if (tag_is_init(s.tag)) {
            const std::size_t unit = unit_bytes(s.tag);
            seg.word_bytes = static_cast<std::uint8_t>(unit);
            seg.data_offset = s.data_offset;
            seg.data_size = static_cast<std::uint32_t>(
                std::min<std::size_t>(s.count, s.data_size / unit) * unit);
        } else if (tag_is_zero(s.tag)) {
            // ZERO tags: width decides the write granularity, not the range.
            switch (s.tag) {
            case 0x01: case 0x07: case 0x17: seg.word_bytes = 2; break;
            case 0x02: case 0x08: case 0x18: seg.word_bytes = 4; break;
            case 0x0F: case 0x11: seg.word_bytes = 8; break;
            default: seg.word_bytes = 6; break;
            }
        } else {
            continue; // unknown tag: nothing to load
        }
        out->push_back(seg);
    }
    if (error) error->clear();
    return true;
}

} // namespace x32::ldr
