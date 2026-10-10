#include "dsp/sharc_core.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "ldr/dsp_ldr.h"

namespace x32::dsp {

namespace {

std::int32_t sign_extend(std::uint64_t v, unsigned bits) {
    const std::uint64_t sign = 1ull << (bits - 1);
    return static_cast<std::int32_t>((v ^ sign) - sign);
}

// UREG codes: high nibble selects the group, low nibble the index
// (Table 2-11, PE X / SISD interpretation).
const char* const kSpecialUreg[16] = {
    "FADDR", "DADDR", "???", "PC", "PCSTK", "PCSTKP", "LADDR",
    "CURLCNTR", "LCNTR", "EMUCLK", "EMUCLK2", "PX", "PX1", "PX2",
    "TPERIOD", "TCOUNT"};

const char* const kSystemUreg[16] = {
    "USTAT1", "USTAT2", "MODE1", "MMASK", "MODE2", "FLAGS", "ASTATx",
    "ASTATy", "STKYx", "STKYy", "IRPTL", "IMASK", "IMASKP", "LRPTL",
    "USTAT3", "USTAT4"};

} // namespace

void SharcCore::reset() {
    pm.assign(kMemWords, 0);
    dm.assign(kMemWords, 0);
    is_code.assign(kMemWords, false);
    for (auto& v : r) v = 0;
    for (auto& v : s) v = 0;
    for (auto& v : ireg) v = 0;
    for (auto& v : mreg) v = 0;
    for (auto& v : lreg) v = 0;
    for (auto& v : breg) v = 0;
    for (auto& v : ustat) v = 0;
    for (auto& v : alt_r) v = 0;
    for (auto& v : alt_i) v = 0;
    for (auto& v : alt_m) v = 0;
    for (auto& v : alt_l) v = 0;
    for (auto& v : alt_b) v = 0;
    px = 0;
    astaty = stkyy = 0;
    msf = 0;
    msb = 0;
    ram.assign(4 * kBlockBytes, 0);
    mode1 = mode2 = astat = 0;
    pc = 0;
    pcstack.clear();
    loops.clear();
    delay_stack.clear();
    status_stack.clear();
    delay_slots = 0;
    flush_step = 0;
    imdw = 0;
    for (auto& v : astat_ring) v = 0;
    idle = false;
    steps = 0;
    unsupported = 0;
    for (auto& sp : sport_dma)
        for (auto& d : sp) d = SportDma{};
    frames = 0;
    sport_irqs = 0;
    spi_rx.clear();
    spi_tx.clear();
    spi_tx_full = false;
    spi_txshift = 0;
    spi_words = 0;
}

bool SharcCore::load(const std::vector<x32::ldr::MemorySegment>& segs,
                     const std::vector<std::uint8_t>& raw,
                     std::string* error) {
    reset();
    for (const auto& seg : segs) {
        if (seg.address + seg.count > kMemWords) {
            if (error) *error = "segment outside memory";
            return false;
        }
        if (seg.word_bytes == 6 && seg.data_size) {
            for (std::uint32_t i = 0; i < seg.count; ++i) {
                const std::uint32_t a = seg.address + i;
                is_code[a] = true;
                const std::uint64_t w = x32::ldr::sharc_decode_instruction(
                    raw.data() + seg.data_offset + i * 6);
                if (in_ram48(a)) ram_write48(a, w);
                else pm[a] = w;
            }
        } else if (seg.data_size) {
            for (std::uint32_t i = 0; i < seg.count; ++i) {
                std::uint32_t v = 0;
                for (unsigned b = 0; b < seg.word_bytes; ++b) {
                    v |= static_cast<std::uint32_t>(
                             raw[seg.data_offset + i * seg.word_bytes + b])
                         << (8 * b);
                }
                const std::uint32_t a = seg.address + i;
                if (in_ram(a)) ram_write32(a, v);
                else dm[a] = v;
            }
        }
    }
    if (error) error->clear();
    return true;
}

std::uint32_t SharcCore::read_dm(std::uint32_t addr) const {
    if (prof_rd) ++(*prof_rd)[addr >> 6];
    if (wt_reads && rt_left && addr >= wt_lo && addr <= wt_hi &&
        addr < kMemWords) {
        --rt_left;
        std::printf("RD step=%llu pc=%05x addr=%05x val=%x\n",
                    static_cast<unsigned long long>(steps), cur_pc, addr,
                    wide_data(addr) ? static_cast<std::uint32_t>(pm[addr] >> 16)
                                    : dm[addr]);
    }
    if (addr == watch_addr) {
        ++watch_hits;
        ++watch_pcs[cur_pc];
    }
    if (addr == 0x1002) return spi_stat();          // SPISTAT
    if (addr == 0x1004) {                           // RXSPI (read clears)
        if (!spi_rx.empty()) {
            spi_last_rx = spi_rx.front();
            spi_rx.pop_front();
        }
        if (spi_log)
            std::fprintf(stderr, "[spi] RXSPI => %08x\n", spi_last_rx);
        return spi_last_rx;
    }
    if (wide_data(addr)) return static_cast<std::uint32_t>(pm[addr] >> 16);
    if (addr == 0x1084) {                           // SPIDMAC + status
        std::uint32_t v = dm[0x1084] & 0x1FF;
        if ((dm[0x1084] & 1) && dm[0x1082]) v |= 1u << 15; // SPIDMAS
        return v;
    }
    if (addr < kMemWords) return dm[addr];
    const auto it = ext_dm.find(addr);
    return it == ext_dm.end() ? 0 : it->second;
}

void SharcCore::wt_note(char view, std::uint32_t a, std::uint64_t old_v,
                        std::uint64_t new_v) {
    if (a < wt_lo || a > wt_hi || !wt_left) return;
    --wt_left;
    std::printf("WT step=%llu t~%.6fs src=%c pc=%05x issued=%05x view=%c "
                "addr=%05x old=%llx new=%llx%s\n",
                static_cast<unsigned long long>(steps), steps / 266.0e6,
                wr_src, cur_pc, wr_addr, view, a,
                static_cast<unsigned long long>(old_v),
                static_cast<unsigned long long>(new_v),
                a == wr_addr ? "" : " (alias)");
}

void SharcCore::write_dm(std::uint32_t addr, std::uint32_t value) {
    wr_addr = addr;
    if (prof_wr) ++(*prof_wr)[addr >> 6];
    if (addr == watchw_addr) ++watchw_pcs[cur_pc];
    if (addr < kMemWords) {
        if (wide_data(addr)) { // 40-bit data, left-justified (bits 47-8)
            ram_write48(addr, static_cast<std::uint64_t>(value) << 16);
            return;
        }
        if (in_ram(addr)) {
            ram_write32(addr, value);
            return;
        }
        wt_note('D', addr, dm[addr], value);
        dm[addr] = value;
        if (addr < 0x80000) iop_write(addr, value);
        return;
    }
    ext_dm[addr] = value;
}

// ---------------------------------------------------------------------------
// Block 0 byte-aliased RAM (48-bit and 32-bit views of the same storage)

void SharcCore::ram_write48(std::uint32_t n, std::uint64_t w) {
    const std::uint32_t base = block_base(n);
    const std::uint32_t boff = (n - base) * 6;
    if (boff + 6 > kBlockBytes) return;
    std::uint8_t* blk = ram.data() + (base - kRamBase) * 4;
    for (unsigned k = 0; k < 6; ++k)
        blk[boff + k] = static_cast<std::uint8_t>(w >> (8 * k));
    wt_note('P', n, pm[n], w & 0xFFFFFFFFFFFFull);
    pm[n] = w & 0xFFFFFFFFFFFFull;
    for (std::uint32_t q = boff / 4; q <= (boff + 5) / 4; ++q) {
        std::uint32_t v = 0;
        for (unsigned k = 0; k < 4; ++k)
            v |= static_cast<std::uint32_t>(blk[q * 4 + k]) << (8 * k);
        if (dm[base + q] != v) wt_note('D', base + q, dm[base + q], v);
        dm[base + q] = v;
    }
}

void SharcCore::ram_write32(std::uint32_t m, std::uint32_t v) {
    const std::uint32_t base = block_base(m);
    const std::uint32_t boff = (m - base) * 4;
    std::uint8_t* blk = ram.data() + (base - kRamBase) * 4;
    for (unsigned k = 0; k < 4; ++k)
        blk[boff + k] = static_cast<std::uint8_t>(v >> (8 * k));
    wt_note('D', m, dm[m], v);
    dm[m] = v;
    for (std::uint32_t q = boff / 6; q <= (boff + 3) / 6; ++q) {
        if (q * 6 + 6 > kBlockBytes) break;
        std::uint64_t w = 0;
        for (unsigned k = 0; k < 6; ++k)
            w |= static_cast<std::uint64_t>(blk[q * 6 + k]) << (8 * k);
        if (pm[base + q] != w) wt_note('P', base + q, pm[base + q], w);
        pm[base + q] = w;
    }
}

void SharcCore::write48(std::uint32_t addr, std::uint64_t w) {
    w &= 0xFFFFFFFFFFFFull;
    wr_addr = addr;
    if (in_ram48(addr)) ram_write48(addr, w);
    else if (addr < kMemWords) { wt_note('P', addr, pm[addr], w); pm[addr] = w; }
}

// Store/load a universal register. Combined PX transfers are 48-bit
// (PX bits 63-16, PRM Fig 2-3); everything else is a 32-bit data access.
void SharcCore::mem_store_ureg(bool pm_bus, std::uint32_t addr,
                               unsigned ureg) {
    if (ureg == 0x6B) {
        write48(addr, px >> 16);
        return;
    }
    const std::uint64_t v = get_ureg(ureg);
    if (pm_bus) write_pm(addr, v & 0xFFFFFFFFull);
    else write_dm(addr, static_cast<std::uint32_t>(v));
}

void SharcCore::mem_load_ureg(bool pm_bus, std::uint32_t addr,
                              unsigned ureg) {
    if (ureg == 0x6B) {
        px = (addr < kMemWords ? read48(addr) : 0) << 16;
        return;
    }
    const std::uint64_t v = pm_bus ? (read_pm(addr) & 0xFFFFFFFFull)
                                   : read_dm(addr);
    set_ureg(ureg, v);
}

void SharcCore::swap_lanes() {
    for (unsigned i = 0; i < 16; ++i) std::swap(r[i], s[i]);
    std::swap(astat, astaty);
    std::swap(stky, stkyy);
    std::swap(mrf, msf);
    std::swap(mrb, msb);
}

// MODE1 write: swap register groups whose secondary-select bit toggled.
void SharcCore::set_mode1(std::uint32_t v) {
    const std::uint32_t ch = mode1 ^ v;
    auto swap_r = [&](unsigned lo) {
        for (unsigned i = lo; i < lo + 8; ++i) std::swap(r[i], alt_r[i]);
    };
    auto swap_dag = [&](unsigned lo) {
        for (unsigned i = lo; i < lo + 4; ++i) {
            std::swap(ireg[i], alt_i[i]);
            std::swap(mreg[i], alt_m[i]);
            std::swap(lreg[i], alt_l[i]);
            std::swap(breg[i], alt_b[i]);
        }
    };
    if (ch & (1u << 10)) swap_r(0);   // SRRFL
    if (ch & (1u << 7)) swap_r(8);    // SRRFH
    if (ch & (1u << 4)) swap_dag(0);  // SRD1L
    if (ch & (1u << 3)) swap_dag(4);  // SRD1H
    if (ch & (1u << 6)) swap_dag(8);  // SRD2L
    if (ch & (1u << 5)) swap_dag(12); // SRD2H
    mode1 = v;
}

// ---------------------------------------------------------------------------
// SPI slave (ADSP-2137x HWR ch.12/17): SPICTL 0x1000, SPIFLG 0x1001,
// SPISTAT 0x1002, TXSPI 0x1003, RXSPI 0x1004, IISPI 0x1080, IMSPI 0x1081,
// CSPI 0x1082, CPSPI 0x1083, SPIDMAC 0x1084.

namespace {
std::uint32_t bitrev32(std::uint32_t v) {
    std::uint32_t r = 0;
    for (int i = 0; i < 32; ++i) {
        r = (r << 1) | (v & 1);
        v >>= 1;
    }
    return r;
}
} // namespace

std::uint32_t SharcCore::spi_feed(std::uint32_t wire) {
    const std::uint32_t spictl = dm[0x1000];
    const bool msbf = spictl & (1u << 9);
    const std::uint32_t word = msbf ? wire : bitrev32(wire);
    ++spi_words;
    // Slave transmit: the word in the shift register goes out while this
    // word comes in. SENDZ (bit2): send zeros when TXSPI is empty, else
    // resend the last word.
    std::uint32_t out;
    if (spi_tx_full) {
        out = spi_txshift;
        spi_tx_full = false;
    } else {
        out = (spictl & (1u << 2)) ? 0 : spi_txshift;
    }
    const std::uint32_t out_wire = msbf ? out : bitrev32(out);

    std::uint32_t& spidmac = dm[0x1084];
    if ((spidmac & 1) && (spidmac & 2) && dm[0x1082]) { // SPIDEN|SPIRCV
        const std::uint32_t ii = dm[0x1080];
        wr_src = 'P';
        write_dm(ii, word);
        wr_src = 'C';
        dm[0x1080] = ii + dm[0x1081];
        if (--dm[0x1082] == 0) {
            if (spidmac & (1u << 4) && (dm[0x1083] & 0x7FFFF)) {
                // chained: load next TCB {CP, C, IM, II} (CP -> II word)
                const std::uint32_t a = dm[0x1083] & 0x7FFFF;
                const std::uint32_t base = a | 0x80000;
                dm[0x1080] = dm[base];
                dm[0x1081] = dm[base - 1];
                dm[0x1082] = dm[base - 2];
                const bool pci = dm[0x1083] & (1u << 19);
                dm[0x1083] = dm[base - 3];
                if (pci) raise_interrupt(12);
            } else if (spidmac & (1u << 2)) { // INTEN
                raise_interrupt(12);
            }
        }
        if (spi_log) {
            std::fprintf(stderr, "[spi] DMA %08x -> %05x (left %u)\n", word,
                         ii, dm[0x1082]);
        }
        return out_wire;
    }
    // Core mode: RXSPI receives; TIMOD=00 latches the SPI interrupt.
    if (spictl & (1u << 14)) { // SPIEN
        spi_rx.push_back(word);
        if (spi_rx.size() > 2) spi_rx.pop_front(); // RXSPI + shift: ROVF
        if ((spictl & 3) == 0) raise_interrupt(12);
    }
    return out_wire;
}

std::uint32_t SharcCore::spi_stat() const {
    std::uint32_t v = 0;
    if (!spi_rx.empty()) v |= (1u << 0) | (1u << 5); // SPIF + RXS
    if (spi_tx_full) v |= 1u << 3;                    // TXS
    return v;
}

void SharcCore::boot_reset_spi_slave() {
    reset();
    dm[0x1000] = 0x4D22;     // SPICTL slave boot settings (Table 17-10)
    dm[0x1084] = 0x7;        // SPIDMAC: enable, receive, int on completion
    dm[0x1080] = 0x98000;    // IISPI: IVT start, 32-bit view of block 0
    dm[0x1081] = 1;          // IMSPI
    dm[0x1082] = 0x180;      // CSPI: 384 x 32-bit = 256 instructions
    imask = 1u << 12;        // P1I unmasked at reset for the boot peripheral
    mode1 = 1u << 12;        // IRPTEN
    pc = 0x90004;            // reset vector, idle until the kernel is in
    idle = true;
}

void SharcCore::post_mod(unsigned i, std::uint32_t delta) {
    std::uint32_t v = ireg[i] + delta;
    const std::uint32_t len = lreg[i];
    if (len && (mode1 & (1u << 24))) {
        const std::uint32_t base = breg[i];
        const std::int32_t d = static_cast<std::int32_t>(delta);
        if (d >= 0 && v >= base + len) v -= len;
        else if (d < 0 && v < base) v += len;
    }
    ireg[i] = v;
}

// ---------------------------------------------------------------------------
// SPORT / DMA model

std::uint32_t SharcCore::sport_base(unsigned n) {
    static const std::uint32_t pair[4] = {0xC00, 0x400, 0x800, 0x4800};
    return pair[n >> 1];
}

std::uint32_t SharcCore::sport_dma_base(unsigned n, unsigned ch) {
    return sport_base(n) + 0x40 + (n & 1) * 8 + ch * 4;
}

unsigned SharcCore::sport_vector(unsigned n) {
    // Default PICR routing: SP0I P6I, SP1I P3I, SP2I P7I, SP3I P4I,
    // SP4I P8I, SP5I P5I, SP6I P16I, SP7I P11I.
    static const unsigned v[8] = {17, 14, 18, 15, 19, 16, 27, 22};
    return v[n];
}

namespace {
std::uint32_t internal_addr(std::uint32_t a) {
    a &= 0x7FFFF;
    return a | 0x80000;
}
unsigned popcount32(std::uint32_t v) {
    unsigned c = 0;
    while (v) { v &= v - 1; ++c; }
    return c;
}
} // namespace

void SharcCore::sport_load_tcb(unsigned n, unsigned ch, std::uint32_t cp) {
    SportDma& d = sport_dma[n][ch];
    const std::uint32_t a = internal_addr(cp);
    d.ii = internal_addr(dm[a]);
    d.im = dm[a - 1];
    d.c = dm[a - 2];
    d.cp = dm[a - 3];
    d.active = d.c != 0;
    // Mirror into the IOP parameter registers (II, IM, C, CP).
    const std::uint32_t b = sport_dma_base(n, ch);
    dm[b + 0] = d.ii & 0x7FFFF; // register holds 19-bit index
    dm[b + 1] = d.im;
    dm[b + 2] = d.c;
    if (sport_log) {
        std::fprintf(stderr,
                     "[sport] SP%u%c TCB@%05x: II=%05x IM=%d C=%u CP=%05x%s\n",
                     n, ch ? 'B' : 'A', a, d.ii,
                     static_cast<int>(d.im), d.c, d.cp & 0x7FFFF,
                     (d.cp & 0x80000) ? " PCI" : "");
    }
}

void SharcCore::sport_update(unsigned n) {
    const std::uint32_t base = sport_base(n);
    const std::uint32_t spctl = dm[base + (n & 1)];
    for (unsigned ch = 0; ch < 2; ++ch) {
        const bool sden = spctl & (1u << (18 + 2 * ch));
        const bool schen = spctl & (1u << (19 + 2 * ch));
        SportDma& d = sport_dma[n][ch];
        if (!sden) {
            d.active = false;
            continue;
        }
        if (d.active) continue;
        const std::uint32_t cpreg = dm[sport_dma_base(n, ch) + 3];
        if (schen) {
            if (cpreg & 0x7FFFF) {
                d.cp = cpreg;
                sport_load_tcb(n, ch, cpreg);
            }
        } else {
            const std::uint32_t b = sport_dma_base(n, ch);
            d.ii = internal_addr(dm[b]);
            d.im = dm[b + 1];
            d.c = dm[b + 2];
            d.cp = 0;
            d.active = d.c != 0;
        }
    }
}

void SharcCore::iop_write(std::uint32_t addr, std::uint32_t value) {
    if (addr == 0x1003) { // TXSPI: load the slave's next outgoing word
        spi_txshift = value;
        spi_tx_full = true;
        spi_tx.push_back(value);
        if (spi_log)
            std::fprintf(stderr, "[spi] TXSPI <= %08x (%zu total)\n", value,
                         spi_tx.size());
        return;
    }
    if (addr == 0x1000 && (value & (3u << 18))) { // TXFLSH / RXFLSH
        if (value & (1u << 18)) spi_tx_full = false;
        if (value & (1u << 19)) spi_rx.clear();
        dm[0x1000] = value & ~(3u << 18);
        return;
    }
    for (unsigned n = 0; n < 8; ++n) {
        const std::uint32_t base = sport_base(n);
        if (addr == base + (n & 1)) {
            if (sport_log) {
                std::fprintf(stderr, "[sport] SPCTL%u <= %08x (frame %llu)\n",
                             n, value,
                             static_cast<unsigned long long>(frames));
            }
            sport_update(n);
            return;
        }
        for (unsigned ch = 0; ch < 2; ++ch) {
            if (addr == sport_dma_base(n, ch) + 3) {
                // Latch the next-TCB link (HWR: a zero CP address disables
                // chaining after the current block completes; nonzero
                // performs chain insertion). sport_update starts the chain
                // when the channel is idle.
                if (sport_log) {
                    std::fprintf(stderr,
                                 "[sport] CP SP%u%c <= %05x (frame %llu)\n",
                                 n, ch ? 'B' : 'A', value & 0xFFFFF,
                                 static_cast<unsigned long long>(frames));
                }
                sport_dma[n][ch].cp = value & 0xFFFFF;
                sport_update(n);
                return;
            }
        }
    }
}

void SharcCore::sport_frame() {
    ++frames;
    auto* const saved_rd = prof_rd;
    auto* const saved_wr = prof_wr;
    prof_rd = prof_wr = nullptr;
    struct Restore {
        SharcCore* c;
        decltype(saved_rd) r;
        decltype(saved_wr) w;
        ~Restore() { c->prof_rd = r; c->prof_wr = w; }
    } restore{this, saved_rd, saved_wr};
    for (unsigned n = 0; n < 8; ++n) {
        const std::uint32_t base = sport_base(n);
        const std::uint32_t spctl = dm[base + (n & 1)];
        // ADSP-2137x HWR ch.7: every SPORT operates independently in
        // multichannel mode; direction is SPTRAN (SPCTL bit 25) for all
        // modes. Each SPORT has its own SPMCTL (even: base+4, odd:
        // base+0x17; MCEA = bit 0) and one channel-select set (even:
        // MTxCS at base+5..8, odd: MRxCS at base+9..12) that selects the
        // active slots in whichever direction SPTRAN chooses.
        const std::uint32_t spmctl = dm[(n & 1) ? base + 0x17 : base + 4];
        const bool tdm = spmctl & 1;
        const bool tx = spctl & (1u << 25);
        unsigned words = 1;
        if (tdm) {
            const std::uint32_t cs = base + ((n & 1) ? 9 : 5);
            words = popcount32(dm[cs]) + popcount32(dm[cs + 1]) +
                    popcount32(dm[cs + 2]) + popcount32(dm[cs + 3]);
            if (!words) words = 1;
        }
        for (unsigned ch = 0; ch < 2; ++ch) {
            SportDma& d = sport_dma[n][ch];
            if (!d.active) continue;
            for (unsigned w = 0; w < words && d.active; ++w) {
                if (tx) {
                    const std::uint32_t v = read_dm(d.ii);
                    if (tx_sink) tx_sink(io_ctx, n, ch, w, frames, v);
                } else {
                    const std::uint32_t v =
                        rx_source ? rx_source(io_ctx, n, ch, w, frames) : 0;
                    wr_src = 'S';
                    write_dm(d.ii, v);
                    wr_src = 'C';
                }
                d.ii += d.im;
                if (--d.c != 0) continue;
                ++d.blocks;
                const bool pci = d.cp & 0x80000;
                if (pci || !(d.cp & 0x7FFFF)) {
                    raise_interrupt(sport_vector(n));
                    ++sport_irqs;
                }
                const bool schen = spctl & (1u << (19 + 2 * ch));
                if (schen && (d.cp & 0x7FFFF)) {
                    dm[sport_dma_base(n, ch) + 3] = d.cp;
                    sport_load_tcb(n, ch, d.cp);
                } else {
                    d.active = false;
                }
            }
            const std::uint32_t b = sport_dma_base(n, ch);
            dm[b + 0] = d.ii & 0x7FFFF; // register holds 19-bit index
            dm[b + 2] = d.c;
        }
    }
}

// PM-bus *data* accesses. Internal RAM is unified: 32-bit normal-word data
// addressed over the PM bus is the same storage as over the DM bus, so only
// addresses inside 48-bit instruction segments use the pm[] array.
// PM-bus data accesses use the same normal-word data view as the DM bus
// (32-bit); only instruction fetches and combined-PX moves are 48-bit.
std::uint64_t SharcCore::read_pm(std::uint32_t addr) const {
    if (in_ram(addr)) return read_dm(addr);
    if (addr < kMemWords && is_code[addr]) return pm[addr];
    return read_dm(addr);
}

void SharcCore::write_pm(std::uint32_t addr, std::uint64_t value) {
    if (in_ram(addr)) {
        write_dm(addr, static_cast<std::uint32_t>(value));
        return;
    }
    if (addr < kMemWords && is_code[addr]) {
        wr_addr = addr;
        wt_note('P', addr, pm[addr], value);
        pm[addr] = value;
        return;
    }
    write_dm(addr, static_cast<std::uint32_t>(value));
}

std::string SharcCore::sreg_name(unsigned sreg) {
    // System-register field codes share the UREG group-7 numbering
    // (Table 2-9 / "Universal Register Codes").
    static const char* const names[16] = {
        "USTAT1", "USTAT2", "MODE1", "MMASK", "MODE2", "FLAGS", "ASTATx",
        "ASTATy", "STKYx", "STKYy", "IRPTL", "IMASK", "IMASKP", "LRPTL",
        "USTAT3", "USTAT4"};
    return names[sreg & 0xF];
}

std::string SharcCore::ureg_name(unsigned code) {
    const unsigned group = (code >> 4) & 0xF;
    const unsigned idx = code & 0xF;
    char buf[32];
    switch (group) {
    case 0: std::snprintf(buf, sizeof(buf), "R%u", idx); return buf;
    case 1: std::snprintf(buf, sizeof(buf), "I%u", idx); return buf;
    case 2: std::snprintf(buf, sizeof(buf), "M%u", idx); return buf;
    case 3: std::snprintf(buf, sizeof(buf), "L%u", idx); return buf;
    case 4: std::snprintf(buf, sizeof(buf), "B%u", idx); return buf;
    case 5: std::snprintf(buf, sizeof(buf), "S%u", idx); return buf;
    case 6: return kSpecialUreg[idx];
    case 7: return kSystemUreg[idx];
    default: std::snprintf(buf, sizeof(buf), "U%02x", code & 0xFF); return buf;
    }
}

std::uint64_t SharcCore::get_ureg(unsigned code) const {
    const unsigned group = (code >> 4) & 0xF;
    const unsigned idx = code & 0xF;
    switch (group) {
    case 0: return r[idx];
    case 1: return ireg[idx];
    case 2: return mreg[idx];
    case 3: return lreg[idx];
    case 4: return breg[idx];
    case 5: return s[idx];
    case 6:
        switch (idx) {
        case 3: return pc;
        case 4: return pcstack.empty() ? 0 : pcstack.back();
        case 5: return pcstack.size();
        case 6: return loops.empty() ? 0 : loops.back().end;
        case 7: return loops.empty() ? 0 : loops.back().count;
        case 8: return loops.empty() ? 0 : loops.back().count;
        // PX to a 32-bit/data-register destination: upper bits (PX2);
        // 48-bit memory stores use mem_store_ureg's combined handling.
        case 0xB: return px >> 32;
        case 0xC: return px & 0xFFFFFFFFull;
        case 0xD: return px >> 32;
        default: return 0;
        }
    case 7:
        switch (idx) {
        case 0: return ustat[0];
        case 1: return ustat[1];
        case 2: return mode1;
        case 4: return mode2;
        case 3: return mmask;
        case 5: return flags;
        case 6: return astat;
        case 7: return astaty;
        case 8: return stky;
        case 9: return stkyy;
        case 0xA: return irptl;
        case 0xB: return imask;
        case 0xC: return imaskp;
        case 0xD: return lrptl;
        case 0xE: return ustat[2];
        case 0xF: return ustat[3];
        default: return 0;
        }
    default: return 0;
    }
}

void SharcCore::set_ureg(unsigned code, std::uint64_t value) {
    const unsigned group = (code >> 4) & 0xF;
    const unsigned idx = code & 0xF;
    switch (group) {
    case 0: r[idx] = value; break;
    case 1: ireg[idx] = static_cast<std::uint32_t>(value); break;
    case 2: mreg[idx] = static_cast<std::uint32_t>(value); break;
    case 3: lreg[idx] = static_cast<std::uint32_t>(value); break;
    case 4: // writing Bn also initialises In (circular buffer base)
        breg[idx] = static_cast<std::uint32_t>(value);
        ireg[idx] = static_cast<std::uint32_t>(value);
        break;
    case 5: s[idx] = value; break;
    case 6:
        switch (idx) {
        case 4: // PCSTK: write replaces the top of the PC stack
            if (pcstack.empty())
                pcstack.push_back(static_cast<std::uint32_t>(value));
            else
                pcstack.back() = static_cast<std::uint32_t>(value);
            break;
        case 0xB: // PX from a 32-bit / data-register source (bits 63-32)
            px = (value & 0xFFFFFFFFull) << 32;
            break;
        case 0xC: // PX1
            px = (px & 0xFFFFFFFF00000000ull) | (value & 0xFFFFFFFFull);
            break;
        case 0xD: // PX2
            px = (px & 0xFFFFFFFFull) | ((value & 0xFFFFFFFFull) << 32);
            break;
        default: break; // PC etc. are read-only
        }
        break;
    case 7:
        switch (idx) {
        case 0: ustat[0] = static_cast<std::uint32_t>(value); break;
        case 1: ustat[1] = static_cast<std::uint32_t>(value); break;
        case 2: set_mode1(static_cast<std::uint32_t>(value)); break;
        case 4: mode2 = static_cast<std::uint32_t>(value); break;
        case 3: mmask = static_cast<std::uint32_t>(value); break;
        case 5: flags = static_cast<std::uint32_t>(value); break;
        case 6: astat = static_cast<std::uint32_t>(value); break;
        case 7: astaty = static_cast<std::uint32_t>(value); break;
        case 8: stky = static_cast<std::uint32_t>(value); break;
        case 9: stkyy = static_cast<std::uint32_t>(value); break;
        case 0xA: irptl = static_cast<std::uint32_t>(value); break;
        case 0xB: imask = static_cast<std::uint32_t>(value); break;
        case 0xC: imaskp = static_cast<std::uint32_t>(value); break;
        case 0xD: lrptl = static_cast<std::uint32_t>(value); break;
        case 0xE: ustat[2] = static_cast<std::uint32_t>(value); break;
        case 0xF: ustat[3] = static_cast<std::uint32_t>(value); break;
        default: break;
        }
        break;
    default: break;
    }
}

// ---- Compute field ----
//
// Layout (ADSP-21160 ISA, Tables 7-1/7-2/7-3/7-8): the compute field is the
// low part of the instruction: 8-bit OPCODE at bits 23-16 (0x00-0x7F fixed
// point, 0x80-0xFF float/unpack/exp forms), RN = bits 15-12, RX = bits 11-8,
// RY = bits 7-4, flags = bits 3-0 (bit 3/2 select immediate shifter forms).
// Some opcodes collide between tables (AND vs FEXT at 0x40); the ALU
// interpretation is used.
namespace {

} // namespace

bool SharcCore::cond_true(unsigned cond) const {
    if (cond == 0x1F) return true; // "always" (observed for unconditional)
    const bool az = (astat & 0x01) != 0;
    const bool av = (astat & 0x02) != 0;
    const bool an = (astat & 0x04) != 0;
    const bool ac = (astat & 0x08) != 0;
    // PRM Table 8-? (condition codes): 0-14 positive, 16-30 negated,
    // 15 = LCE / NOT LCE (outside DO: loop counter not expired), 31 TRUE.
    // EQ/LT/LE use AZ and AN (LT = AN when not AV-adjusted for ALU).
    const bool lt = an != av;
    const bool mn = (astat & (1u << 6)) != 0;
    const bool mv = (astat & (1u << 7)) != 0;
    const bool sv = (astat & (1u << 11)) != 0;
    const bool sz = (astat & (1u << 12)) != 0;
    const bool btf = (astat & (1u << 18)) != 0;
    auto flag_in = [&](unsigned n) { return (flags & (1u << n)) != 0; };
    bool v;
    switch (cond & 0xF) {
    case 0x0: v = az; break;
    case 0x1: v = lt; break;
    case 0x2: v = lt || az; break;
    case 0x3: v = ac; break;
    case 0x4: v = av; break;
    case 0x5: v = mv; break;
    case 0x6: v = mn; break;
    case 0x7: v = sv; break;
    case 0x8: v = sz; break;
    case 0x9: v = flag_in(0); break;
    case 0xA: v = flag_in(1); break;
    case 0xB: v = flag_in(2); break;
    case 0xC: v = flag_in(3); break;
    case 0xD: v = btf; break;
    case 0xE: v = false; break; // BM: single-processor system
    default: // 0xF
        if (cond == 0x0F)
            return loops.empty() ? false : loops.back().count != 1; // NOT LCE
        return true;
    }
    return (cond & 0x10) ? !v : v;
}

bool SharcCore::compute_impl(std::uint64_t inst, std::string* desc) {
    // Single-function compute field (PRM chapter 12):
    //   CU(22-20) | OPCODE(19-12) | Rn(11-8) | Rx(7-4) | Ry(3-0)
    //   CU: 000 = ALU (op high bit = float), 001 = Multiplier, 010 = Shifter.
    const unsigned cu = static_cast<unsigned>((inst >> 20) & 7);
    const unsigned op = static_cast<unsigned>((inst >> 12) & 0xFF);
    const unsigned rn = static_cast<unsigned>((inst >> 8) & 0xF);
    const unsigned rx = static_cast<unsigned>((inst >> 4) & 0xF);
    const unsigned ry = static_cast<unsigned>(inst & 0xF);
    const std::uint32_t x32 = static_cast<std::uint32_t>(r[rx]);
    const std::uint32_t y32 = static_cast<std::uint32_t>(r[ry]);
    char b[160];
    auto set_r = [&](std::uint64_t v) { r[rn] = v & 0xFFFFFFFFFFull; };
    // ASTAT: AZ bit0, AV bit1, AN bit2, AC bit3 (PRM ch.3 ALU status).
    // Every fixed-point ALU op sets AZ/AN; logic/pass ops clear AV/AC.
    auto alu_flags = [&](std::uint32_t v, bool ac = false, bool av = false) {
        astat &= ~0x0Fu;
        if (v == 0) astat |= 0x01;                    // AZ
        if (av) astat |= 0x02;                        // AV
        if (v & 0x80000000u) astat |= 0x04;           // AN
        if (ac) astat |= 0x08;                        // AC
    };
    // x + y + c with carry-out / signed overflow
    auto add_flags = [&](std::uint32_t x, std::uint32_t y, std::uint32_t c) {
        const std::uint64_t w = static_cast<std::uint64_t>(x) + y + c;
        const std::uint32_t v = static_cast<std::uint32_t>(w);
        alu_flags(v, (w >> 32) != 0, (((x ^ v) & (y ^ v)) >> 31) != 0);
        return v;
    };
    float fx = 0.0f, fy = 0.0f;
    std::memcpy(&fx, &x32, 4);
    std::memcpy(&fy, &y32, 4);
    // Float ALU status: AZ (zero), AN (negative), AV (overflow to inf);
    // AC cleared.
    auto fflags = [&](float v) {
        astat &= ~0x0Fu;
        if (v == 0.0f) astat |= 0x01;
        if (std::isinf(v)) astat |= 0x02;
        if (std::signbit(v) && v != 0.0f) astat |= 0x04;
    };
    auto set_f = [&](float v) {
        std::uint32_t u;
        std::memcpy(&u, &v, 4);
        set_r(u);
        fflags(v);
    };

    if (cu >= 6) {
        // ---- Multifunction: Multiplier and dual ALU (parallel add/sub) ----
        // Layout: 1 | 10/11 | Rs/Fs(19-16) | Rm/Fm(15-12) | Ra/Fa(11-8) |
        //         Rxm/Fxm(7-6) | Rym/Fym(5-4) | Rxa/Fxa(3-2) | Rya/Fya(1-0)
        const unsigned rs = static_cast<unsigned>((inst >> 16) & 0xF);
        const unsigned rm = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned xm = static_cast<unsigned>((inst >> 6) & 3);
        const unsigned ym = 4 + static_cast<unsigned>((inst >> 4) & 3);
        const unsigned xa = 8 + static_cast<unsigned>((inst >> 2) & 3);
        const unsigned ya = 12 + static_cast<unsigned>(inst & 3);
        if (cu == 7) { // float
            float fxm = 0, fym = 0, fxa = 0, fya = 0;
            const std::uint32_t xmu = static_cast<std::uint32_t>(r[xm]);
            const std::uint32_t ymu = static_cast<std::uint32_t>(r[ym]);
            const std::uint32_t xau = static_cast<std::uint32_t>(r[xa]);
            const std::uint32_t yau = static_cast<std::uint32_t>(r[ya]);
            std::memcpy(&fxm, &xmu, 4);
            std::memcpy(&fym, &ymu, 4);
            std::memcpy(&fxa, &xau, 4);
            std::memcpy(&fya, &yau, 4);
            const float prod = fxm * fym;
            const float sum = fxa + fya;
            const float dif = fxa - fya;
            std::uint32_t pu = 0, su = 0, du = 0;
            std::memcpy(&pu, &prod, 4);
            std::memcpy(&su, &sum, 4);
            std::memcpy(&du, &dif, 4);
            r[rm] = pu;
            r[ra] = su;
            r[rs] = du;
            std::snprintf(b, sizeof(b),
                          "F%u=F%u*F%u; F%u=F%u+F%u; F%u=F%u-F%u", rm, xm, ym,
                          ra, xa, ya, rs, xa, ya);
            if (desc) *desc = b;
            return true;
        }
        const std::int64_t prod = static_cast<std::int64_t>(
                                      static_cast<std::int32_t>(r[xm])) *
                                  static_cast<std::int32_t>(r[ym]);
        const std::int64_t pp = prod << 1; // SSF fractional
        r[rm] = static_cast<std::uint32_t>(pp >> 32);
        r[ra] = static_cast<std::uint32_t>(r[xa]) +
                static_cast<std::uint32_t>(r[ya]);
        r[rs] = static_cast<std::uint32_t>(r[xa]) -
                static_cast<std::uint32_t>(r[ya]);
        std::snprintf(b, sizeof(b),
                      "R%u=R%u*R%u; R%u=R%u+R%u; R%u=R%u-R%u", rm, xm, ym, ra,
                      xa, ya, rs, xa, ya);
        if (desc) *desc = b;
        return true;
    }

    if (cu >= 4) {
        // ---- Multifunction: Multiplier and ALU (Table 12-12) ----
        const unsigned cop = static_cast<unsigned>((inst >> 16) & 0x3F);
        const unsigned rm = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned rxm = static_cast<unsigned>((inst >> 6) & 3);
        const unsigned rym = static_cast<unsigned>((inst >> 4) & 3);
        const unsigned rxa = static_cast<unsigned>((inst >> 2) & 3);
        const unsigned rya = static_cast<unsigned>(inst & 3);
        const unsigned xm = rxm, ym = 4 + rym, xa = 8 + rxa, ya = 12 + rya;
        const unsigned alu_sel = cop & 3;
        const unsigned mul_kind = cop >> 2;
        if (cop >= 0x18) { // float family (011000+)
            float fxm = 0, fym = 0, fxa = 0, fya = 0;
            const std::uint32_t xmu = static_cast<std::uint32_t>(r[xm]);
            const std::uint32_t ymu = static_cast<std::uint32_t>(r[ym]);
            const std::uint32_t xau = static_cast<std::uint32_t>(r[xa]);
            const std::uint32_t yau = static_cast<std::uint32_t>(r[ya]);
            std::memcpy(&fxm, &xmu, 4);
            std::memcpy(&fym, &ymu, 4);
            std::memcpy(&fxa, &xau, 4);
            std::memcpy(&fya, &yau, 4);
            const float prod = fxm * fym;
            float fa = 0;
            switch (cop) {
            case 0x18: fa = fxa + fya; break;
            case 0x19: fa = fxa - fya; break;
            case 0x1A: fa = static_cast<float>(static_cast<std::int32_t>(xau));
                break;
            case 0x1C: fa = (fxa + fya) * 0.5f; break;
            case 0x1D: fa = fxa < 0 ? -fxa : fxa; break;
            case 0x1E: fa = fxa > fya ? fxa : fya; break;
            case 0x1F: fa = fxa < fya ? fxa : fya; break;
            case 0x1B: { // Ra = FIX F11-8 BY R15-12 (integer result)
                const double q = std::nearbyint(std::ldexp(
                    static_cast<double>(fxa), static_cast<std::int32_t>(yau)));
                const double cl = q > 2147483647.0 ? 2147483647.0
                                : q < -2147483648.0 ? -2147483648.0 : q;
                const std::int32_t iv = static_cast<std::int32_t>(cl);
                std::memcpy(&fa, &iv, 4);
                break;
            }
            default:
                std::snprintf(b, sizeof(b), "mf float cop 0x%02x unsupported",
                              cop);
                if (desc) *desc = b;
                return false;
            }
            std::uint32_t pu = 0, au = 0;
            std::memcpy(&pu, &prod, 4);
            std::memcpy(&au, &fa, 4);
            r[rm] = pu;
            r[ra] = au;
            std::snprintf(b, sizeof(b),
                          "F%u = F%u*F%u; F%u = alu(F%u,F%u) [mf 0x%02x]",
                          rm, xm, ym, ra, xa, ya, cop);
            if (desc) *desc = b;
            return true;
        }
        const std::int64_t prod = static_cast<std::int64_t>(
                                      static_cast<std::int32_t>(r[xm])) *
                                  static_cast<std::int32_t>(r[ym]);
        const std::int64_t pp = prod << 1; // SSF fractional
        switch (mul_kind) {
        case 0x01: r[rm] = static_cast<std::uint32_t>(pp >> 32); break;
        case 0x02: {
            const std::uint64_t s = (mrf << 32 | mrb) +
                                    static_cast<std::uint64_t>(pp);
            mrf = s >> 32;
            mrb = static_cast<std::uint32_t>(s);
            break;
        }
        case 0x03:
            r[rm] = static_cast<std::uint32_t>(
                ((mrf << 32 | mrb) + static_cast<std::uint64_t>(pp)) >> 32);
            break;
        case 0x04: {
            const std::uint64_t s = (mrf << 32 | mrb) -
                                    static_cast<std::uint64_t>(pp);
            mrf = s >> 32;
            mrb = static_cast<std::uint32_t>(s);
            break;
        }
        case 0x05:
            r[rm] = static_cast<std::uint32_t>(
                ((mrf << 32 | mrb) - static_cast<std::uint64_t>(pp)) >> 32);
            break;
        default:
            std::snprintf(b, sizeof(b), "mf cop 0x%02x unsupported", cop);
            if (desc) *desc = b;
            return false;
        }
        switch (alu_sel) {
        case 0: r[ra] = static_cast<std::uint32_t>(r[xa]) +
                        static_cast<std::uint32_t>(r[ya]); break;
        case 1: r[ra] = static_cast<std::uint32_t>(r[xa]) -
                        static_cast<std::uint32_t>(r[ya]); break;
        case 2: r[ra] = (static_cast<std::uint32_t>(r[xa]) +
                         static_cast<std::uint32_t>(r[ya])) >> 1; break;
        default: break;
        }
        std::snprintf(b, sizeof(b),
                      "R%u = m(R%u*R%u); R%u = alu(R%u,R%u) [mf 0x%02x]",
                      rm, xm, ym, ra, xa, ya, cop);
        if (desc) *desc = b;
        return true;
    }

    if (cu == 1) {
        // ---- Multiplier (Tables 12-5/12-6) ----
        if (op == 0x30) { // Fn = Fx*Fy: sets MN (bit6) / MV (bit7), not AZ
            const float p = fx * fy;
            std::uint32_t u;
            std::memcpy(&u, &p, 4);
            set_r(u);
            astat &= ~((1u << 6) | (1u << 7));
            if (std::signbit(p) && p != 0.0f) astat |= 1u << 6;
            if (std::isinf(p)) astat |= 1u << 7;
            std::snprintf(b, sizeof(b), "F%u = F%u * F%u", rn, rx, ry);
            if (desc) *desc = b;
            return true;
        }
        const bool b7 = (op & 0x80) != 0;
        const bool b6 = (op & 0x40) != 0;
        if (!b7 && !b6) {
            // 0000 f00x SAT / 0001 1xxx RND / 0001 0100 MR=0 / 0000 0000 MR move
            if ((op & 0xFC) == 0x18) {
                set_r(mrf);
                std::snprintf(b, sizeof(b), "R%u = RND MRF", rn);
                if (desc) *desc = b;
                return true;
            }
            if (op == 0x14) {
                mrf = 0;
                std::snprintf(b, sizeof(b), "MRF = 0");
                if (desc) *desc = b;
                return true;
            }
            if (op == 0x16) {
                mrb = 0;
                std::snprintf(b, sizeof(b), "MRB = 0");
                if (desc) *desc = b;
                return true;
            }
            if ((op & 0x0C) == 0x00) { // SAT family / MR move
                const unsigned fl = op & 0x03;
                if (op == 0x00) {
                    set_r(mrf);
                    std::snprintf(b, sizeof(b), "R%u = MRF", rn);
                } else {
                    set_r(mrf);
                    std::snprintf(b, sizeof(b), "R%u = SAT %s", rn,
                                  (fl & 1) ? "MRB" : "MRF");
                }
                if (desc) *desc = b;
                return true;
            }
            if ((op & 0xF8) == 0x18) {
                // RND (Table 12-5, 0001 1abx): round the accumulator to its
                // upper word (add half an LSB of the low word). a=1 -> the
                // destination is MR, b selects MRB (both modeled on the
                // same 64-bit accumulator in this core).
                const std::uint64_t mr = (mrf << 32) | mrb;
                const std::uint64_t rounded = mr + 0x80000000ull;
                if (op & 0x04) {
                    mrf = (rounded >> 32) & 0xFFFFFFFFull;
                    mrb = 0;
                    std::snprintf(b, sizeof(b), "%s = RND %s",
                                  (op & 2) ? "MRB" : "MRF",
                                  (op & 2) ? "MRB" : "MRF");
                } else {
                    set_r(static_cast<std::uint32_t>(rounded >> 32));
                    std::snprintf(b, sizeof(b), "R%u = RND %s", rn,
                                  (op & 2) ? "MRB" : "MRF");
                }
                if (desc) *desc = b;
                return true;
            }
            std::snprintf(b, sizeof(b), "mult op 0x%02x unsupported", op);
            if (desc) *desc = b;
            return false;
        }
        // 01yx f00r / 10yx f00r / 11yx f00r
        const bool y_signed = (op & 0x20) != 0;
        const bool x_signed = (op & 0x10) != 0;
        const bool frac = (op & 0x08) != 0;
        const bool rnd = (op & 0x01) != 0;
        const std::int64_t xv = x_signed
            ? static_cast<std::int32_t>(x32)
            : static_cast<std::int64_t>(x32);
        const std::int64_t yv = y_signed
            ? static_cast<std::int32_t>(y32)
            : static_cast<std::int64_t>(y32);
        std::int64_t prod = xv * yv;
        if (frac) prod <<= 1;
        if (rnd) prod += 1 << 30;
        const unsigned flavor = (op >> 1) & 3; // b2:b1
        std::uint64_t mr = (mrf << 32) | mrb;
        unsigned mask = 0xFFFFFFFFull;
        if (!frac) {
            // integer: MR keeps full 64-bit product
        }
        if (!b7 && b6) { // 01yx: Rn/MRF/MRB = Rx*Ry
            if (flavor == 0) {
                set_r(static_cast<std::uint32_t>(prod >> 32));
                std::snprintf(b, sizeof(b), "R%u = R%u * R%u%s", rn, rx, ry,
                              frac ? " (F)" : " (I)");
            } else {
                mrf = static_cast<std::uint64_t>(prod) >> 32;
                mrb = static_cast<std::uint32_t>(prod);
                std::snprintf(b, sizeof(b), "%s = R%u * R%u",
                              flavor == 2 ? "MRB" : "MRF", rx, ry);
            }
        } else if (b7 && !b6) { // 10yx: +/- accumulate
            const std::uint64_t sum =
                mr + static_cast<std::uint64_t>(prod);
            if (flavor == 0) {
                set_r(sum >> 32);
                std::snprintf(b, sizeof(b), "R%u = MRF + R%u*R%u", rn, rx, ry);
            } else if (flavor == 1) {
                set_r(sum >> 32);
                std::snprintf(b, sizeof(b), "R%u = MRB + R%u*R%u", rn, rx, ry);
            } else {
                mrf = sum >> 32;
                mrb = static_cast<std::uint32_t>(sum);
                std::snprintf(b, sizeof(b), "%s += R%u*R%u",
                              flavor == 3 ? "MRB" : "MRF", rx, ry);
            }
        } else { // 11yx: minus
            const std::uint64_t dif =
                mr - static_cast<std::uint64_t>(prod);
            if (flavor == 0) {
                set_r(dif >> 32);
                std::snprintf(b, sizeof(b), "R%u = MRF - R%u*R%u", rn, rx, ry);
            } else if (flavor == 1) {
                set_r(dif >> 32);
                std::snprintf(b, sizeof(b), "R%u = MRB - R%u*R%u", rn, rx, ry);
            } else {
                mrf = dif >> 32;
                mrb = static_cast<std::uint32_t>(dif);
                std::snprintf(b, sizeof(b), "%s -= R%u*R%u",
                              flavor == 3 ? "MRB" : "MRF", rx, ry);
            }
        }
        (void)mask;
        if (desc) *desc = b;
        return true;
    }

    if (cu == 2) {
        // ---- Shifter (Table 12-11) ----
        const std::int32_t sh = static_cast<std::int32_t>(y32);
        switch (op) {
        case 0x00: { // LSHIFT
            std::uint32_t v = x32;
            v = sh >= 0 ? (sh >= 32 ? 0 : v << sh)
                        : (-sh >= 32 ? 0 : v >> -sh);
            set_r(v);
            std::snprintf(b, sizeof(b), "R%u = R%u LSHIFT R%u", rn, rx, ry);
            break;
        }
        case 0x20: {
            std::uint32_t v = x32;
            v = sh >= 0 ? (sh >= 32 ? 0 : v << sh)
                        : (-sh >= 32 ? 0 : v >> -sh);
            set_r(static_cast<std::uint32_t>(r[rn]) | v);
            std::snprintf(b, sizeof(b), "R%u |= R%u LSHIFT R%u", rn, rx, ry);
            break;
        }
        case 0x04: { // ASHIFT
            std::int32_t v = static_cast<std::int32_t>(x32);
            if (sh >= 0) v = (sh >= 31) ? (v < 0 ? -1 : 0) : (v << sh);
            else v = (-sh >= 32) ? (v < 0 ? -1 : 0) : (v >> -sh);
            set_r(static_cast<std::uint32_t>(v));
            std::snprintf(b, sizeof(b), "R%u = R%u ASHIFT R%u", rn, rx, ry);
            break;
        }
        case 0x24: {
            std::int32_t v = static_cast<std::int32_t>(x32);
            if (sh >= 0) v = (sh >= 31) ? (v < 0 ? -1 : 0) : (v << sh);
            else v = (-sh >= 32) ? (v < 0 ? -1 : 0) : (v >> -sh);
            set_r(static_cast<std::uint32_t>(r[rn]) |
                  static_cast<std::uint32_t>(v));
            std::snprintf(b, sizeof(b), "R%u |= R%u ASHIFT R%u", rn, rx, ry);
            break;
        }
        case 0x08: { // ROT
            const unsigned s = static_cast<unsigned>(sh) & 31;
            const std::uint32_t v = x32;
            set_r(s ? ((v << s) | (v >> (32 - s))) : v);
            std::snprintf(b, sizeof(b), "R%u = ROT R%u BY R%u", rn, rx, ry);
            break;
        }
        case 0xC0:
        case 0xC4:
        case 0xC8: { // BSET/BCLR/BTGL
            const unsigned bit = static_cast<unsigned>(sh) & 31;
            std::uint32_t v = x32;
            if (op == 0xC0) v |= (1u << bit);
            else if (op == 0xC4) v &= ~(1u << bit);
            else v ^= (1u << bit);
            set_r(v);
            std::snprintf(b, sizeof(b), "R%u = B%s R%u BY %u", rn,
                          op == 0xC0 ? "SET" : op == 0xC4 ? "CLR" : "TGL", rx,
                          bit);
            break;
        }
        case 0xCC: { // BTST
            const unsigned bit = static_cast<unsigned>(sh) & 31;
            astat &= ~(1u << 12); if (!(x32 & (1u << bit))) astat |= 1u << 12; // SZ
            std::snprintf(b, sizeof(b), "BTST R%u BY %u", rx, bit);
            break;
        }
        case 0x80: { // EXP
            const std::int32_t v = static_cast<std::int32_t>(x32);
            int exp;
            if (v == 0) {
                exp = -152;
            } else {
                int a = v < 0 ? ~v : v;
                exp = 0;
                while ((a & 0x40000000) == 0) { a <<= 1; ++exp; }
            }
            set_r(static_cast<std::uint32_t>(exp + 1) << 24);
            std::snprintf(b, sizeof(b), "R%u = EXP R%u", rn, rx);
            break;
        }
        case 0x88: { // LEFTZ
            const std::uint32_t v = x32;
            int z = 32;
            for (int i = 31; i >= 0; --i) {
                if (v & (1u << i)) { z = 31 - i; break; }
            }
            set_r(static_cast<std::uint32_t>(z));
            std::snprintf(b, sizeof(b), "R%u = LEFTZ R%u", rn, rx);
            break;
        }
        case 0x8C: { // LEFTO
            const std::uint32_t v = x32;
            int z = 31;
            for (int i = 31; i >= 0; --i) {
                if (v & (1u << i)) { z = 30 - i; break; }
            }
            set_r(static_cast<std::uint32_t>(z));
            std::snprintf(b, sizeof(b), "R%u = LEFTO R%u", rn, rx);
            break;
        }
        case 0x40:    // FEXT
        case 0x48: {  // FEXT (SE)
            const unsigned pos = static_cast<unsigned>(y32) & 31;
            const unsigned len = 32 - pos;
            std::uint32_t v = (pos ? (x32 >> pos) : x32);
            if (len < 32) v &= (1u << len) - 1;
            if (op == 0x48 && len < 32 && (v & (1u << (len - 1)))) {
                v |= ~((1u << len) - 1); // sign extend
            }
            set_r(v);
            std::snprintf(b, sizeof(b), "R%u = FEXT R%u BY R%u%s", rn, rx, ry,
                          op == 0x48 ? " (SE)" : "");
            break;
        }
        case 0x44:    // FDEP
        case 0x4C:    // FDEP (SE)
        case 0x64:    // OR FDEP
        case 0x6C: {  // OR FDEP (SE)
            const unsigned pos = static_cast<unsigned>(y32) & 31;
            const unsigned len = 32 - pos;
            std::uint32_t v = (pos ? (x32 >> pos) : x32);
            if (len < 32) v &= (1u << len) - 1;
            if ((op == 0x4C || op == 0x6C) && len < 32 &&
                (v & (1u << (len - 1)))) {
                v |= ~((1u << len) - 1);
            }
            if (op == 0x64 || op == 0x6C) v |= static_cast<std::uint32_t>(r[rn]);
            set_r(v);
            std::snprintf(b, sizeof(b), "R%u %s FDEP R%u BY R%u", rn,
                          (op == 0x64 || op == 0x6C) ? "|=" : "=", rx, ry);
            break;
        }
        default:
            std::snprintf(b, sizeof(b), "shifter op 0x%02x unsupported", op);
            if (desc) *desc = b;
            return false;
        }
        if (desc) *desc = b;
        return true;
    }

    // ---- ALU (cu == 0) ----
    if ((op & 0xF0) == 0x70 || (op & 0xF0) == 0xF0) {
        // Dual ALU: Ra = Rx + Ry, Rs = Rx - Ry (fixed op 0x7x, float 0xFx)
        const unsigned rs = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned dx = static_cast<unsigned>((inst >> 4) & 0xF);
        const unsigned dy = static_cast<unsigned>(inst & 0xF);
        if ((op & 0xF0) == 0xF0) {
            float fdx = 0, fdy = 0;
            const std::uint32_t dxu = static_cast<std::uint32_t>(r[dx]);
            const std::uint32_t dyu = static_cast<std::uint32_t>(r[dy]);
            std::memcpy(&fdx, &dxu, 4);
            std::memcpy(&fdy, &dyu, 4);
            std::uint32_t su = 0, au = 0;
            const float sum = fdx + fdy, dif = fdx - fdy;
            std::memcpy(&su, &sum, 4);
            std::memcpy(&au, &dif, 4);
            r[ra] = su;
            r[rs] = au;
            std::snprintf(b, sizeof(b), "F%u=F%u+F%u; F%u=F%u-F%u", ra, dx,
                          dy, rs, dx, dy);
        } else {
            r[ra] = static_cast<std::uint32_t>(r[dx]) +
                    static_cast<std::uint32_t>(r[dy]);
            r[rs] = static_cast<std::uint32_t>(r[dx]) -
                    static_cast<std::uint32_t>(r[dy]);
            std::snprintf(b, sizeof(b), "R%u=R%u+R%u; R%u=R%u-R%u", ra, dx,
                          dy, rs, dx, dy);
        }
        if (desc) *desc = b;
        return true;
    }
    const bool is_float = (op & 0x80) != 0;
    if (!is_float) {
        switch (op) {
        case 0x00: // no compute (the assembler emits opcode 0 for NOP)
            std::snprintf(b, sizeof(b), "(no compute)");
            break;
        case 0x0A:   // COMP(Rx,Ry)
        case 0x0B: { // COMPU(Rx,Ry)
            const bool eq = x32 == y32;
            const bool lt = op == 0x0A
                ? static_cast<std::int32_t>(x32) < static_cast<std::int32_t>(y32)
                : x32 < y32;
            astat &= ~0x0Fu;
            if (eq) astat |= 0x01; // AZ
            if (lt) astat |= 0x04; // AN
            // CACC: shift in "x > y" history (ASTAT 31-24)
            astat = (astat & 0x00FFFFFFu) | ((astat >> 1) & 0x7F000000u) |
                    ((!eq && !lt) ? 0x80000000u : 0u);
            std::snprintf(b, sizeof(b), "COMP(R%u,R%u) %s", rx, ry,
                          eq ? "eq" : "ne");
            break;
        }
        case 0x01: set_r(add_flags(x32, y32, 0));
            std::snprintf(b, sizeof(b), "R%u = R%u + R%u", rn, rx, ry); break;
        case 0x02: // x - y = x + ~y + 1 (AC = no borrow)
            set_r(add_flags(x32, ~y32, 1));
            std::snprintf(b, sizeof(b), "R%u = R%u - R%u", rn, rx, ry); break;
        case 0x05:
            set_r(add_flags(x32, y32, (astat & 0x08) ? 1u : 0u));
            std::snprintf(b, sizeof(b), "R%u = R%u + R%u + CI", rn, rx, ry);
            break;
        case 0x06: // x - y + CI - 1 = x + ~y + CI
            set_r(add_flags(x32, ~y32, (astat & 0x08) ? 1u : 0u));
            std::snprintf(b, sizeof(b), "R%u = R%u - R%u + CI - 1", rn, rx,
                          ry); break;
        case 0x09: { const std::uint64_t w =
                         static_cast<std::uint64_t>(x32) + y32;
            const std::uint32_t v = static_cast<std::uint32_t>(w >> 1);
            set_r(v); alu_flags(v, (w >> 32) != 0);
            std::snprintf(b, sizeof(b), "R%u = (R%u + R%u)/2", rn, rx, ry);
            break; }
        case 0x21: set_r(x32); alu_flags(x32);
            std::snprintf(b, sizeof(b), "R%u = PASS R%u", rn, rx); break;
        case 0x22: set_r(add_flags(~x32, 0, 1)); // -x = ~x + 1
            std::snprintf(b, sizeof(b), "R%u = -R%u", rn, rx); break;
        case 0x25:
            set_r(add_flags(x32, 0, (astat & 0x08) ? 1u : 0u));
            std::snprintf(b, sizeof(b), "R%u = R%u + CI", rn, rx); break;
        case 0x26: // x + CI - 1
            set_r(add_flags(x32, 0xFFFFFFFFu, (astat & 0x08) ? 1u : 0u));
            std::snprintf(b, sizeof(b), "R%u = R%u + CI - 1", rn, rx); break;
        case 0x29: set_r(add_flags(x32, 1, 0));
            std::snprintf(b, sizeof(b), "R%u = R%u + 1", rn, rx); break;
        case 0x2A: set_r(add_flags(x32, 0xFFFFFFFFu, 0));
            std::snprintf(b, sizeof(b), "R%u = R%u - 1", rn, rx); break;
        case 0x30: { const std::int32_t v = static_cast<std::int32_t>(x32);
            const std::uint32_t a = v < 0 ? 0u - x32 : x32;
            set_r(a); alu_flags(a, false, x32 == 0x80000000u);
            std::snprintf(b, sizeof(b), "R%u = ABS R%u", rn, rx); break; }
        case 0x40: set_r(x32 & y32); alu_flags(x32 & y32);
            std::snprintf(b, sizeof(b), "R%u = R%u AND R%u", rn, rx, ry); break;
        case 0x41: set_r(x32 | y32); alu_flags(x32 | y32);
            std::snprintf(b, sizeof(b), "R%u = R%u OR R%u", rn, rx, ry); break;
        case 0x42: set_r(x32 ^ y32); alu_flags(x32 ^ y32);
            std::snprintf(b, sizeof(b), "R%u = R%u XOR R%u", rn, rx, ry); break;
        case 0x43: set_r(~x32); alu_flags(~x32);
            std::snprintf(b, sizeof(b), "R%u = NOT R%u", rn, rx); break;
        case 0x61: { const std::uint32_t v = static_cast<std::int32_t>(x32) <
                         static_cast<std::int32_t>(y32) ? x32 : y32;
            set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = MIN(R%u,R%u)", rn, rx, ry);
            break; }
        case 0x62: { const std::uint32_t v = static_cast<std::int32_t>(x32) >
                         static_cast<std::int32_t>(y32) ? x32 : y32;
            set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = MAX(R%u,R%u)", rn, rx, ry);
            break; }
        default: {
            // The stock images use shifter-table opcode values in ALU-CU
            // words (CU bits appear unreliable on this core revision);
            // dispatch the unambiguous shifter values.
            const std::int32_t sh = static_cast<std::int32_t>(y32);
            switch (op) {
            case 0x20: { // OR LSHIFT
                std::uint32_t v = x32;
                v = sh >= 0 ? (sh >= 32 ? 0 : v << sh)
                            : (-sh >= 32 ? 0 : v >> -sh);
                set_r(static_cast<std::uint32_t>(r[rn]) | v);
                std::snprintf(b, sizeof(b), "R%u |= R%u LSHIFT R%u", rn, rx,
                              ry);
                if (desc) *desc = b;
                return true;
            }
            case 0x80:
            case 0x84: { // EXP
                const std::int32_t v = static_cast<std::int32_t>(x32);
                int exp;
                if (v == 0) {
                    exp = -152;
                } else {
                    int a = v < 0 ? ~v : v;
                    exp = 0;
                    while ((a & 0x40000000) == 0) { a <<= 1; ++exp; }
                }
                set_r(static_cast<std::uint32_t>(exp + 1) << 24);
                std::snprintf(b, sizeof(b), "R%u = EXP R%u", rn, rx);
                if (desc) *desc = b;
                return true;
            }
            case 0x88: { // LEFTZ
                const std::uint32_t v = x32;
                int z = 32;
                for (int i = 31; i >= 0; --i) {
                    if (v & (1u << i)) { z = 31 - i; break; }
                }
                set_r(static_cast<std::uint32_t>(z));
                std::snprintf(b, sizeof(b), "R%u = LEFTZ R%u", rn, rx);
                if (desc) *desc = b;
                return true;
            }
            case 0x8C: { // LEFTO
                const std::uint32_t v = x32;
                int z = 31;
                for (int i = 31; i >= 0; --i) {
                    if (v & (1u << i)) { z = 30 - i; break; }
                }
                set_r(static_cast<std::uint32_t>(z));
                std::snprintf(b, sizeof(b), "R%u = LEFTO R%u", rn, rx);
                if (desc) *desc = b;
                return true;
            }
            case 0x40:    // FEXT
            case 0x48: {  // FEXT (SE)
                const unsigned pos = static_cast<unsigned>(y32) & 31;
                const unsigned len = 32 - pos;
                std::uint32_t v = (pos ? (x32 >> pos) : x32);
                if (len < 32) v &= (1u << len) - 1;
                if (op == 0x48 && len < 32 && (v & (1u << (len - 1)))) {
                    v |= ~((1u << len) - 1);
                }
                set_r(v);
                std::snprintf(b, sizeof(b), "R%u = FEXT R%u BY R%u%s", rn, rx,
                              ry, op == 0x48 ? " (SE)" : "");
                if (desc) *desc = b;
                return true;
            }
            case 0x44:    // FDEP
            case 0x4C:    // FDEP (SE)
            case 0x64:    // OR FDEP
            case 0x6C: {  // OR FDEP (SE)
                const unsigned pos = static_cast<unsigned>(y32) & 31;
                const unsigned len = 32 - pos;
                std::uint32_t v = (pos ? (x32 >> pos) : x32);
                if (len < 32) v &= (1u << len) - 1;
                if ((op == 0x4C || op == 0x6C) && len < 32 &&
                    (v & (1u << (len - 1)))) {
                    v |= ~((1u << len) - 1);
                }
                if (op == 0x64 || op == 0x6C) {
                    v |= static_cast<std::uint32_t>(r[rn]);
                }
                set_r(v);
                std::snprintf(b, sizeof(b), "R%u %s FDEP R%u BY R%u", rn,
                              (op == 0x64 || op == 0x6C) ? "|=" : "=", rx, ry);
                if (desc) *desc = b;
                return true;
            }
            case 0xC0:
            case 0xC4:
            case 0xC8: { // BSET / BCLR / BTGL
                const unsigned bit = static_cast<unsigned>(sh) & 31;
                std::uint32_t v = x32;
                if (op == 0xC0) v |= (1u << bit);
                else if (op == 0xC4) v &= ~(1u << bit);
                else v ^= (1u << bit);
                set_r(v);
                std::snprintf(b, sizeof(b), "R%u = B%s R%u BY %u", rn,
                              op == 0xC0 ? "SET" : op == 0xC4 ? "CLR" : "TGL",
                              rx, bit);
                if (desc) *desc = b;
                return true;
            }
            case 0xCC: { // BTST
                const unsigned bit = static_cast<unsigned>(sh) & 31;
                astat &= ~(1u << 12); if (!(x32 & (1u << bit))) astat |= 1u << 12;
                else astat &= ~(1u << 13);
                std::snprintf(b, sizeof(b), "BTST R%u BY %u", rx, bit);
                if (desc) *desc = b;
                return true;
            }
            default:
                break;
            }
            std::snprintf(b, sizeof(b), "alu op 0x%02x unsupported", op);
            if (desc) *desc = b;
            return false;
        }
        }
        if (desc) *desc = b;
        return true;
    }

    // float ALU
    switch (op) {
    case 0x81: set_f(fx + fy);
        std::snprintf(b, sizeof(b), "F%u = F%u + F%u", rn, rx, ry); break;
    case 0x82: set_f(fx - fy);
        std::snprintf(b, sizeof(b), "F%u = F%u - F%u", rn, rx, ry); break;
    case 0x89: set_f((fx + fy) * 0.5f);
        std::snprintf(b, sizeof(b), "F%u = (F%u + F%u)/2", rn, rx, ry); break;
    case 0x91: set_f(fx + fy < 0 ? -(fx + fy) : fx + fy);
        std::snprintf(b, sizeof(b), "F%u = ABS(F%u + F%u)", rn, rx, ry);
        break;
    case 0x92: set_f(fx - fy < 0 ? -(fx - fy) : fx - fy);
        std::snprintf(b, sizeof(b), "F%u = ABS(F%u - F%u)", rn, rx, ry);
        break;
    case 0xA1: set_f(fx);
        std::snprintf(b, sizeof(b), "F%u = PASS F%u", rn, rx); break;
    case 0xA2: set_f(-fx);
        std::snprintf(b, sizeof(b), "F%u = -F%u", rn, rx); break;
    case 0xB0: set_f(fx < 0 ? -fx : fx);
        std::snprintf(b, sizeof(b), "F%u = ABS F%u", rn, rx); break;
    case 0xE1: set_f(fx < fy ? fx : fy);
        std::snprintf(b, sizeof(b), "F%u = MIN(F%u,F%u)", rn, rx, ry); break;
    case 0xE2: set_f(fx > fy ? fx : fy);
        std::snprintf(b, sizeof(b), "F%u = MAX(F%u,F%u)", rn, rx, ry); break;
    case 0xC9: { // Rn = FIX Fx: round-to-nearest unless MODE1.TRUNC (bit 5)
        const double d = static_cast<double>(fx);
        const double q = (mode1 & (1u << 5)) ? std::floor(d)
                                             : std::nearbyint(d);
        const bool ovf = q > 2147483647.0 || q < -2147483648.0;
        const double c = q > 2147483647.0 ? 2147483647.0
                       : q < -2147483648.0 ? -2147483648.0 : q;
        const std::uint32_t v =
            static_cast<std::uint32_t>(static_cast<std::int32_t>(c));
        set_r(v);
        alu_flags(v, false, ovf);
        std::snprintf(b, sizeof(b), "R%u = FIX F%u", rn, rx); break; }
    case 0xCA: // Fn = FLOAT Rx
        set_f(static_cast<float>(static_cast<std::int32_t>(x32)));
        std::snprintf(b, sizeof(b), "F%u = FLOAT R%u", rn, rx); break;
    case 0xDA: // Fn = FLOAT Rx BY Ry  (x * 2^y)
        set_f(std::ldexp(static_cast<float>(static_cast<std::int32_t>(x32)),
                         static_cast<std::int32_t>(y32)));
        std::snprintf(b, sizeof(b), "F%u = FLOAT R%u BY R%u", rn, rx, ry);
        break;
    case 0xD9:   // Rn = FIX Fx BY Ry (round)
    case 0xDD: { // Rn = TRUNC Fx BY Ry
        const double v = std::ldexp(static_cast<double>(fx),
                                    static_cast<std::int32_t>(y32));
        const double q = (op == 0xD9) ? std::nearbyint(v) : std::trunc(v);
        const double c = q > 2147483647.0 ? 2147483647.0
                       : q < -2147483648.0 ? -2147483648.0 : q;
        set_r(static_cast<std::uint32_t>(static_cast<std::int32_t>(c)));
        std::snprintf(b, sizeof(b), "R%u = %s F%u BY R%u", rn,
                      op == 0xD9 ? "FIX" : "TRUNC", rx, ry);
        break;
    }
    case 0xCD: { // Rn = TRUNC Fx
        const double q = std::trunc(static_cast<double>(fx));
        const double c = q > 2147483647.0 ? 2147483647.0
                       : q < -2147483648.0 ? -2147483648.0 : q;
        set_r(static_cast<std::uint32_t>(static_cast<std::int32_t>(c)));
        std::snprintf(b, sizeof(b), "R%u = TRUNC F%u", rn, rx);
        break;
    }
    case 0xA5: set_f(fx);
        std::snprintf(b, sizeof(b), "F%u = RND F%u", rn, rx); break;
    case 0xBD: set_f(std::ldexp(fx, static_cast<std::int32_t>(y32)));
        std::snprintf(b, sizeof(b), "F%u = SCALB F%u BY R%u", rn, rx, ry);
        break;
    case 0xAD: // Rn = MANT Fx: unsigned mantissa with hidden bit, Q1.31
        set_r((x32 & 0x7FFFFF) << 8 | 0x80000000u);
        std::snprintf(b, sizeof(b), "R%u = MANT F%u", rn, rx); break;
    case 0xC1: { // Rn = LOGB Fx: unbiased exponent
        int e = 0;
        std::frexp(fx, &e);
        set_r(static_cast<std::uint32_t>(e - 1));
        std::snprintf(b, sizeof(b), "R%u = LOGB F%u", rn, rx); break;
    }
    case 0xC4: set_f(fx != 0.0f ? 1.0f / fx : 3.4e38f);
        std::snprintf(b, sizeof(b), "F%u = RECIPS F%u", rn, rx); break;
    case 0xC5: set_f(fx > 0.0f ? 1.0f / std::sqrt(fx) : 3.4e38f);
        std::snprintf(b, sizeof(b), "F%u = RSQRTS F%u", rn, rx); break;
    case 0xE0: set_f(std::copysign(fx, fy));
        std::snprintf(b, sizeof(b), "F%u = F%u COPYSIGN F%u", rn, rx, ry);
        break;
    case 0xE3: { // Fn = CLIP Fx BY Fy
        const float lim = fy < 0 ? -fy : fy;
        set_f(fx > lim ? lim : fx < -lim ? -lim : fx);
        std::snprintf(b, sizeof(b), "F%u = CLIP F%u BY F%u", rn, rx, ry);
        break;
    }
    case 0x8A: // COMP(Fx, Fy)
        astat &= ~0x07u;
        if (fx == fy) astat |= 0x01;
        if (fx < fy) astat |= 0x04;
        std::snprintf(b, sizeof(b), "COMP(F%u,F%u)", rx, ry); break;
    default: {
        // Shifter-table opcode values seen in float-CU words on the stock
        // images; dispatch the unambiguous ones here as well.
        const std::int32_t sh = static_cast<std::int32_t>(y32);
        switch (op) {
        case 0x80:
        case 0x84: { // EXP
            const std::int32_t v = static_cast<std::int32_t>(x32);
            int exp;
            if (v == 0) {
                exp = -152;
            } else {
                int a = v < 0 ? ~v : v;
                exp = 0;
                while ((a & 0x40000000) == 0) { a <<= 1; ++exp; }
            }
            set_r(static_cast<std::uint32_t>(exp + 1) << 24);
            std::snprintf(b, sizeof(b), "R%u = EXP R%u", rn, rx);
            if (desc) *desc = b;
            return true;
        }
        case 0x88: { // LEFTZ
            const std::uint32_t v = x32;
            int z = 32;
            for (int i = 31; i >= 0; --i) {
                if (v & (1u << i)) { z = 31 - i; break; }
            }
            set_r(static_cast<std::uint32_t>(z));
            std::snprintf(b, sizeof(b), "R%u = LEFTZ R%u", rn, rx);
            if (desc) *desc = b;
            return true;
        }
        case 0x8C: { // LEFTO
            const std::uint32_t v = x32;
            int z = 31;
            for (int i = 31; i >= 0; --i) {
                if (v & (1u << i)) { z = 30 - i; break; }
            }
            set_r(static_cast<std::uint32_t>(z));
            std::snprintf(b, sizeof(b), "R%u = LEFTO R%u", rn, rx);
            if (desc) *desc = b;
            return true;
        }
        case 0xC0:
        case 0xC4:
        case 0xC8: { // BSET / BCLR / BTGL
            const unsigned bit = static_cast<unsigned>(sh) & 31;
            std::uint32_t v = x32;
            if (op == 0xC0) v |= (1u << bit);
            else if (op == 0xC4) v &= ~(1u << bit);
            else v ^= (1u << bit);
            set_r(v);
            std::snprintf(b, sizeof(b), "R%u = B%s R%u BY %u", rn,
                          op == 0xC0 ? "SET" : op == 0xC4 ? "CLR" : "TGL",
                          rx, bit);
            if (desc) *desc = b;
            return true;
        }
        case 0xCC: { // BTST
            const unsigned bit = static_cast<unsigned>(sh) & 31;
            astat &= ~(1u << 12); if (!(x32 & (1u << bit))) astat |= 1u << 12;
            else astat &= ~(1u << 13);
            std::snprintf(b, sizeof(b), "BTST R%u BY %u", rx, bit);
            if (desc) *desc = b;
            return true;
        }
        default:
            break;
        }
        std::snprintf(b, sizeof(b), "float alu op 0x%02x unsupported", op);
        if (desc) *desc = b;
        return false;
    }
    }
    if (desc) *desc = b;
    return true;
}

bool SharcCore::compute(std::uint64_t inst, std::string* desc) {
    if (compute_impl(inst, desc)) return true;
    // With the corrected (plain little-endian) instruction decode, 100% of
    // compute words in the stock and OpenX32 images map to documented PRM
    // opcodes; the heuristic fallbacks below were artifacts of the earlier
    // byte-order error and are disabled.
    if (true) return false;
    // Move-only forms: undocumented compute values whose low 16 bits
    // (opcode low nibble + Rn/Rx/Ry) are all zero. In OpenX32's compiled
    // code these are constant per pattern (e.g. 0x360000 on every
    // DM(I7,M7) stack push/pop), i.e. memory-move variants without a
    // computation. Execute them as "no compute".
    if ((inst & 0xFFFF) == 0) {
        ++move_only_forms;
        char b[64];
        std::snprintf(b, sizeof(b), "(move-only form 0x%06x)",
                      static_cast<unsigned>(inst & 0x7FFFFF));
        if (desc) *desc = b;
        return true;
    }
    // Short-compute payload: in the remaining undocumented groups bits 22-12
    // are constant per group and only bits 11-0 vary, matching the PRM's
    // short compute encoding OP(11-8) | Rn(7-4) | Rx(3-0).
    {
        const unsigned sop = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned rn = static_cast<unsigned>((inst >> 4) & 0xF);
        const unsigned rx = static_cast<unsigned>(inst & 0xF);
        const std::uint32_t a = static_cast<std::uint32_t>(r[rn]);
        const std::uint32_t x = static_cast<std::uint32_t>(r[rx]);
        float fa = 0, fx = 0;
        std::memcpy(&fa, &a, 4);
        std::memcpy(&fx, &x, 4);
        auto setf = [&](float v) {
            std::uint32_t u;
            std::memcpy(&u, &v, 4);
            r[rn] = u;
        };
        auto flags = [&](std::uint32_t v) {
            astat &= ~0x07u;
            if (v == 0) astat |= 0x01;
            if (v & 0x80000000u) astat |= 0x04;
        };
        static const char* const names[16] = {
            "Rn=Rn+Rx", "Rn=Rn-Rx", "Rn=PASS Rx", "COMP(Rn,Rx)",
            "Rn=NOT Rx", "Rn=Rx+1", "Rn=Rx-1", "Rn=Rn*Rx",
            "Fn=Fn+Fx", "Fn=Fn-Fx", "Fn=FLOAT Rx", "COMP(Fn,Fx)",
            "Rn=Rn AND Rx", "Rn=Rn OR Rx", "Rn=Rn XOR Rx", "Fn=Fn*Fx"};
        switch (sop) {
        case 0x0: r[rn] = a + x; flags(a + x); break;
        case 0x1: r[rn] = a - x; flags(a - x); break;
        case 0x2: r[rn] = x; flags(x); break;
        case 0x3:
            astat &= ~0x07u;
            if (a == x) astat |= 0x01;
            if (static_cast<std::int32_t>(a) < static_cast<std::int32_t>(x))
                astat |= 0x04;
            break;
        case 0x4: r[rn] = ~x; flags(~x); break;
        case 0x5: r[rn] = x + 1; flags(x + 1); break;
        case 0x6: r[rn] = x - 1; flags(x - 1); break;
        case 0x7:
            r[rn] = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(a) * static_cast<std::int32_t>(x));
            break;
        case 0x8: setf(fa + fx); break;
        case 0x9: setf(fa - fx); break;
        case 0xA: setf(static_cast<float>(static_cast<std::int32_t>(x)));
            break;
        case 0xB:
            astat &= ~0x07u;
            if (fa == fx) astat |= 0x01;
            if (fa < fx) astat |= 0x04;
            break;
        case 0xC: r[rn] = a & x; flags(a & x); break;
        case 0xD: r[rn] = a | x; flags(a | x); break;
        case 0xE: r[rn] = a ^ x; flags(a ^ x); break;
        case 0xF: setf(fa * fx); break;
        }
        ++short_compute_forms;
        char b[96];
        std::snprintf(b, sizeof(b), "%s (short n=%u x=%u, form 0x%06x)",
                      names[sop], rn, rx,
                      static_cast<unsigned>(inst & 0x7FFFFF));
        if (desc) *desc = b;
        return true;
    }
}

