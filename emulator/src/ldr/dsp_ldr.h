#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace x32::ldr {

// A DSP boot stream (ADI SPI slave boot .LDR / CrossCore loader output).
//
// Layout reversed from EE-177 ("SHARC SPI Slave Booting", Rev 3, applies to
// ADSP-2116x/2126x/2136x/2137x) and verified against the stock 4.13 images:
//   - 0x000: boot kernel, loaded directly by the boot ROM (0x600 bytes here)
//   - 0x600: initialization sections parsed by the kernel, each:
//       u32 tag, u32 count, u32 address, then count data words
//     Tag numbering inferred for the X32-era (2014) loader (EE-177 lists an
//     older VDSP 4.5 scheme; the observed unit sizes are width based):
//       0x01 ZERO16, 0x02 ZERO32      - no data, kernel fills zeros
//       0x04 INIT32                   - count x 4-byte words (data tables)
//       0x05 INIT48                   - count x 6-byte words (SHARC program)
//     Verified: opcode histogram of the 0x05 sections matches SHARC compute/
//     memory instruction classes; all direct-branch targets land inside the
//     loaded PM and DO-until loops nest correctly.
//     48-bit sections carry an even word count; FINAL_INIT ends the stream
//     and is followed by one (zero) 48-bit word.
struct Section {
    std::uint32_t offset = 0;
    std::uint32_t tag = 0;
    std::uint32_t count = 0;
    std::uint32_t address = 0;
    std::uint32_t data_offset = 0; // 0 when the section has no inline data
    std::uint32_t data_size = 0;   // bytes of inline data (padded)
};

struct BootStream {
    std::vector<std::uint8_t> raw;
    std::vector<Section> sections;
    std::uint32_t sections_start = 0;
    std::uint32_t parsed_end = 0;   // first byte not consumed
    std::string error;              // empty when the whole file parsed
    std::string tag_name(std::uint32_t tag);
    bool section_has_data(std::uint32_t tag) const;
    bool section_is_final(std::uint32_t tag) const;
};

// One loaded region of DSP memory, in normal-word address units.
//
// "count" always advances the address by the same number of units regardless
// of tag (verified: 903/908 consecutive section pairs in the mix image chain
// address = previous address + previous count).
struct MemorySegment {
    std::uint32_t address = 0;
    std::uint32_t count = 0;       // address units (words)
    std::uint8_t word_bytes = 0;   // data bytes per word (2/4/6/8); 0 = zeros
    std::uint32_t data_offset = 0; // offset of source bytes in BootStream::raw
    std::uint32_t data_size = 0;   // source bytes (0 for zero fills)
};

// Parse a DSP boot image (already decrypted from the update container).
bool parse_boot_stream(const std::vector<std::uint8_t>& image,
                       BootStream* out, std::string* error = nullptr);

// Build the memory map the boot kernel would leave behind: one segment per
// non-final section, with INIT48 segments decoded to 48-bit LE words.
bool build_memory_map(const BootStream& bs, std::vector<MemorySegment>* out,
                      std::string* error = nullptr);

// Decode one 48-bit instruction from its six on-disk bytes.
//
// The .LDR stores each instruction as three little-endian 16-bit words with
// the middle word's bytes swapped:  value = b[0] b[1] | b[3] b[2] | b[4] b[5]
// (bit 0 -> byte 0 ... bit 47 -> byte 5). Verified against the stock 4.13
// images: with this mapping all 127 direct-branch targets land inside the
// loaded PM and all 82 DO-until loops in the mix image are forward-only and
// properly nested.
std::uint64_t sharc_decode_instruction(const std::uint8_t* six_bytes);

// Classify a 48-bit SHARC instruction by its opcode class, using the
// ADSP-21160 Instruction Set Reference opcode map (Table 2-14).
// Returns a short name such as "T1 compute dreg<->mem".
std::string sharc_instruction_class(std::uint64_t inst);

// For direct jump/call instructions (Type 8): absolute target address
// computed as instruction_address + 24-bit signed relative offset.
// Returns false when the instruction is not a direct jump/call.
bool sharc_direct_target(std::uint64_t inst, std::uint32_t base,
                         std::uint32_t* target);

// For DO-until loops (Type 12a): iteration count (bits 23-16) and loop-end
// address (instruction_address + signed 16-bit offset in bits 15-0).
// Returns false when the instruction is not a Type 12a DO.
bool sharc_loop_info(std::uint64_t inst, std::uint32_t base,
                     std::uint32_t* count, std::uint32_t* end);

} // namespace x32::ldr