bool SharcCore::compute_imm_shift(std::uint64_t inst, std::string* desc) {
    // Type 6: bit22=0 | OPCODE(21-16) | DATA(15-8) | Rn(7-4) | Rx(3-0).
    // The 6-bit opcode is the top 6 bits of the shifter opcodes.
    const unsigned op6 = static_cast<unsigned>((inst >> 16) & 0x3F);
    const unsigned data = static_cast<unsigned>((inst >> 8) & 0xFF);
    // 12-bit bit6:len6 immediate for FEXT/FDEP: Type 6a carries the high
    // 4 bits in DATAEX (30-27); Type 6b in bits 27-24.
    const unsigned dataex = ((inst >> 45) & 7) == 4
                                ? static_cast<unsigned>((inst >> 27) & 0xF)
                                : static_cast<unsigned>((inst >> 24) & 0xF);
    const unsigned data12 = (dataex << 8) | data;
    const unsigned rn = static_cast<unsigned>((inst >> 4) & 0xF);
    const unsigned rx = static_cast<unsigned>(inst & 0xF);
    const std::int32_t sh = static_cast<std::int8_t>(data);
    const std::uint32_t x32 = static_cast<std::uint32_t>(r[rx]);
    char b[128];
    switch (op6 << 2) {
    case 0x00: { // LSHIFT
        std::uint32_t v = x32;
        v = sh >= 0 ? (sh >= 32 ? 0 : v << sh) : (-sh >= 32 ? 0 : v >> -sh);
        r[rn] = v;
        std::snprintf(b, sizeof(b), "R%u = R%u LSHIFT %d", rn, rx, sh);
        break;
    }
    case 0x04: { // ASHIFT
        std::int32_t v = static_cast<std::int32_t>(x32);
        if (sh >= 0) v = (sh >= 31) ? (v < 0 ? -1 : 0) : (v << sh);
        else v = (-sh >= 32) ? (v < 0 ? -1 : 0) : (v >> -sh);
        r[rn] = static_cast<std::uint32_t>(v);
        std::snprintf(b, sizeof(b), "R%u = R%u ASHIFT %d", rn, rx, sh);
        break;
    }
    case 0x08: { // ROT
        const unsigned s = static_cast<unsigned>(sh) & 31;
        r[rn] = s ? ((x32 << s) | (x32 >> (32 - s))) : x32;
        std::snprintf(b, sizeof(b), "R%u = ROT R%u BY %d", rn, rx, sh);
        break;
    }
    case 0x20:   // Rn = Rn OR LSHIFT Rx BY data8
    case 0x24: { // Rn = Rn OR ASHIFT Rx BY data8
        std::uint32_t v;
        if ((op6 << 2) == 0x20) {
            v = sh >= 0 ? (sh >= 32 ? 0 : x32 << sh)
                        : (-sh >= 32 ? 0 : x32 >> -sh);
        } else {
            std::int32_t s = static_cast<std::int32_t>(x32);
            if (sh >= 0) s = (sh >= 31) ? (s < 0 ? -1 : 0) : (s << sh);
            else s = (-sh >= 32) ? (s < 0 ? -1 : 0) : (s >> -sh);
            v = static_cast<std::uint32_t>(s);
        }
        r[rn] = static_cast<std::uint32_t>(r[rn]) | v;
        std::snprintf(b, sizeof(b), "R%u |= R%u %s %d", rn, rx,
                      (op6 << 2) == 0x20 ? "LSHIFT" : "ASHIFT", sh);
        break;
    }
    case 0xC0:
    case 0xC4:
    case 0xC8: { // BSET / BCLR / BTGL by data8
        const unsigned bit = data & 31;
        std::uint32_t v = x32;
        if ((op6 << 2) == 0xC0) v |= 1u << bit;
        else if ((op6 << 2) == 0xC4) v &= ~(1u << bit);
        else v ^= 1u << bit;
        r[rn] = v;
        std::snprintf(b, sizeof(b), "R%u = B%s R%u BY %u", rn,
                      (op6 << 2) == 0xC0 ? "SET"
                      : (op6 << 2) == 0xC4 ? "CLR" : "TGL", rx, bit);
        break;
    }
    case 0xCC: { // BTST Rx BY data8: SZ = tested bit is zero
        const unsigned bit = data & 31;
        astat &= ~((1u << 12) | (1u << 13));
        if (!(x32 & (1u << bit))) astat |= 1u << 12;
        std::snprintf(b, sizeof(b), "BTST R%u BY %u", rx, bit);
        break;
    }
    case 0x40:   // FEXT Rx BY bit6:len6
    case 0x48:   // FEXT ... (SE)
    case 0x44:   // FDEP Rx BY bit6:len6
    case 0x4C:   // FDEP ... (SE)
    case 0x64:   // Rn = Rn OR FDEP
    case 0x6C: { // Rn = Rn OR FDEP (SE)
        const unsigned pos = data12 & 0x3F;
        const unsigned len = (data12 >> 6) & 0x3F;
        const std::uint32_t mask =
            len >= 32 ? 0xFFFFFFFFu : ((1u << len) - 1u);
        const unsigned o = op6 << 2;
        const bool se = (o == 0x48 || o == 0x4C || o == 0x6C);
        std::uint32_t v;
        if (o == 0x40 || o == 0x48) {
            v = pos >= 32 ? 0 : (x32 >> pos) & mask;
            if (se && len && len < 32 && (v & (1u << (len - 1))))
                v |= ~mask;
        } else {
            std::uint32_t f = x32 & mask;
            if (se && len && len < 32 && (f & (1u << (len - 1))))
                f |= ~mask;
            v = pos >= 32 ? 0 : f << pos;
            if (!se) {
                // plain FDEP clears outside the field
                v &= pos >= 32 ? 0 : (mask << pos);
            }
            if (o == 0x64 || o == 0x6C)
                v |= static_cast<std::uint32_t>(r[rn]);
        }
        r[rn] = v;
        astat &= ~((1u << 12) | (1u << 13));
        if (!v) astat |= 1u << 12;
        std::snprintf(b, sizeof(b), "R%u = %s R%u BY %u:%u", rn,
                      o < 0x44 || o == 0x48 ? "FEXT" : "FDEP", rx, pos, len);
        break;
    }
    default:
        std::snprintf(b, sizeof(b), "imm shift op 0x%02x unsupported",
                      op6 << 2);
        if (desc) *desc = b;
        return false;
    }
    if (desc) *desc = b;
    return true;
}

namespace {
// LIRPTL bit for vectors routed through LIRPTL, or -1.
int lirptl_bit(unsigned vec) {
    if (vec >= 17 && vec <= 24) return static_cast<int>(vec - 17); // P6-P13
    if (vec == 28) return 8;                                      // P17I
    if (vec == 29) return 9;                                      // P18I
    return -1;
}
} // namespace

void SharcCore::raise_interrupt(unsigned vec) {
    const int lb = lirptl_bit(vec);
    if (lb >= 0) lrptl |= 1u << lb;
    else if (vec < 32) irptl |= 1u << vec;
}

bool SharcCore::check_interrupts(std::string* trace) {
    if (irq_depth > 0 || !(mode1 & (1u << 12))) return false; // IRPTEN
    // Not serviced inside branch delay slots, except while IDLE (the SPI
    // boot kernel idles in the delay slot of its final JUMP (DB)); the
    // pending branch is saved and resumes after RTI.
    if (delay_slots && !idle) return false;
    for (unsigned vec = 0; vec < 32; ++vec) {
        const int lb = lirptl_bit(vec);
        bool pending;
        if (lb >= 0) {
            pending = (lrptl & (1u << lb)) && (lrptl & (1u << (lb + 10)));
            if (pending) lrptl &= ~(1u << lb);
        } else {
            pending = (irptl & (1u << vec)) && (imask & (1u << vec));
            if (pending) irptl &= ~(1u << vec);
        }
        if (!pending) continue;
        pcstack.push_back(pc);
        delay_stack.push_back({delay_slots, delay_target});
        delay_slots = 0;
        pc = 0x90000 + vec * 4;
        flush_step = steps; // interrupt entry flushes the pipeline
        ++irq_depth;
        ++interrupts_taken;
        idle = false;
        if (trace) {
            char b[96];
            std::snprintf(b, sizeof(b), "  >>> interrupt vec %u -> %06x",
                          vec, pc);
            *trace = b;
        }
        return true;
    }
    return false;
}

SharcCore::Result SharcCore::step(std::string* trace) {
    if (idle) return Result::idle;
    if (pc >= kMemWords) {
        if (trace) *trace = "pc out of range";
        return Result::fault;
    }
    const std::uint32_t pc_now = pc;
    cur_pc = pc_now;
    const std::uint64_t inst = pm[pc_now];
    const unsigned top3 = static_cast<unsigned>((inst >> 45) & 7);
    const unsigned sub5 = static_cast<unsigned>((inst >> 40) & 0x1F);
    char buf[256];
    Result result = Result::ok;

    auto describe = [&](const char* what) {
        std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s", pc_now,
                      static_cast<unsigned long long>(inst), what);
    };
    auto describe_ureg = [&](const char* op, unsigned code,
                             std::uint64_t value) {
        std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s %s = 0x%llx",
                      pc_now, static_cast<unsigned long long>(inst), op,
                      ureg_name(code).c_str(),
                      static_cast<unsigned long long>(value));
    };
    auto note_unknown = [&](std::uint64_t v) {
        unknown_ops[(static_cast<std::uint32_t>((v >> 20) & 7) << 8) |
                    static_cast<std::uint32_t>((v >> 12) & 0xFF)]++;
    };

    // Loop-end bookkeeping: when about to execute the last instruction of
    // the innermost loop, run it then either restart or pop.
    const bool at_loop_end = !loops.empty() && pc_now == loops.back().end;
    Loop* loop = at_loop_end ? &loops.back() : nullptr;

    // Pop the innermost loop and its PC-stack start entry.
    auto pop_loop = [&]() {
        if (loops.empty()) return;
        const std::size_t idx = loops.back().pcs;
        if (pcstack.size() > idx) pcstack.resize(idx);
        loops.pop_back();
    };
    // Loop-back target: the start address held on the PC stack.
    auto loop_start = [&](const Loop& l) {
        return l.pcs < pcstack.size() ? pcstack[l.pcs] : l.start;
    };
    // Loop-end decision after executing the end instruction.
    auto loop_tail = [&]() {
        if (loop->cond >= 0) {
            // Pipelined test: flags as left by the instruction executed
            // four before this (end) instruction.
            bool term;
            if (steps < flush_step + 4) {
                term = false; // e-4 slot was a pipeline bubble: no test
            } else if (steps >= 4) {
                const std::uint32_t saved = astat;
                astat = astat_ring[(steps - 4) & 7];
                term = cond_true(static_cast<unsigned>(loop->cond));
                astat = saved;
            } else {
                term = cond_true(static_cast<unsigned>(loop->cond));
            }
            if (spi_log) {
                std::fprintf(stderr,
                             "[loop] cond-loop end %06x cond=%02x term=%d "
                             "astat(e-4)=%08x astat=%08x R12=%llx\n",
                             pc_now, loop->cond, term ? 1 : 0,
                             steps >= 4 ? astat_ring[(steps - 4) & 7] : 0,
                             astat, static_cast<unsigned long long>(r[12]));
            }
            if (term) {
                pop_loop();
                pc = pc_now + 1;
            } else {
                pc = loop_start(*loop);
            }
        } else if (loop->count > 1) {
            --loop->count;
            pc = loop_start(*loop);
        } else {
            pop_loop();
            pc = pc_now + 1;
        }
    };
    auto advance = [&]() {
        if (loop) loop_tail();
        else ++pc;
    };
    // Take a branch. DB: the next two instructions run first (return
    // address for a delayed call is pc+3). LA: abort (pop) current loop.
    // CI: clear current interrupt (JUMP (CI) turns ISR into normal code).
    bool new_delay = false;
    bool restored_delay = false;
    auto branch = [&](std::uint32_t target, bool call, bool db, bool la,
                      bool ci) {
        if (la && !loops.empty()) pop_loop();
        if (ci && irq_depth > 0) --irq_depth;
        if (db) {
            if (call) pcstack.push_back(pc_now + 3);
            delay_target = target;
            new_delay = true;
            pc = pc_now + 1;
        } else {
            if (call) pcstack.push_back(pc_now + 1);
            pc = target;
            flush_step = steps + 1; // non-delayed branch flushes the pipe
        }
    };

    if (top3 == 0) {
        switch (sub5) {
        case 0x00: // NOP / IDLE
            if ((inst >> 39) & 1) {
                // IDLE completes; the core then waits for an interrupt and
                // resumes at the next instruction after the ISR's RTI.
                describe("idle");
                advance();
                idle = true;
            } else {
                describe("nop");
                advance();
            }
            break;
        case 0x0F: { // half-word immediate -> ureg (Type 17)
            const unsigned ureg = static_cast<unsigned>((inst >> 32) & 0x7F);
            const std::uint32_t data = static_cast<std::uint32_t>(inst);
            set_ureg(ureg, data);
            // SIMD: a data-register immediate also loads the complement.
            if (simd() && ((ureg >> 4) & 7) == 0) s[ureg & 0xF] = data;
            describe_ureg("set", ureg, data);
            advance();
            break;
        }
        case 0x14: { // system register bit manipulation (Type 18)
            // PRM Type 18a: BOP is 3 bits (39-37): 000 SET, 001 CLR,
            // 010 TGL, 100 TST, 101 XOR; SREG 35-32.
            const unsigned bop = static_cast<unsigned>((inst >> 37) & 7);
            const unsigned sreg = static_cast<unsigned>((inst >> 32) & 0xF);
            const std::uint32_t data = static_cast<std::uint32_t>(inst);
            std::uint32_t* reg = nullptr;
            std::uint32_t cur = 0;
            switch (sreg) {
            case 0x0: reg = &ustat[0]; break;
            case 0x1: reg = &ustat[1]; break;
            case 0x2: reg = &mode1; break;
            case 0x3: reg = &mmask; break;
            case 0x4: reg = &mode2; break;
            case 0x5: reg = &flags; break;
            case 0x6: reg = &astat; break;
            case 0x7: reg = &astaty; break;
            case 0x8: reg = &stky; break;
            case 0x9: reg = &stkyy; break;
            case 0xA: reg = &irptl; break;
            case 0xB: reg = &imask; break;
            case 0xC: reg = &imaskp; break;
            case 0xD: reg = &lrptl; break;
            case 0xE: reg = &ustat[2]; break;
            case 0xF: reg = &ustat[3]; break;
            default: break;
            }
            if (reg) cur = *reg;
            // MODE1 changes go through set_mode1 (secondary-register swap).
            auto put = [&](std::uint32_t v) {
                if (reg == &mode1) set_mode1(v);
                else if (reg) *reg = v;
            };
            switch (bop) {
            case 0: put(cur | data); break;   // SET
            case 1: put(cur & ~data); break;  // CLR
            case 2: put(cur ^ data); break;   // TGL
            case 4: { // TST -> BTF (ASTAT bit 18): all selected bits set
                ++tst_exec;
                const bool ok = reg && (cur & data) == data;
                auto& st = tst_sites[cur_pc];
                st.sreg = sreg;
                st.data = data;
                if (ok) ++st.pass;
                else ++st.fail;
                if (ok) {
                    if (!(astat & (1u << 18))) ++btf_set;
                    astat |= 1u << 18;
                } else {
                    if (astat & (1u << 18)) ++btf_clr;
                    astat &= ~(1u << 18);
                }
                break;
            }
            case 5: { // XOR -> BTF if equal
                ++tst_exec;
                const bool ok = reg && cur == data;
                auto& st = tst_sites[cur_pc];
                st.sreg = sreg;
                st.data = data;
                if (ok) ++st.pass;
                else ++st.fail;
                if (ok) {
                    if (!(astat & (1u << 18))) ++btf_set;
                    astat |= 1u << 18;
                } else {
                    if (astat & (1u << 18)) ++btf_clr;
                    astat &= ~(1u << 18);
                }
                break;
            }
            default:
                describe("T18 unknown bop");
                result = Result::unsupported;
                break;
            }
            if (result == Result::ok) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  bit %u %s[%s] mask 0x%08x -> 0x%08x",
                              pc_now, static_cast<unsigned long long>(inst),
                              bop, sreg_name(sreg).c_str(),
                              reg ? "reg" : "?", data, reg ? *reg : 0);
                advance();
            }
            break;
        }
        case 0x01:      // Type 2: IF COND compute
        case 0x02: {    // Type 6b: IF COND shift immediate compute
            // COND (bits 37-33) gates the compute; in SIMD each PE tests
            // its own ASTAT (PRM ch.9).
            const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
            std::string d = "(cond false)";
            bool ok = true;
            auto lane = [&]() {
                if (!cond_true(cond)) return;
                ok = ok && ((sub5 == 0x02) ? compute_imm_shift(inst, &d)
                                           : compute(inst, &d));
            };
            lane();
            if (simd()) { swap_lanes(); lane(); swap_lanes(); }
            if (ok) {
                std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s", pc_now,
                              static_cast<unsigned long long>(inst),
                              d.c_str());
                advance();
            } else if (skip_unknown) {
                note_unknown(inst);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  (skip) %s", pc_now,
                              static_cast<unsigned long long>(inst),
                              d.c_str());
                advance();
            } else {
                describe(d.c_str());
                result = Result::unsupported;
            }
            break;
        }
        case 0x16: { // Type 19a: I register modify | bit-reverse
            const unsigned rev = static_cast<unsigned>((inst >> 39) & 1);
            const unsigned g = static_cast<unsigned>((inst >> 38) & 1);
            const unsigned id =
                static_cast<unsigned>((inst >> 35) & 7) + (g ? 8 : 0);
            const unsigned is_ =
                static_cast<unsigned>((inst >> 32) & 7) + (g ? 8 : 0);
            const std::uint32_t data = static_cast<std::uint32_t>(inst);
            if (rev) {
                describe("T19 bit-reverse modify unsupported");
                result = Result::unsupported;
                break;
            }
            { const std::uint32_t sv = ireg[is_]; post_mod(is_, data); const std::uint32_t nv = ireg[is_]; ireg[is_] = sv; ireg[id] = nv; }
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  I%u = I%u + %d",
                          pc_now, static_cast<unsigned long long>(inst), id,
                          is_, static_cast<std::int32_t>(data));
            advance();
            break;
        }
        case 0x04: { // Type 7a: MODIFY(Ia, Mb) + optional compute
            const unsigned g = static_cast<unsigned>((inst >> 38) & 1);
            const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
            const unsigned ii =
                static_cast<unsigned>((inst >> 30) & 7) + (g ? 8 : 0);
            const unsigned mm =
                static_cast<unsigned>((inst >> 27) & 7) + (g ? 8 : 0);
            if (!cond_true(cond)) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T7 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
                advance();
                break;
            }
            post_mod(ii, mreg[mm]);
            std::string c;
            bool ok = compute(inst, &c);
            if (simd()) {
                swap_lanes();
                if (cond_true(cond)) ok = compute(inst, &c) && ok;
                swap_lanes();
            }
            if (ok || skip_unknown) {
                if (!ok) note_unknown(inst);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  MODIFY(I%u,M%u) | %s", pc_now,
                              static_cast<unsigned long long>(inst), ii, mm,
                              ok ? c.c_str() : "(skip)");
                advance();
            } else {
                describe(c.c_str());
                result = Result::unsupported;
            }
            break;
        }
        case 0x0D: { // Type 12b: LCNTR = ureg, DO ... UNTIL LCE
            const unsigned ureg = static_cast<unsigned>((inst >> 32) & 0x7F);
            const std::uint32_t count =
                static_cast<std::uint32_t>(get_ureg(ureg));
            const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
            const std::uint32_t end = pc_now + rel;
            if (count == 0) {
                pc = end + 1; // zero-trip loop: skip body
            } else {
                pcstack.push_back(pc_now + 1);
                loops.push_back({pc_now + 1, end, count, -1,
                                 pcstack.size() - 1});
                ++pc;
            }
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  do x%s(=%u) until %06x", pc_now,
                          static_cast<unsigned long long>(inst),
                          ureg_name(ureg).c_str(), count, end);
            break;
        }
        case 0x0C: { // DO ... UNTIL counter expired (Type 12a)
            // PRM Type 12a: DATA (loop count) = bits 39-24, RELADDR = 23-0.
            const std::uint32_t count =
                static_cast<std::uint32_t>((inst >> 24) & 0xFFFF);
            const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
            const std::uint32_t end = pc_now + rel;
            pcstack.push_back(pc_now + 1);
            loops.push_back({pc_now + 1, end, count ? count : 1, -1,
                             pcstack.size() - 1});
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  do x%u until %06x", pc_now,
                          static_cast<unsigned long long>(inst), count, end);
            ++pc;
            break;
        }
        case 0x17: { // Type 20: PUSH/POP LOOP, STS, PCSTK; FLUSH CACHE
            // LPU 39 | LPO 38 | SPU 37 | SPO 36 | PPU 35 | PPO 34 | FC 33
            const unsigned f = static_cast<unsigned>((inst >> 33) & 0x7F);
            std::string what;
            if (f & (1u << 6)) { // LPU: push loop stack (count/end), start
                loops.push_back({pc_now + 1, 0, 0, -1, pcstack.size()});
                what += " push-loop";
            }
            if (f & (1u << 5)) { // LPO
                if (!loops.empty()) loops.pop_back();
                what += " pop-loop";
            }
            if (f & (1u << 4)) { // SPU
                status_stack.push_back({mode1, astat});
                what += " push-sts";
            }
            if (f & (1u << 3)) { // SPO
                if (!status_stack.empty()) {
                    const StatusCtx sc = status_stack.back();
                    status_stack.pop_back();
                    set_mode1(sc.mode1);
                    astat = sc.astat;
                }
                what += " pop-sts";
            }
            if (f & (1u << 2)) { // PPU: push PCSTK (value set separately)
                pcstack.push_back(0);
                what += " push-pc";
            }
            if (f & (1u << 1)) { // PPO
                if (!pcstack.empty()) pcstack.pop_back();
                what += " pop-pc";
            }
            if (f & 1u) what += " flush-cache"; // no instruction cache model
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  T20%s", pc_now,
                          static_cast<unsigned long long>(inst),
                          what.c_str());
            advance();
            break;
        }
        case 0x0E: { // Type 13a: DO <reladdr24> UNTIL termination
            const unsigned term = static_cast<unsigned>((inst >> 33) & 0x1F);
            const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
            const std::uint32_t end = pc_now + rel;
            pcstack.push_back(pc_now + 1);
            loops.push_back({pc_now + 1, end, 0, static_cast<int>(term),
                             pcstack.size() - 1});
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  do until cond=0x%02x end %06x",
                          pc_now, static_cast<unsigned long long>(inst),
                          term, end);
            ++pc;
            break;
        }
        case 0x0A:
        case 0x0B: { // return from subroutine / interrupt (Type 11)
            // Type 11a: COND 37-33 | J 26 | E 25 | LR 24 | compute 22-0.
            const unsigned j = static_cast<unsigned>((inst >> 26) & 1);
            const unsigned e = static_cast<unsigned>((inst >> 25) & 1);
            const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
            const bool take = cond_true(cond);
            std::string c;
            bool cok = true;
            const bool do_compute = e ? !take : take;
            if (do_compute) cok = compute(inst, &c);
            if (!cok && !skip_unknown) {
                describe(c.c_str());
                result = Result::unsupported;
                break;
            }
            if (!take) {
                std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s not taken%s%s",
                              pc_now, static_cast<unsigned long long>(inst),
                              sub5 == 0x0B ? "rti" : "rts",
                              do_compute ? " | " : "", c.c_str());
                advance();
                break;
            }
            if (pcstack.empty()) {
                describe("return with empty PC stack");
                result = Result::fault;
                break;
            }
            const std::uint32_t target = pcstack.back();
            pcstack.pop_back();
            if (sub5 == 0x0B && irq_depth > 0) --irq_depth; // RTI
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  %s%s -> %06x%s%s", pc_now,
                          static_cast<unsigned long long>(inst),
                          sub5 == 0x0B ? "rti" : "rts",
                          j ? " (db)" : "", target, do_compute ? " | " : "",
                          c.c_str());
            branch(target, false, j, false, false);
            if (sub5 == 0x0B && !delay_stack.empty()) {
                // resume a delayed branch interrupted while idling
                const DelayCtx dc = delay_stack.back();
                delay_stack.pop_back();
                if (dc.slots && !j) {
                    delay_slots = dc.slots;
                    delay_target = dc.target;
                    restored_delay = true;
                }
            }
            break;
        }
        case 0x08:
        case 0x09: { // Type 9a: IF COND JUMP/CALL (Md,Ic) | (PC,rel6), compute
            // B 39 | A 38 | COND 37-33 | PMI 32-30 PMM 29-27 (or RELADDR
            // 32-27) | J 26 | E 25 | CI 24 | compute 22-0.
            const unsigned b = static_cast<unsigned>((inst >> 39) & 1);
            const unsigned a = static_cast<unsigned>((inst >> 38) & 1);
            const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
            const unsigned j = static_cast<unsigned>((inst >> 26) & 1);
            const unsigned e = static_cast<unsigned>((inst >> 25) & 1);
            const unsigned ci = static_cast<unsigned>((inst >> 24) & 1);
            std::uint32_t target;
            if (sub5 == 0x08) {
                const unsigned pmi = static_cast<unsigned>((inst >> 30) & 7);
                const unsigned pmm = static_cast<unsigned>((inst >> 27) & 7);
                target = ireg[8 + pmi] + mreg[8 + pmm];
            } else {
                target = pc_now + static_cast<std::uint32_t>(
                    sign_extend((inst >> 27) & 0x3F, 6));
            }
            const bool take = cond_true(cond);
            std::string c;
            bool cok = true;
            const bool do_compute = e ? !take : take;
            if (do_compute) cok = compute(inst, &c);
            if (!cok && !skip_unknown) {
                describe(c.c_str());
                result = Result::unsupported;
                break;
            }
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  t9 %s%s -> %06x cond=0x%02x %s%s%s",
                          pc_now, static_cast<unsigned long long>(inst),
                          b ? "call" : "jump", j ? " (db)" : "", target, cond,
                          take ? "taken" : "not-taken",
                          do_compute ? " | " : "", c.c_str());
            if (take) {
                branch(target, b, j, a, ci);
            } else {
                advance();
            }
            break;
        }
        case 0x06:
        case 0x07: { // direct jump/call (Type 8)
            // sub 0x06 = direct (absolute ADDR), 0x07 = PC-relative.
            const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
            const std::uint32_t target = (sub5 == 0x06)
                ? static_cast<std::uint32_t>(inst & 0xFFFFFF)
                : static_cast<std::uint32_t>(pc_now + rel);
            const unsigned j = static_cast<unsigned>((inst >> 26) & 1);
            const unsigned c = static_cast<unsigned>((inst >> 25) & 1);
            const unsigned i = static_cast<unsigned>((inst >> 24) & 1);
            const unsigned b = static_cast<unsigned>((inst >> 39) & 1);
            const unsigned a = static_cast<unsigned>((inst >> 38) & 1);
            const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
            const bool take = cond_true(cond);
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  t8 rel=%+d -> %06x j=%u c=%u i=%u "
                          "b=%u a=%u cond=0x%02x %s", pc_now,
                          static_cast<unsigned long long>(inst), rel, target,
                          j, c, i, b, a, cond, take ? "taken" : "not-taken");
            if (take) {
                branch(target, b, j, a, i);
            } else {
                pc = pc_now + 1;
            }
            if (loop && !loops.empty() && &loops.back() == loop) {
                // a non-taken branch as the loop's last instruction
                if (pc == pc_now + 1 && !new_delay) loop_tail();
            }
            break;
        }
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13: { // ureg <-> DM/PM direct (Type 14)
            const unsigned g = static_cast<unsigned>((inst >> 41) & 1);
            const unsigned d = static_cast<unsigned>((inst >> 40) & 1);
            const unsigned l = static_cast<unsigned>((inst >> 39) & 1);
            const unsigned ureg = static_cast<unsigned>((inst >> 32) & 0x7F);
            const std::uint32_t addr = static_cast<std::uint32_t>(inst);
            const bool y_dreg = simd() && ((ureg >> 4) & 7) == 0;
            if (d) {
                const std::uint64_t val = get_ureg(ureg);
                mem_store_ureg(g, addr, ureg);
                if (y_dreg) { swap_lanes(); mem_store_ureg(g, addr + 1, ureg); swap_lanes(); }
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s = %s (0x%08x) val=0x%llx "
                              "[g=%u l=%u]",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", ureg_name(ureg).c_str(), addr,
                              static_cast<unsigned long long>(val), g, l);
            } else {
                mem_load_ureg(g, addr, ureg);
                if (y_dreg) { swap_lanes(); mem_load_ureg(g, addr + 1, ureg); swap_lanes(); }
                const std::uint64_t val =
                    ureg == 0x6B ? px : get_ureg(ureg);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s = %s(0x%08x) = 0x%llx [g=%u l=%u]",
                              pc_now, static_cast<unsigned long long>(inst),
                              ureg_name(ureg).c_str(), g ? "PM" : "DM", addr,
                              static_cast<unsigned long long>(val), g, l);
            }
            advance();
            break;
        }
        default:
            describe("unsupported group-0 instruction");
            result = Result::unsupported;
            break;
        }
    } else if (top3 == 5) {
        // Type 15a: ureg <-> DM/PM(Ia + data32), no I update.
        const unsigned g = static_cast<unsigned>((inst >> 44) & 1);
        const unsigned i = static_cast<unsigned>((inst >> 41) & 7);
        const unsigned d = static_cast<unsigned>((inst >> 40) & 1);
        const unsigned ureg = static_cast<unsigned>((inst >> 32) & 0x7F);
        const std::uint32_t off = static_cast<std::uint32_t>(inst);
        // G=1 (PM bus) addresses through DAG2 (I8-I15).
        const std::uint32_t addr = ireg[i + (g ? 8 : 0)] + off;
        std::uint64_t val;
        if (d) {
            val = ureg == 0x6B ? px : get_ureg(ureg);
            mem_store_ureg(g, addr, ureg);
        } else {
            mem_load_ureg(g, addr, ureg);
            val = ureg == 0x6B ? px : get_ureg(ureg);
        }
        std::snprintf(buf, sizeof(buf),
                      "%06x: %012llx  %s(I%u%+d) %s %s=0x%llx", pc_now,
                      static_cast<unsigned long long>(inst), g ? "PM" : "DM",
                      i, static_cast<std::int32_t>(off), d ? "<=" : "=>",
                      ureg_name(ureg).c_str(),
                      static_cast<unsigned long long>(val));
        advance();
    } else if (top3 == 3 && !((inst >> 44) & 1)) {
        // Type 4a: mem(I +- data6) access + optional compute.
        const unsigned g = static_cast<unsigned>((inst >> 40) & 1);
        // G=1 (PM) addresses through DAG2 (I8-I15).
        const unsigned i =
            static_cast<unsigned>((inst >> 41) & 7) + (g ? 8 : 0);
        const unsigned d = static_cast<unsigned>((inst >> 39) & 1);
        const unsigned u = static_cast<unsigned>((inst >> 38) & 1);
        const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
        const std::int32_t data6 =
            static_cast<std::int32_t>((inst >> 27) & 0x3F);
        const std::int32_t off = (data6 & 0x20) ? data6 - 0x40 : data6;
        const unsigned dreg = static_cast<unsigned>((inst >> 23) & 0xF);
        // U=1: post-modify (access at I, then I += off); U=0: pre-modify
        // (access at I + off, no update).
        const std::uint32_t addr = (u == 0)
            ? static_cast<std::uint32_t>(ireg[i] + off)
            : ireg[i];
        // Per-lane body; PEy uses address+1 (same address for broadcast
        // loads through I1/I9).
        bool ok = true;
        std::string c;
        std::uint64_t val = 0;
        auto lane = [&](std::uint32_t a) {
            std::uint64_t v = 0;
            if (d) v = r[dreg];
            else v = g ? (read_pm(a) & 0xFFFFFFFFull) : read_dm(a);
            ok = compute(inst, &c) && ok;
            if (d) {
                if (g) write_pm(a, v & 0xFFFFFFFFFFFFull);
                else write_dm(a, static_cast<std::uint32_t>(v));
            } else {
                r[dreg] = v;
            }
            return v;
        };
        const bool x_take = cond_true(cond);
        bool y_take = false;
        if (x_take) val = lane(addr);
        if (simd()) {
            swap_lanes();
            y_take = cond_true(cond);
            if (y_take) {
                const bool bd = !d && (i & 7) == 1 &&
                                ((mode1 >> (g ? 22 : 23)) & 1);
                lane(bd ? addr : addr + 1);
            }
            swap_lanes();
        }
        if (!x_take && !y_take) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  T4 not taken (cond %u)", pc_now,
                          static_cast<unsigned long long>(inst), cond);
            advance();
        } else {
            if (u) post_mod(i, static_cast<std::uint32_t>(off));
            if (ok || skip_unknown) {
                if (!ok) note_unknown(inst);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s(%sI%u%+d) %s R%u=0x%llx | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", u ? "" : "", i, off,
                              d ? "<=" : "=>", dreg,
                              static_cast<unsigned long long>(val),
                              ok ? c.c_str() : "(skip)");
                advance();
            } else {
                describe(c.c_str());
                result = Result::unsupported;
            }
        }
    } else if (top3 == 3 && ((inst >> 44) & 1)) {
        // Type 5a: SRC HIGH = bits 42-38, LOW = bits 32-31;
        // COND = bits 37-33; DEST = bits 29-23 (bit30 reserved).
        const unsigned bit43 = static_cast<unsigned>((inst >> 43) & 1);
        if (!bit43) {
            const unsigned src = (static_cast<unsigned>((inst >> 38) & 0x1F)
                                  << 2) |
                                 static_cast<unsigned>((inst >> 31) & 3);
            const unsigned dest = static_cast<unsigned>((inst >> 23) & 0x7F);
            const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
            if (cond_true(cond)) {
                set_ureg(dest, get_ureg(src));
                std::string c;
                bool cok = compute(inst, &c);
                if (simd()) {
                    // PEy: complementary dreg move (S <- S) only when
                    // both registers are data registers; compute on PEy.
                    swap_lanes();
                    if (cond_true(cond)) {
                        if (((src >> 4) & 7) == 0 && ((dest >> 4) & 7) == 0)
                            set_ureg(dest, get_ureg(src));
                        cok = compute(inst, &c) && cok;
                    }
                    swap_lanes();
                }
                if (cok) {
                    std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s = %s",
                                  pc_now,
                                  static_cast<unsigned long long>(inst),
                                  ureg_name(dest).c_str(),
                                  ureg_name(src).c_str());
                    advance();
                } else {
                    describe(c.c_str());
                    result = Result::unsupported;
                }
            } else {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T5 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
                advance();
            }
        } else {
            describe("T5 dreg/CDreg swap unsupported");
            result = Result::unsupported;
        }
    } else if (top3 == 1) {
        // Type 1: compute + DM/PM accesses via DAG1/DAG2, post-modified.
        const unsigned dmd = static_cast<unsigned>((inst >> 44) & 1);
        const unsigned dmi = static_cast<unsigned>((inst >> 41) & 7);
        const unsigned dmm = static_cast<unsigned>((inst >> 38) & 7);
        const unsigned pmd = static_cast<unsigned>((inst >> 37) & 1);
        const unsigned dreg = static_cast<unsigned>((inst >> 33) & 0xF);
        const unsigned pmi = static_cast<unsigned>((inst >> 30) & 7);
        const unsigned pmm = static_cast<unsigned>((inst >> 27) & 7);
        const unsigned pdreg = static_cast<unsigned>((inst >> 23) & 0xF);
        char mem[96];
        std::snprintf(mem, sizeof(mem),
                      "DM(I%u,M%u)%sR%u; PM(I%u,M%u)%sR%u", dmi, dmm,
                      dmd ? "<=" : "=>", dreg, 8 + pmi, 8 + pmm,
                      pmd ? "<=" : "=>", pdreg);
        // Register reads (stores + compute operands) happen before any
        // register writes (compute result, loads); loads land last.
        // SIMD: PEy moves the complementary registers at address+1 (or
        // the same address for broadcast loads via I1/I9) and computes on
        // the S register file; DAG post-modify happens once.
        const std::uint32_t dm_addr = ireg[dmi];
        const std::uint32_t pm_addr = ireg[8 + pmi];
        std::string d;
        bool cok = true;
        auto lane = [&](std::uint32_t dma, std::uint32_t pma) {
            const std::uint64_t dm_st = r[dreg];
            const std::uint64_t pm_st = r[pdreg];
            std::uint64_t dm_ld = 0, pm_ld = 0;
            if (!dmd) dm_ld = read_dm(dma);
            if (!pmd) pm_ld = read_pm(pma) & 0xFFFFFFFFull;
            cok = compute(inst, &d) && cok;
            if (dmd) write_dm(dma, static_cast<std::uint32_t>(dm_st));
            else r[dreg] = dm_ld;
            if (pmd) write_pm(pma, pm_st);
            else r[pdreg] = pm_ld;
        };
        lane(dm_addr, pm_addr);
        if (simd()) {
            const bool bd1 = !dmd && dmi == 1 && ((mode1 >> 23) & 1);
            const bool bd9 = !pmd && pmi == 1 && ((mode1 >> 22) & 1);
            swap_lanes();
            lane(bd1 ? dm_addr : dm_addr + 1, bd9 ? pm_addr : pm_addr + 1);
            swap_lanes();
        }
        post_mod(dmi, mreg[dmm]);
        post_mod(8 + pmi, mreg[8 + pmm]);
        if (cok) {
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s | %s", pc_now,
                          static_cast<unsigned long long>(inst), mem,
                          d.c_str());
            advance();
        } else if (skip_unknown) {
            note_unknown(inst);
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  (skip) %s | %s",
                          pc_now, static_cast<unsigned long long>(inst), mem,
                          d.c_str());
            advance();
        } else {
            describe(d.c_str());
            result = Result::unsupported;
        }
    } else if (top3 == 4 && !((inst >> 44) & 1)) {
        // Type 6a: IF COND shiftimm, DM(Ia,Mb)/PM(Ic,Md) <-> dreg.
        // 100 0 | I 43-41 | M 40-38 | COND 37-33 | G 32 | D 31 | DATAEX
        // 30-27 | DREG 26-23 | shiftimm 22-0. Post-modify.
        const unsigned g = static_cast<unsigned>((inst >> 32) & 1);
        const unsigned i =
            static_cast<unsigned>((inst >> 41) & 7) + (g ? 8 : 0);
        const unsigned m =
            static_cast<unsigned>((inst >> 38) & 7) + (g ? 8 : 0);
        const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
        const unsigned d = static_cast<unsigned>((inst >> 31) & 1);
        const unsigned dreg = static_cast<unsigned>((inst >> 23) & 0xF);
        const std::uint32_t addr = ireg[i];
        bool ok = true;
        std::string c;
        std::uint64_t val = 0;
        auto lane = [&](std::uint32_t a) {
            const std::uint64_t v = d ? r[dreg]
                                      : (g ? (read_pm(a) & 0xFFFFFFFFull)
                                           : read_dm(a));
            ok = compute_imm_shift(inst, &c) && ok;
            if (d) {
                if (g) write_pm(a, v);
                else write_dm(a, static_cast<std::uint32_t>(v));
            } else {
                r[dreg] = v;
            }
            return v;
        };
        const bool x_take = cond_true(cond);
        bool y_take = false;
        if (x_take) val = lane(addr);
        if (simd()) {
            swap_lanes();
            y_take = cond_true(cond);
            if (y_take) {
                const bool bd = !d && (i & 7) == 1 &&
                                ((mode1 >> (g ? 22 : 23)) & 1);
                lane(bd ? addr : addr + 1);
            }
            swap_lanes();
        }
        if (!x_take && !y_take) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  T6a not taken (cond %u)", pc_now,
                          static_cast<unsigned long long>(inst), cond);
            advance();
        } else {
            if (ok) {
                post_mod(i, mreg[m]);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s | %s(I%u,M%u) %s R%u=0x%llx",
                              pc_now, static_cast<unsigned long long>(inst),
                              c.c_str(), g ? "PM" : "DM", i, m,
                              d ? "<=" : "=>", dreg,
                              static_cast<unsigned long long>(val));
                advance();
            } else {
                describe(c.c_str());
                result = Result::unsupported;
            }
        }
    } else if (top3 == 2) {
        // Type 3: conditional compute + single DM/PM access via DAG1.
        const unsigned u_bit = static_cast<unsigned>((inst >> 44) & 1);
        const unsigned i = static_cast<unsigned>((inst >> 41) & 7);
        const unsigned m = static_cast<unsigned>((inst >> 38) & 7);
        const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
        const unsigned g = static_cast<unsigned>((inst >> 32) & 1);
        const unsigned d = static_cast<unsigned>((inst >> 31) & 1);
        const unsigned l = static_cast<unsigned>((inst >> 30) & 1);
        const unsigned ureg = static_cast<unsigned>((inst >> 23) & 0x7F);
        // SIMD PEy lane (runs after PEx, before the shared post-modify):
        // tests its own condition; moves the complementary register only
        // for data registers, at address+1 (broadcast loads via I1/I9 use
        // the same address).
        const bool is_dreg = ((ureg >> 4) & 7) == 0;
        bool y_done = false;
        auto y_lane = [&]() {
            if (!simd()) return;
            swap_lanes();
            if (cond_true(cond)) {
                y_done = true;
                const unsigned ia = i + (g ? 8 : 0);
                const unsigned ma = m + (g ? 8 : 0);
                const std::uint32_t base =
                    u_bit ? ireg[ia] : ireg[ia] + mreg[ma];
                const bool bd = !d && i == 1 &&
                                ((mode1 >> (g ? 22 : 23)) & 1);
                const std::uint32_t ya = bd ? base : base + 1;
                std::uint64_t v = 0;
                if (is_dreg) {
                    if (d) v = r[ureg & 0xF];
                    else v = g ? (read_pm(ya) & 0xFFFFFFFFull) : read_dm(ya);
                }
                std::string c;
                compute(inst, &c);
                if (is_dreg) {
                    if (d) {
                        if (g) write_pm(ya, v);
                        else write_dm(ya, static_cast<std::uint32_t>(v));
                    } else {
                        r[ureg & 0xF] = v;
                    }
                }
            }
            swap_lanes();
        };
        if (!cond_true(cond)) {
            y_lane();
            if (y_done && u_bit)
                post_mod(i + (g ? 8 : 0), mreg[m + (g ? 8 : 0)]);
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  T3 not taken (cond %u)", pc_now,
                          static_cast<unsigned long long>(inst), cond);
            advance();
        } else {
            // G=1 (PM) uses DAG2 (I8-15/M8-15). U=1 post-modify (access
            // at I, then I += M); U=0 pre-modify (access at I+M, no update).
            const unsigned ia = i + (g ? 8 : 0);
            const unsigned ma = m + (g ? 8 : 0);
            const std::uint32_t addr =
                u_bit ? ireg[ia] : ireg[ia] + mreg[ma];
            // PX and 48-bit (block 0 PM-range) addresses need width-aware
            // moves; the store reads the register before the compute and
            // the load lands after it.
            const bool special = ureg == 0x6B;
            std::uint64_t val = 0;
            if (d) {
                val = ureg == 0x6B ? px : get_ureg(ureg);
                if (special) mem_store_ureg(g, addr, ureg);
            } else if (!special) {
                val = g ? (read_pm(addr) & 0xFFFFFFFFull) : read_dm(addr);
            }
            std::string c;
            const bool cok = compute(inst, &c);
            if (d) {
                if (!special) {
                    if (g) write_pm(addr, val & 0xFFFFFFFFFFFFull);
                    else write_dm(addr, static_cast<std::uint32_t>(val));
                }
            } else if (special) {
                mem_load_ureg(g, addr, ureg);
                val = ureg == 0x6B ? px : get_ureg(ureg);
            } else {
                set_ureg(ureg, val);
            }
            y_lane();
            if (u_bit) post_mod(ia, mreg[ma]);
            if (cok) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s(I%u,M%u) %s %s=0x%llx "
                              "[u%u l%u] | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", i, m, d ? "<=" : "=>",
                              ureg_name(ureg).c_str(),
                              static_cast<unsigned long long>(val), u_bit, l,
                              c.c_str());
                advance();
            } else if (skip_unknown) {
                note_unknown(inst);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  (skip) %s(I%u,M%u) %s %s"
                              " | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", i, m, d ? "<=" : "=>",
                              ureg_name(ureg).c_str(), c.c_str());
                advance();
            } else {
                describe(c.c_str());
                result = Result::unsupported;
            }
        }
    } else {
        describe(x32::ldr::sharc_instruction_class(inst).c_str());
        result = Result::unsupported;
    }

    if (result == Result::ok) {
        if (new_delay) {
            delay_slots = 2;
        } else if (restored_delay) {
            // slots resume on the next instruction
        } else if (delay_slots && --delay_slots == 0) {
            pc = delay_target;
        }
        astat_ring[steps & 7] = astat;
        imdw = (dm[0x30024] >> 9) & 0xF; // SYSCTL IMDW0-3, latched
        ++steps;
    }
    if (result == Result::unsupported) ++unsupported;
    if (trace) *trace = buf;
    return result;
}

} // namespace x32::dsp
