#include "dsp/sharc_core.h"
#include "dsp/sharc_jit.h"
#include "dsp/sharc_ops_inl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>

#include "ldr/dsp_ldr.h"

namespace x32::dsp {

namespace {

using inl::sign_extend;
using inl::bitrev32;
using inl::popcount32;
using inl::internal_addr;
using inl::mr_set;
using inl::mr_add;
using inl::mr_sub;
using inl::mr_rounded;
using inl::mr_sat_mr1;
using inl::ssfr_round32;
using inl::exec_fixed_mult;
using inl::exec_basic_shift;
using inl::exec_logb;
using inl::lirptl_bit;
using inl::exec_fext_fdep;

const char* const kSpecialUreg[16] = {
    "FADDR", "DADDR", "???", "PC", "PCSTK", "PCSTKP", "LADDR",
    "CURLCNTR", "LCNTR", "EMUCLK", "EMUCLK2", "PX", "PX1", "PX2",
    "TPERIOD", "TCOUNT"};

const char* const kSystemUreg[16] = {
    "USTAT1", "USTAT2", "MODE1", "MMASK", "MODE2", "FLAGS", "ASTATx",
    "ASTATy", "STKYx", "STKYy", "IRPTL", "IMASK", "IMASKP", "LRPTL",
    "USTAT3", "USTAT4"};

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "SharcCore fast RAM aliasing requires little-endian host"
#endif

const SharcCore::JitCallbacks kJitCallbacks = {
    [](const SharcCore* c, std::uint32_t a) { return c->read_dm_slow(a); },
    [](SharcCore* c, std::uint32_t a, std::uint32_t v) { c->write_dm_slow(a, v); },
    [](const SharcCore* c, std::uint32_t a) { return c->read_pm(a); },
    [](SharcCore* c, std::uint32_t a, std::uint64_t v) { c->write_pm(a, v); },
    [](const SharcCore* c, std::uint32_t a) { c->invalidate_pm_for_dm(a); },
    [](SharcCore* c, std::uint32_t v) { c->set_mode1(v); },
    [](const SharcCore* c, unsigned u) { return c->get_ureg(u); },
    [](SharcCore* c, unsigned u, std::uint64_t v) { c->set_ureg(u, v); },
    [](SharcCore* c, bool pm, std::uint32_t a, unsigned u) { c->mem_load_ureg(pm, a, u); },
    [](SharcCore* c, bool pm, std::uint32_t a, unsigned u) { c->mem_store_ureg(pm, a, u); },
    [](SharcCore* c) { return c->check_interrupts(nullptr); },
    [](SharcCore* c) { c->jit_pop_loop(); },
    [](SharcCore* c) { return c->jit_step_one(); },
    [](SharcCore* c, std::uint32_t pc, unsigned sreg, std::uint32_t data, bool ok) {
        auto& st = c->tst_sites[pc];
        st.sreg = sreg;
        st.data = data;
        if (ok) ++st.pass;
        else ++st.fail;
    },
};

} // namespace

void SharcCore::reset() {
    pm.assign(kMemWords, 0);
    dm.assign(kMemWords, 0);
    is_code.assign(kMemWords, 0);
    pm_page_valid.assign(kNumPages, 0);
    dm_page_aliased.assign(kNumPages, 0);
    decode_cache.assign(kDecodeEnd - kDecodeBase, DecodedInst{});
    if (!sdram.empty()) std::fill(sdram.begin(), sdram.end(), 0);
    ext_dm.clear();
    ext_pm.clear();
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
    tperiod = tcount = 0;
    astaty = stkyy = 0;
    mrf = {};
    mrb = {};
    msf = {};
    msb = {};
    mode1 = mode2 = mmask = flags = irptl = imask = imaskp = lrptl = stky =
        astat = 0;
    pc = 0;
    pcstack.clear();
    has_cond_loop = false;
    loops.clear();
    delay_stack.clear();
    status_stack.clear();
    delay_slots = 0;
    delay_target = 0;
    flush_step = 0;
    imdw = 0;
    imdw_pending = false;
    for (auto& v : astat_ring) v = 0;
    idle = false;
    irq_depth = 0;
    interrupts_taken = 0;
    steps = 0;
    unsupported = 0;
    last_error = Result::ok;
    for (auto& sp : sport_dma)
        for (auto& d : sp) d = SportDma{};
    for (auto& w : sport_words) w = 1;
    active_sport_mask = 0;
    frames = 0;
    sport_irqs = 0;
    spi_rx.clear();
    spi_tx.clear();
    spi_tx_full = false;
    spi_txshift = 0;
    spi_words = 0;
    ep0_pending = false;
    ep0_due_step = 0;
    ep0_cp = 0;
    ep0_dmac = 0;
    jit_cb = &kJitCallbacks;
    drop_jit();
    jit_in_cfg.clear();
    jit_is_leader.clear();
    jit_extra_seeds.clear();
    jit_miss_steps = 0;
    jit_pending_recompile = false;
    jit_recompiles = 0;
    const char* nj = std::getenv("X32_NO_JIT");
    jit_disabled = (nj && *nj && std::strcmp(nj, "0") != 0);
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
                is_code[a] = 1;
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
    imdw = (dm[0x30024] >> 9) & 0xF;
    if (error) error->clear();
    return true;
}

// ---------------------------------------------------------------------------
// Lazy coherent RAM / PM / DM views

void SharcCore::sync_pm_page(std::uint32_t page) const {
    const std::uint32_t w0 = page << kPageShift;
    if (!in_ram48(w0)) {
        pm_page_valid[page] = 1;
        return;
    }
    const std::uint32_t base = block_base(w0);
    const std::uint32_t w1 = std::min(w0 + (1u << kPageShift) - 1u,
                                      base + 0x15554u);
    const std::uint32_t first_byte = (w0 - base) * 6;
    const std::uint32_t last_byte_excl = (w1 - base + 1) * 6;
    const std::uint32_t dm_lo = base + (first_byte >> 2);
    const std::uint32_t dm_hi = base + ((last_byte_excl - 1) >> 2);

    for (std::uint32_t dp = dm_lo >> kPageShift; dp <= (dm_hi >> kPageShift);
         ++dp) {
        dm_page_aliased[dp] = 1;
    }

    // Copy overlapping 32-bit DM words into an aligned local byte buffer (TBAA-safe).
    std::uint8_t raw[392];
    const std::uint32_t n_dm = dm_hi - dm_lo + 1;
    std::memcpy(raw, &dm[dm_lo], n_dm * 4);
    const std::uint32_t dm_lo_byte = (dm_lo - base) * 4;
    for (std::uint32_t a = w0; a <= w1; ++a) {
        const std::uint32_t off = (a - base) * 6 - dm_lo_byte;
        std::uint64_t w = 0;
        for (unsigned k = 0; k < 6; ++k) {
            w |= static_cast<std::uint64_t>(raw[off + k]) << (8 * k);
        }
        pm[a] = w;
        if (a >= kDecodeBase && a < kDecodeEnd) {
            decode_cache[a - kDecodeBase].kind = DK_INVALID;
        }
    }
    pm_page_valid[page] = 1;
}

void SharcCore::sync_all_ram_pm() const {
    for (std::uint32_t p = kRamBase >> kPageShift; p < kNumPages; ++p) {
        if (!pm_page_valid[p]) sync_pm_page(p);
    }
}

void SharcCore::invalidate_pm_for_dm(std::uint32_t m) const {
    const std::uint32_t base = block_base(m);
    const std::uint32_t boff = (m - base) * 4;
    const std::uint32_t q0 = base + boff / 6;
    const std::uint32_t q1 = base + (boff + 3) / 6;
    for (std::uint32_t q = q0; q <= q1; ++q) {
        if (!in_ram48(q)) break;
        pm_page_valid[q >> kPageShift] = 0;
        if (q >= kDecodeBase && q < kDecodeEnd) {
            decode_cache[q - kDecodeBase].kind = DK_INVALID;
        }
        if (q < jit_in_cfg.size() && jit_in_cfg[q]) {
            drop_jit();
        }
    }
    const std::uint32_t dp = m >> kPageShift;
    const std::uint32_t dp_lo = dp << kPageShift;
    const std::uint32_t dp_hi = dp_lo + (1u << kPageShift) - 1;
    const std::uint32_t w_lo = base + ((dp_lo - base) * 4) / 6;
    const std::uint32_t w_hi = base + ((dp_hi - base) * 4 + 3) / 6;
    bool any_valid = false;
    for (std::uint32_t p = (w_lo >> kPageShift); p <= (w_hi >> kPageShift); ++p) {
        if (in_ram48(p << kPageShift) && pm_page_valid[p]) {
            any_valid = true;
            break;
        }
    }
    if (!any_valid) dm_page_aliased[dp] = 0;
}

void SharcCore::ram_write48(std::uint32_t n, std::uint64_t w) {
    w &= 0xFFFFFFFFFFFFull;
    const std::uint32_t base = block_base(n);
    const std::uint32_t boff = (n - base) * 6;
    if (boff + 6 > kBlockBytes) return;

    const std::uint32_t dm_lo = base + boff / 4;
    const std::uint32_t dm_hi = base + (boff + 5) / 4;
    const std::uint32_t dm_cnt = dm_hi - dm_lo + 1;
    std::uint8_t tmp[12];
    std::memcpy(tmp, &dm[dm_lo], dm_cnt * 4);
    const std::uint32_t sub = boff - (dm_lo - base) * 4;
    for (unsigned k = 0; k < 6; ++k) {
        tmp[sub + k] = static_cast<std::uint8_t>(w >> (8 * k));
    }

    if (wt_left) {
        ensure_pm_valid(n);
        wt_note('P', n, pm[n], w);
        for (std::uint32_t i = 0; i < dm_cnt; ++i) {
            std::uint32_t nv = 0;
            std::memcpy(&nv, tmp + i * 4, 4);
            if (dm[dm_lo + i] != nv) {
                wt_note('D', dm_lo + i, dm[dm_lo + i], nv);
            }
        }
    }

    std::memcpy(&dm[dm_lo], tmp, dm_cnt * 4);
    pm[n] = w;
    for (std::uint32_t dp = dm_lo >> kPageShift; dp <= (dm_hi >> kPageShift);
         ++dp) {
        dm_page_aliased[dp] = 1;
    }
    if (n >= kDecodeBase && n < kDecodeEnd) {
        decode_cache[n - kDecodeBase].kind = DK_INVALID;
    }
}

void SharcCore::ram_write32(std::uint32_t m, std::uint32_t v) {
    if (__builtin_expect(wt_left == 0, 1)) {
        dm[m] = v;
        if (__builtin_expect(dm_page_aliased[m >> kPageShift], 0)) {
            invalidate_pm_for_dm(m);
        }
        return;
    }
    wt_note('D', m, dm[m], v);
    dm[m] = v;
    const std::uint32_t base = block_base(m);
    const std::uint32_t boff = (m - base) * 4;
    const std::uint32_t q0 = base + boff / 6;
    const std::uint32_t q1 = base + (boff + 3) / 6;
    for (std::uint32_t q = q0; q <= q1; ++q) {
        if (!in_ram48(q)) break;
        const std::uint64_t old_p = read48(q);
        const std::uint32_t pboff = (q - base) * 6;
        const std::uint32_t dlo = base + pboff / 4;
        const std::uint32_t dhi = base + (pboff + 5) / 4;
        std::uint8_t tmp[12];
        std::memcpy(tmp, &dm[dlo], (dhi - dlo + 1) * 4);
        const std::uint32_t sub = pboff - (dlo - base) * 4;
        std::uint64_t nw = 0;
        for (unsigned k = 0; k < 6; ++k) {
            nw |= static_cast<std::uint64_t>(tmp[sub + k]) << (8 * k);
        }
        if (old_p != nw) wt_note('P', q, old_p, nw);
        pm[q] = nw;
        if (q >= kDecodeBase && q < kDecodeEnd) {
            decode_cache[q - kDecodeBase].kind = DK_INVALID;
        }
    }
}

std::uint32_t SharcCore::read_dm_slow(std::uint32_t addr) const {
    if (prof_rd) ++(*prof_rd)[addr >> 6];
    if (wt_reads && rt_left && addr >= wt_lo && addr <= wt_hi &&
        addr < kMemWords) {
        --rt_left;
        std::printf("RD step=%llu pc=%05x addr=%05x val=%x\n",
                    static_cast<unsigned long long>(steps), cur_pc, addr,
                    wide_data(addr) ? static_cast<std::uint32_t>(read48(addr) >> 16)
                                    : dm[addr]);
    }
    if (addr == watch_addr) {
        ++watch_hits;
        ++watch_pcs[cur_pc];
    }
    if (addr < kRamBase && addr != 0x1002 && addr != 0x1084) {
        did_iop_read = true;
    }
    if (addr == 0x1002) return spi_stat();
    if (addr == 0x1004) {
        if (!spi_rx.empty()) {
            spi_last_rx = spi_rx.front();
            spi_rx.pop_front();
        }
        if (spi_log)
            std::fprintf(stderr, "[spi] RXSPI => %08x\n", spi_last_rx);
        return spi_last_rx;
    }
    if (wide_data(addr)) return static_cast<std::uint32_t>(read48(addr) >> 16);
    if (addr == 0x1084) {
        std::uint32_t v = dm[0x1084] & 0x1FF;
        if ((dm[0x1084] & 1) && dm[0x1082]) v |= 1u << 15;
        return v;
    }
    if (addr < kMemWords) return dm[addr];
    if (addr >= kSdramBase && addr < kSdramBase + kSdramWords) {
        return sdram.empty() ? 0u : sdram[addr - kSdramBase];
    }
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

void SharcCore::write_dm_slow(std::uint32_t addr, std::uint32_t value) {
    wr_addr = addr;
    if (prof_wr) ++(*prof_wr)[addr >> 6];
    if (addr == watchw_addr) ++watchw_pcs[cur_pc];
    if (addr < kMemWords) {
        if (wide_data(addr)) {
            ram_write48(addr, static_cast<std::uint64_t>(value) << 16);
            return;
        }
        if (in_ram(addr)) {
            ram_write32(addr, value);
            return;
        }
        wt_note('D', addr, dm[addr], value);
        dm[addr] = value;
        if (addr == 0x30024) imdw_pending = true;
        if (addr < 0x80000) iop_write(addr, value);
        return;
    }
    if (addr >= kSdramBase && addr < kSdramBase + kSdramWords) {
        if (sdram.empty()) sdram.assign(kSdramWords, 0);
        sdram[addr - kSdramBase] = value;
        return;
    }
    ext_dm[addr] = value;
}

void SharcCore::write48(std::uint32_t addr, std::uint64_t w) {
    w &= 0xFFFFFFFFFFFFull;
    wr_addr = addr;
    if (addr < jit_in_cfg.size() && jit_in_cfg[addr]) drop_jit();
    if (in_ram48(addr)) ram_write48(addr, w);
    else if (addr < kMemWords) {
        if (wt_left) wt_note('P', addr, pm[addr], w);
        pm[addr] = w;
    }
}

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
    if (ch & (1u << 10)) swap_r(0);
    if (ch & (1u << 7)) swap_r(8);
    if (ch & (1u << 4)) swap_dag(0);
    if (ch & (1u << 3)) swap_dag(4);
    if (ch & (1u << 6)) swap_dag(8);
    if (ch & (1u << 5)) swap_dag(12);
    mode1 = v;
}

// ---------------------------------------------------------------------------
// SPI slave

std::uint32_t SharcCore::spi_feed(std::uint32_t wire) {
    const std::uint32_t spictl = dm[0x1000];
    const bool msbf = spictl & (1u << 9);
    const std::uint32_t word = msbf ? wire : bitrev32(wire);
    ++spi_words;
    std::uint32_t out;
    if (spi_tx_full) {
        out = spi_txshift;
        spi_tx_full = false;
    } else {
        out = (spictl & (1u << 2)) ? 0 : spi_txshift;
    }
    const std::uint32_t out_wire = msbf ? out : bitrev32(out);

    std::uint32_t& spidmac = dm[0x1084];
    if ((spidmac & 1) && (spidmac & 2) && dm[0x1082]) {
        const std::uint32_t ii = dm[0x1080];
        wr_src = 'P';
        write_dm(ii, word);
        wr_src = 'C';
        dm[0x1080] = ii + dm[0x1081];
        if (--dm[0x1082] == 0) {
            if ((spidmac & (1u << 4)) && (dm[0x1083] & 0x7FFFF)) {
                const std::uint32_t a = dm[0x1083] & 0x7FFFF;
                const std::uint32_t base = a | 0x80000;
                dm[0x1080] = dm[base];
                dm[0x1081] = dm[base - 1];
                dm[0x1082] = dm[base - 2];
                const bool pci = dm[0x1083] & (1u << 19);
                dm[0x1083] = dm[base - 3];
                if (pci) raise_interrupt(12);
            } else if (spidmac & (1u << 2)) {
                raise_interrupt(12);
            }
        }
        if (spi_log) {
            std::fprintf(stderr, "[spi] DMA %08x -> %05x (left %u)\n", word,
                         ii, dm[0x1082]);
        }
        return out_wire;
    }
    if (spictl & (1u << 14)) {
        spi_rx.push_back(word);
        if (spi_rx.size() > 2) spi_rx.pop_front();
        if ((spictl & 3) == 0) raise_interrupt(12);
    }
    return out_wire;
}

std::uint32_t SharcCore::spi_stat() const {
    std::uint32_t v = 0;
    if (!spi_rx.empty()) v |= (1u << 0) | (1u << 5);
    if (spi_tx_full) v |= 1u << 3;
    return v;
}

void SharcCore::boot_reset_spi_slave() {
    reset();
    dm[0x1000] = 0x4D22;
    dm[0x1084] = 0x7;
    dm[0x1080] = 0x98000;
    dm[0x1081] = 1;
    dm[0x1082] = 0x180;
    imask = 1u << 12;
    mode1 = 1u << 12;
    pc = 0x90004;
    idle = true;
}

void SharcCore::post_mod(unsigned i, std::uint32_t delta, bool force_cbuf) {
    std::uint32_t v = ireg[i] + delta;
    const std::uint32_t len = lreg[i];
    if (len && (force_cbuf || (mode1 & (1u << 24)))) {
        const std::uint32_t base = breg[i];
        const std::int32_t d = static_cast<std::int32_t>(delta);
        if (d >= 0 && v >= base + len) {
            v -= len;
            if (__builtin_expect(v >= base + len, 0)) {
                v = base + ((v - base) % len);
            }
        } else if (d < 0 && v < base) {
            v += len;
            if (__builtin_expect(v < base, 0)) {
                const std::uint32_t dist = base - v;
                v = base + len - 1 - ((dist - 1) % len);
            }
        }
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
    static const unsigned v[8] = {17, 14, 18, 15, 19, 16, 27, 22};
    return v[n];
}

void SharcCore::update_sport_words(unsigned n) {
    const std::uint32_t base = sport_base(n);
    const std::uint32_t spmctl = dm[(n & 1) ? base + 0x17 : base + 4];
    unsigned w = 1;
    if (spmctl & 1u) {
        const std::uint32_t cs = base + ((n & 1) ? 9 : 5);
        w = popcount32(dm[cs]) + popcount32(dm[cs + 1]) +
            popcount32(dm[cs + 2]) + popcount32(dm[cs + 3]);
        if (!w) w = 1;
    }
    sport_words[n] = w;
    if (sport_dma[n][0].active || sport_dma[n][1].active) {
        active_sport_mask |= static_cast<std::uint8_t>(1u << n);
    } else {
        active_sport_mask &= static_cast<std::uint8_t>(~(1u << n));
    }
}

void SharcCore::sport_load_tcb(unsigned n, unsigned ch, std::uint32_t cp) {
    SportDma& d = sport_dma[n][ch];
    const std::uint32_t a = internal_addr(cp);
    d.ii = internal_addr(dm[a]);
    d.im = dm[a - 1];
    d.c = dm[a - 2];
    d.cp = dm[a - 3];
    d.active = d.c != 0;
    const std::uint32_t b = sport_dma_base(n, ch);
    dm[b + 0] = d.ii & 0x7FFFF;
    dm[b + 1] = d.im;
    dm[b + 2] = d.c;
    if (sport_log) {
        std::fprintf(stderr,
                     "[sport] SP%u%c TCB@%05x: II=%05x IM=%d C=%u CP=%05x%s\n",
                     n, ch ? 'B' : 'A', a, d.ii,
                     static_cast<int>(d.im), d.c, d.cp & 0x7FFFF,
                     (d.cp & 0x80000) ? " PCI" : "");
    }
    update_sport_words(n);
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
    update_sport_words(n);
}

void SharcCore::iop_write(std::uint32_t addr, std::uint32_t value) {
    if (addr == 0x1003) {
        spi_txshift = value;
        spi_tx_full = true;
        spi_tx.push_back(value);
        if (spi_log)
            std::fprintf(stderr, "[spi] TXSPI <= %08x (%zu total)\n", value,
                         spi_tx.size());
        return;
    }
    if (addr == 0x1000 && (value & (3u << 18))) {
        if (value & (1u << 18)) spi_tx_full = false;
        if (value & (1u << 19)) spi_rx.clear();
        dm[0x1000] = value & ~(3u << 18);
        return;
    }
    if (addr == 0x1826) {
        if (ep0_pending) {
            // Never silently drop an in-flight FX delay-line DMA / P9I interrupt.
            ep0_pending = false;
            run_ep_dma(ep0_dmac, ep0_cp);
            raise_interrupt(20);
        }
        if (dm[0x180B] & 1u) {
            ep0_dmac = dm[0x180B];
            ep0_cp = value & 0x7FFFFu;
            ep0_due_step = steps + 24;
            ep0_pending = true;
        }
        return;
    }
    if (addr == 0x1836) {
        if (ep0_pending) {
            // Complete pending EP0 SDRAM read before EP1 writes delay-line SDRAM.
            ep0_pending = false;
            run_ep_dma(ep0_dmac, ep0_cp);
            raise_interrupt(20);
        }
        if (dm[0x180C] & 1u) {
            run_ep_dma(dm[0x180C], value & 0x7FFFFu);
        }
        return;
    }
    for (unsigned n = 0; n < 8; ++n) {
        const std::uint32_t base = sport_base(n);
        if (addr >= base && addr < base + 0x80u) {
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
            update_sport_words(n);
        }
    }
}

void SharcCore::run_ep_dma(std::uint32_t dmac, std::uint32_t cp) {
    if (!(dmac & 1u)) return;
    const bool tran_write = (dmac & 2u) != 0;
    const bool dlm = (dmac & (1u << 9)) != 0;
    if (sdram.empty()) sdram.assign(kSdramWords, 0);

    for (unsigned chain = 0; chain < 64 && cp != 0; ++chain) {
        const std::uint32_t tcb_end = 0x80000u | (cp & 0x7FFFFu);
        if (tcb_end < 9) break;
        const std::uint32_t base = tcb_end - 9;
        const std::uint32_t next_cp = read_dm(base + 0) & 0x7FFFFu;
        const std::uint32_t l = read_dm(base + 1);
        const std::uint32_t b = read_dm(base + 2);
        const std::uint32_t tp = read_dm(base + 3);
        const std::uint32_t tc = read_dm(base + 4);
        const std::int32_t em = static_cast<std::int32_t>(read_dm(base + 5));
        const std::uint32_t ei = read_dm(base + 6);
        const std::uint32_t ic = read_dm(base + 7);
        const std::int32_t im = static_cast<std::int32_t>(read_dm(base + 8));
        const std::uint32_t ii = read_dm(base + 9);

        if (dlm && l > 0 && tc > 0 && ic > 0 &&
            b >= kSdramBase && b < kSdramBase + kSdramWords) {
            std::uint32_t in_idx = ii;
            const std::int64_t l64 = static_cast<std::int64_t>(l);
            const std::int64_t ei_rel =
                static_cast<std::int64_t>(ei) - static_cast<std::int64_t>(b);
            for (std::uint32_t t = 0; t < tc; ++t) {
                const std::int32_t tap_off = static_cast<std::int32_t>(read_dm(tp + t));
                for (std::uint32_t k = 0; k < ic; ++k) {
                    std::int64_t pos =
                        (ei_rel + static_cast<std::int64_t>(tap_off) +
                         static_cast<std::int64_t>(k) * static_cast<std::int64_t>(em)) %
                        l64;
                    if (pos < 0) pos += l64;
                    const std::uint32_t ext_addr = b + static_cast<std::uint32_t>(pos);
                    if (ext_addr >= kSdramBase && ext_addr < kSdramBase + kSdramWords) {
                        if (tran_write) {
                            sdram[ext_addr - kSdramBase] = read_dm(in_idx);
                        } else {
                            write_dm(in_idx, sdram[ext_addr - kSdramBase]);
                        }
                    }
                    in_idx = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(in_idx) + im);
                }
            }
        }
        cp = next_cp;
    }
}

void SharcCore::sport_frame() {
    ++frames;
    auto* const saved_rd = prof_rd;
    auto* const saved_wr = prof_wr;
    prof_rd = prof_wr = nullptr;
    unsigned mask = active_sport_mask;
    while (mask) {
        const unsigned n = static_cast<unsigned>(__builtin_ctz(mask));
        mask &= mask - 1u;
        const SportDma& da = sport_dma[n][0];
        const SportDma& db = sport_dma[n][1];
        if (!da.active && !db.active) {
            active_sport_mask &= static_cast<std::uint8_t>(~(1u << n));
            continue;
        }

        const std::uint32_t base = sport_base(n);
        const std::uint32_t spctl = dm[base + (n & 1)];
        const bool tx = (spctl & (1u << 25)) != 0;
        const unsigned words = sport_words[n];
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
            dm[b + 0] = d.ii & 0x7FFFF;
            dm[b + 2] = d.c;
        }
        if (!da.active && !db.active) {
            active_sport_mask &= static_cast<std::uint8_t>(~(1u << n));
        }
    }
    prof_rd = saved_rd;
    prof_wr = saved_wr;
}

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
        case 0xB: return px >> 32;
        case 0xC: return px & 0xFFFFFFFFull;
        case 0xD: return px >> 32;
        case 0xE: return tperiod;
        case 0xF: return tcount;
        default: return 0;
        }
    case 7:
        switch (idx) {
        case 0: return ustat[0];
        case 1: return ustat[1];
        case 2: return mode1;
        case 3: return mmask;
        case 4: return mode2;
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
    case 4:
        breg[idx] = static_cast<std::uint32_t>(value);
        ireg[idx] = static_cast<std::uint32_t>(value);
        break;
    case 5: s[idx] = value; break;
    case 6:
        switch (idx) {
        case 4:
            if (pcstack.empty())
                pcstack.push_back(static_cast<std::uint32_t>(value));
            else
                pcstack.back() = static_cast<std::uint32_t>(value);
            break;
        case 0xB:
            px = (value & 0xFFFFFFFFull) << 32;
            break;
        case 0xC:
            px = (px & 0xFFFFFFFF00000000ull) | (value & 0xFFFFFFFFull);
            break;
        case 0xD:
            px = (px & 0xFFFFFFFFull) | ((value & 0xFFFFFFFFull) << 32);
            break;
        case 0xE:
            tperiod = static_cast<std::uint32_t>(value);
            break;
        case 0xF:
            tcount = static_cast<std::uint32_t>(value);
            break;
        default: break;
        }
        break;
    case 7:
        switch (idx) {
        case 0: ustat[0] = static_cast<std::uint32_t>(value); break;
        case 1: ustat[1] = static_cast<std::uint32_t>(value); break;
        case 2: set_mode1(static_cast<std::uint32_t>(value)); break;
        case 3: mmask = static_cast<std::uint32_t>(value); break;
        case 4: mode2 = static_cast<std::uint32_t>(value); break;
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

// ---------------------------------------------------------------------------
// Condition codes

bool SharcCore::cond_true_with_astat(unsigned cond,
                                     std::uint32_t astat_v) const {
    if (cond == 0x1F) return true;
    const bool az = (astat_v & 0x01) != 0;
    const bool av = (astat_v & 0x02) != 0;
    const bool an = (astat_v & 0x04) != 0;
    const bool ac = (astat_v & 0x08) != 0;
    const bool lt = an != av;
    const bool mn = (astat_v & (1u << 6)) != 0;
    const bool mv = (astat_v & (1u << 7)) != 0;
    const bool sv = (astat_v & (1u << 11)) != 0;
    const bool sz = (astat_v & (1u << 12)) != 0;
    const bool btf = (astat_v & (1u << 18)) != 0;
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
    case 0x9: v = (flags & 1u) != 0; break;
    case 0xA: v = (flags & 2u) != 0; break;
    case 0xB: v = (flags & 4u) != 0; break;
    case 0xC: v = (flags & 8u) != 0; break;
    case 0xD: v = btf; break;
    case 0xE: v = false; break;
    default:
        if (cond == 0x0F)
            return loops.empty() ? false : loops.back().count != 1;
        return true;
    }
    return (cond & 0x10) ? !v : v;
}

bool SharcCore::cond_true(unsigned cond) const {
    return cond_true_with_astat(cond, astat);
}

// ---------------------------------------------------------------------------
// Compute engine (templated over PEx vs PEy so SIMD executes with ZERO swaps)

template <bool PeY>
bool SharcCore::compute_lane(std::uint64_t inst, std::string* desc) {
    std::uint64_t* const rf = PeY ? s : r;
    std::uint32_t& st = PeY ? astaty : astat;
    MrAcc& mf = PeY ? msf : mrf;
    MrAcc& mb = PeY ? msb : mrb;

    const unsigned cu = static_cast<unsigned>((inst >> 20) & 7);
    const unsigned op = static_cast<unsigned>((inst >> 12) & 0xFF);
    const unsigned rn = static_cast<unsigned>((inst >> 8) & 0xF);
    const unsigned rx = static_cast<unsigned>((inst >> 4) & 0xF);
    const unsigned ry = static_cast<unsigned>(inst & 0xF);

    const std::uint32_t x32 = static_cast<std::uint32_t>(rf[rx]);
    const std::uint32_t y32 = static_cast<std::uint32_t>(rf[ry]);

    auto set_r = [&](std::uint64_t v) { rf[rn] = v & 0xFFFFFFFFFFull; };
    auto alu_flags = [&](std::uint32_t v, bool ac = false, bool av = false) {
        st &= ~0x0Fu;
        if (v == 0) st |= 0x01;
        if (av) st |= 0x02;
        if (v & 0x80000000u) st |= 0x04;
        if (ac) st |= 0x08;
    };
    auto add_flags = [&](std::uint32_t x, std::uint32_t y, std::uint32_t c) {
        const std::uint64_t w = static_cast<std::uint64_t>(x) + y + c;
        const std::uint32_t v = static_cast<std::uint32_t>(w);
        alu_flags(v, (w >> 32) != 0, (((x ^ v) & (y ^ v)) >> 31) != 0);
        return v;
    };
    auto fflags = [&](float v) {
        st &= ~0x0Fu;
        if (v == 0.0f) st |= 0x01;
        if (std::isinf(v)) st |= 0x02;
        if (std::signbit(v) && v != 0.0f) st |= 0x04;
    };
    auto set_f = [&](float v) {
        std::uint32_t u;
        std::memcpy(&u, &v, 4);
        set_r(u);
        fflags(v);
    };

    if (cu >= 6) {
        const unsigned rs = static_cast<unsigned>((inst >> 16) & 0xF);
        const unsigned rm = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned xm = static_cast<unsigned>((inst >> 6) & 3);
        const unsigned ym = 4 + static_cast<unsigned>((inst >> 4) & 3);
        const unsigned xa = 8 + static_cast<unsigned>((inst >> 2) & 3);
        const unsigned ya = 12 + static_cast<unsigned>(inst & 3);
        if (cu == 7) {
            float fxm = 0, fym = 0, fxa = 0, fya = 0;
            const std::uint32_t xmu = static_cast<std::uint32_t>(rf[xm]);
            const std::uint32_t ymu = static_cast<std::uint32_t>(rf[ym]);
            const std::uint32_t xau = static_cast<std::uint32_t>(rf[xa]);
            const std::uint32_t yau = static_cast<std::uint32_t>(rf[ya]);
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
            rf[rm] = pu;
            rf[ra] = su;
            rf[rs] = du;
            st &= ~((1u << 6) | (1u << 7) | 0x0Fu);
            if (std::signbit(prod) && prod != 0.0f) st |= 1u << 6;
            if (std::isinf(prod)) st |= 1u << 7;
            if (sum == 0.0f || dif == 0.0f) st |= 0x01u;
            if (std::isinf(sum) || std::isinf(dif)) st |= 0x02u;
            if ((std::signbit(sum) && sum != 0.0f) ||
                (std::signbit(dif) && dif != 0.0f)) {
                st |= 0x04u;
            }
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[96];
                std::snprintf(b, sizeof(b),
                              "F%u=F%u*F%u; F%u=F%u+F%u; F%u=F%u-F%u", rm, xm,
                              ym, ra, xa, ya, rs, xa, ya);
                *desc = b;
            }
            return true;
        }
        const std::uint32_t xmu = static_cast<std::uint32_t>(rf[xm]);
        const std::uint32_t ymu = static_cast<std::uint32_t>(rf[ym]);
        const std::uint32_t xau = static_cast<std::uint32_t>(rf[xa]);
        const std::uint32_t yau = static_cast<std::uint32_t>(rf[ya]);
        const std::int64_t prod =
            static_cast<std::int64_t>(static_cast<std::int32_t>(xmu)) *
            static_cast<std::int32_t>(ymu);
        bool mv = false, mn = false;
        rf[rm] = ssfr_round32(xmu, ymu, prod, mv, mn);
        const std::uint64_t sum_w = static_cast<std::uint64_t>(xau) + yau;
        const std::uint32_t sum_v = static_cast<std::uint32_t>(sum_w);
        const std::uint32_t ny = ~yau;
        const std::uint64_t dif_w = static_cast<std::uint64_t>(xau) + ny + 1u;
        const std::uint32_t dif_v = static_cast<std::uint32_t>(dif_w);
        rf[ra] = sum_v;
        rf[rs] = dif_v;
        st &= ~((1u << 6) | (1u << 7) | 0x0Fu);
        if (mn) st |= 1u << 6;
        if (mv) st |= 1u << 7;
        const bool az = (sum_v == 0 || dif_v == 0);
        const bool av = ((((xau ^ sum_v) & (yau ^ sum_v)) >> 31) != 0) ||
                        ((((xau ^ dif_v) & (ny ^ dif_v)) >> 31) != 0);
        const bool an = ((sum_v | dif_v) & 0x80000000u) != 0;
        const bool ac = ((sum_w >> 32) != 0) || ((dif_w >> 32) != 0);
        if (az) st |= 0x01u;
        if (av) st |= 0x02u;
        if (an) st |= 0x04u;
        if (ac) st |= 0x08u;
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[96];
            std::snprintf(b, sizeof(b),
                          "R%u=R%u*R%u; R%u=R%u+R%u; R%u=R%u-R%u", rm, xm, ym,
                          ra, xa, ya, rs, xa, ya);
            *desc = b;
        }
        return true;
    }

    if (cu >= 4) {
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
        if (cop >= 0x18) {
            float fxm = 0, fym = 0, fxa = 0, fya = 0;
            const std::uint32_t xmu = static_cast<std::uint32_t>(rf[xm]);
            const std::uint32_t ymu = static_cast<std::uint32_t>(rf[ym]);
            const std::uint32_t xau = static_cast<std::uint32_t>(rf[xa]);
            const std::uint32_t yau = static_cast<std::uint32_t>(rf[ya]);
            std::memcpy(&fxm, &xmu, 4);
            std::memcpy(&fym, &ymu, 4);
            std::memcpy(&fxa, &xau, 4);
            std::memcpy(&fya, &yau, 4);
            const float prod = fxm * fym;
            float fa = 0;
            bool fix_ovf = false;
            std::uint32_t fix_uv = 0;
            switch (cop) {
            case 0x18: fa = fxa + fya; break;
            case 0x19: fa = fxa - fya; break;
            case 0x1A:
                fa = std::ldexp(static_cast<float>(static_cast<std::int32_t>(xau)),
                                static_cast<std::int32_t>(yau));
                break;
            case 0x1C: fa = (fxa + fya) * 0.5f; break;
            case 0x1D: fa = fxa < 0 ? -fxa : fxa; break;
            case 0x1E: fa = fxa > fya ? fxa : fya; break;
            case 0x1F: fa = fxa < fya ? fxa : fya; break;
            case 0x1B: {
                const double q = std::nearbyint(std::ldexp(
                    static_cast<double>(fxa), static_cast<std::int32_t>(yau)));
                fix_ovf = q > 2147483647.0 || q < -2147483648.0;
                const double cl = q > 2147483647.0 ? 2147483647.0
                                : q < -2147483648.0 ? -2147483648.0 : q;
                const std::int32_t iv = static_cast<std::int32_t>(cl);
                fix_uv = static_cast<std::uint32_t>(iv);
                std::memcpy(&fa, &iv, 4);
                break;
            }
            default:
                if (desc) {
                    char b[64];
                    std::snprintf(b, sizeof(b),
                                  "mf float cop 0x%02x unsupported", cop);
                    *desc = b;
                }
                return false;
            }
            std::uint32_t pu = 0, au = 0;
            std::memcpy(&pu, &prod, 4);
            std::memcpy(&au, &fa, 4);
            rf[rm] = pu;
            rf[ra] = au;
            st &= ~((1u << 6) | (1u << 7) | 0x0Fu);
            if (std::signbit(prod) && prod != 0.0f) st |= 1u << 6;
            if (std::isinf(prod)) st |= 1u << 7;
            if (cop == 0x1B) {
                if (fix_uv == 0) st |= 0x01u;
                if (fix_ovf) st |= 0x02u;
                if (fix_uv & 0x80000000u) st |= 0x04u;
            } else {
                if (fa == 0.0f) st |= 0x01u;
                if (std::isinf(fa)) st |= 0x02u;
                if (std::signbit(fa) && fa != 0.0f) st |= 0x04u;
            }
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[96];
                std::snprintf(b, sizeof(b),
                              "F%u = F%u*F%u; F%u = alu(F%u,F%u) [mf 0x%02x]",
                              rm, xm, ym, ra, xa, ya, cop);
                *desc = b;
            }
            return true;
        }
        const std::uint32_t xmu = static_cast<std::uint32_t>(rf[xm]);
        const std::uint32_t ymu = static_cast<std::uint32_t>(rf[ym]);
        const std::uint32_t xau = static_cast<std::uint32_t>(rf[xa]);
        const std::uint32_t yau = static_cast<std::uint32_t>(rf[ya]);
        const std::int64_t prod =
            static_cast<std::int64_t>(static_cast<std::int32_t>(xmu)) *
            static_cast<std::int32_t>(ymu);
        const std::int64_t pp =
            static_cast<std::int64_t>(static_cast<std::uint64_t>(prod) << 1);
        bool mn = false, mv = false;
        switch (mul_kind) {
        case 0x01:
            rf[rm] = ssfr_round32(xmu, ymu, prod, mv, mn);
            break;
        case 0x02:
            mr_add(mf, pp);
            mn = (mf.hi < 0);
            mv = (mf.hi != static_cast<std::int16_t>((mf.lo >> 63) ? -1 : 0));
            break;
        case 0x03: {
            MrAcc t = mf;
            mr_add(t, pp);
            rf[rm] = static_cast<std::uint32_t>(t.lo >> 32);
            mn = (t.hi < 0);
            mv = (t.hi != static_cast<std::int16_t>((t.lo >> 63) ? -1 : 0));
            break;
        }
        case 0x04:
            mr_sub(mf, pp);
            mn = (mf.hi < 0);
            mv = (mf.hi != static_cast<std::int16_t>((mf.lo >> 63) ? -1 : 0));
            break;
        case 0x05: {
            MrAcc t = mf;
            mr_sub(t, pp);
            rf[rm] = static_cast<std::uint32_t>(t.lo >> 32);
            mn = (t.hi < 0);
            mv = (t.hi != static_cast<std::int16_t>((t.lo >> 63) ? -1 : 0));
            break;
        }
        default:
            if (desc) {
                char b[64];
                std::snprintf(b, sizeof(b), "mf cop 0x%02x unsupported", cop);
                *desc = b;
            }
            return false;
        }
        bool az = false, av = false, an = false, ac = false;
        switch (alu_sel) {
        case 0: {
            const std::uint64_t w = static_cast<std::uint64_t>(xau) + yau;
            const std::uint32_t v = static_cast<std::uint32_t>(w);
            rf[ra] = v;
            az = (v == 0);
            av = (((xau ^ v) & (yau ^ v)) >> 31) != 0;
            an = (v & 0x80000000u) != 0;
            ac = (w >> 32) != 0;
            break;
        }
        case 1: {
            const std::uint32_t ny = ~yau;
            const std::uint64_t w = static_cast<std::uint64_t>(xau) + ny + 1u;
            const std::uint32_t v = static_cast<std::uint32_t>(w);
            rf[ra] = v;
            az = (v == 0);
            av = (((xau ^ v) & (ny ^ v)) >> 31) != 0;
            an = (v & 0x80000000u) != 0;
            ac = (w >> 32) != 0;
            break;
        }
        case 2: {
            const std::uint64_t w = static_cast<std::uint64_t>(xau) + yau;
            const std::uint32_t v = static_cast<std::uint32_t>(w >> 1);
            rf[ra] = v;
            az = (v == 0);
            an = (v & 0x80000000u) != 0;
            ac = (w >> 32) != 0;
            break;
        }
        default: break;
        }
        st &= ~((1u << 6) | (1u << 7) | 0x0Fu);
        if (mn) st |= 1u << 6;
        if (mv) st |= 1u << 7;
        if (az) st |= 0x01u;
        if (av) st |= 0x02u;
        if (an) st |= 0x04u;
        if (ac) st |= 0x08u;
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[96];
            std::snprintf(b, sizeof(b),
                          "R%u = m(R%u*R%u); R%u = alu(R%u,R%u) [mf 0x%02x]",
                          rm, xm, ym, ra, xa, ya, cop);
            *desc = b;
        }
        return true;
    }

    if (cu == 1) {
        if (op == 0x30) {
            float fx = 0.0f, fy = 0.0f;
            std::memcpy(&fx, &x32, 4);
            std::memcpy(&fy, &y32, 4);
            const float p = fx * fy;
            std::uint32_t u;
            std::memcpy(&u, &p, 4);
            set_r(u);
            st &= ~((1u << 6) | (1u << 7));
            if (std::signbit(p) && p != 0.0f) st |= 1u << 6;
            if (std::isinf(p)) st |= 1u << 7;
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "F%u = F%u * F%u", rn, rx, ry);
                *desc = b;
            }
            return true;
        }
        const bool b7 = (op & 0x80) != 0;
        const bool b6 = (op & 0x40) != 0;
        if (!b7 && !b6) {
            if (op == 0x14) {
                mf = {};
                if (desc) *desc = "MRF = 0";
                return true;
            }
            if (op == 0x16) {
                mb = {};
                if (desc) *desc = "MRB = 0";
                return true;
            }
            if ((op & 0x0C) == 0x00) {
                const bool use_b = (op & 2) != 0;
                const MrAcc& src = use_b ? mb : mf;
                if (op == 0x00 || op == 0x02) {
                    set_r(static_cast<std::uint32_t>(src.lo >> 32));
                    if (desc) *desc = use_b ? ("R" + std::to_string(rn) + " = MRB")
                                            : ("R" + std::to_string(rn) + " = MRF");
                } else {
                    set_r(mr_sat_mr1(src));
                    if (desc) {
                        char b[48];
                        std::snprintf(b, sizeof(b), "R%u = SAT %s", rn,
                                      use_b ? "MRB" : "MRF");
                        *desc = b;
                    }
                }
                return true;
            }
            if ((op & 0xF8) == 0x18) {
                const bool use_b = (op & 2) != 0;
                MrAcc& tgt = use_b ? mb : mf;
                const MrAcc rounded = mr_rounded(tgt);
                if (op & 0x04) {
                    tgt.lo = rounded.lo & 0xFFFFFFFF00000000ull;
                    tgt.hi = rounded.hi;
                    if (desc) *desc = use_b ? "MRB = RND MRB" : "MRF = RND MRF";
                } else {
                    set_r(static_cast<std::uint32_t>(rounded.lo >> 32));
                    if (desc) {
                        char b[48];
                        std::snprintf(b, sizeof(b), "R%u = RND %s", rn,
                                      use_b ? "MRB" : "MRF");
                        *desc = b;
                    }
                }
                return true;
            }
            if (desc) {
                char b[48];
                std::snprintf(b, sizeof(b), "mult op 0x%02x unsupported", op);
                *desc = b;
            }
            return false;
        }
        const bool frac = (op & 0x08) != 0;
        const unsigned flavor = (op >> 1) & 3;
        std::uint32_t res_out = 0;
        bool wrote_rn = false;
        exec_fixed_mult(op, x32, y32, mf, mb, st, true, res_out, wrote_rn);
        if (wrote_rn) set_r(res_out);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48];
            const bool use_b = (flavor == 1 || flavor == 3);
            if (!b7 && b6) {
                if (flavor == 0) {
                    std::snprintf(b, sizeof(b), "R%u = R%u * R%u%s", rn, rx, ry,
                                  frac ? " (F)" : " (I)");
                } else {
                    std::snprintf(b, sizeof(b), "%s = R%u * R%u",
                                  flavor == 2 ? "MRB" : "MRF", rx, ry);
                }
            } else {
                const char* acc_nm = use_b ? "MRB" : "MRF";
                const char* sign_ch = !b6 ? "+" : "-";
                if (flavor < 2) {
                    std::snprintf(b, sizeof(b), "R%u = %s %s R%u*R%u", rn,
                                  acc_nm, sign_ch, rx, ry);
                } else {
                    std::snprintf(b, sizeof(b), "%s %s= R%u*R%u", acc_nm,
                                  sign_ch, rx, ry);
                }
            }
            *desc = b;
        }
        return true;
    }

    // Shared shifter helper (also handles shifter opcodes emitted with ALU CU)
    auto try_shifter = [&]() -> int {
        const std::int32_t sh = static_cast<std::int32_t>(y32);
        switch (op) {
        case 0x00:
        case 0x20:
        case 0x04:
        case 0x24:
        case 0x08: {
            if (op != 0x20 && cu != 2) return 0;
            set_r(exec_basic_shift(op, x32, sh, static_cast<std::uint32_t>(rf[rn]),
                                   st, true));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                const char* kind = (op == 0x08) ? "ROT"
                                 : (op == 0x04 || op == 0x24) ? "ASHIFT"
                                                              : "LSHIFT";
                const char* assign = (op == 0x20 || op == 0x24) ? "|=" : "=";
                if (op == 0x08) {
                    std::snprintf(b, sizeof(b), "R%u = ROT R%u BY R%u", rn, rx, ry);
                } else {
                    std::snprintf(b, sizeof(b), "R%u %s R%u %s R%u", rn, assign,
                                  rx, kind, ry);
                }
                *desc = b;
            }
            return 1;
        }
        case 0xC0:
        case 0xC4:
        case 0xC8: {
            const unsigned bit = static_cast<unsigned>(sh) & 31;
            std::uint32_t v = x32;
            if (op == 0xC0) v |= (1u << bit);
            else if (op == 0xC4) v &= ~(1u << bit);
            else v ^= (1u << bit);
            set_r(v);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "R%u = B%s R%u BY %u", rn,
                              op == 0xC0 ? "SET" : op == 0xC4 ? "CLR" : "TGL",
                              rx, bit);
                *desc = b;
            }
            return 1;
        }
        case 0xCC: {
            const unsigned bit = static_cast<unsigned>(sh) & 31;
            st &= ~((1u << 12) | (1u << 13));
            if (!(x32 & (1u << bit))) st |= 1u << 12;
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "BTST R%u BY %u", rx, bit);
                *desc = b;
            }
            return 1;
        }
        case 0x80:
        case 0x84: {
            if (op == 0x84 && cu == 2) return 0;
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
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "R%u = EXP R%u", rn, rx);
                *desc = b;
            }
            return 1;
        }
        case 0x88: {
            const std::uint32_t z =
                x32 == 0 ? 32u : static_cast<unsigned>(__builtin_clz(x32));
            set_r(z);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "R%u = LEFTZ R%u", rn, rx);
                *desc = b;
            }
            return 1;
        }
        case 0x8C: {
            int z = 31;
            if (x32 == 0xFFFFFFFFu) {
                z = 31;
            } else {
                for (int i = 31; i >= 0; --i) {
                    if (x32 & (1u << i)) { z = 30 - i; break; }
                }
            }
            set_r(static_cast<std::uint32_t>(z));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "R%u = LEFTO R%u", rn, rx);
                *desc = b;
            }
            return 1;
        }
        case 0x40:
            if (cu == 0) return 0; // ALU AND has priority when CU == 0
            [[fallthrough]];
        case 0x48:
        case 0x44:
        case 0x4C:
        case 0x64:
        case 0x6C: {
            const unsigned pos = y32 & 0x3Fu;
            const unsigned len = (y32 >> 6) & 0x3Fu;
            const std::uint32_t v = exec_fext_fdep(
                op, x32, pos, len, static_cast<std::uint32_t>(rf[rn]), st);
            set_r(v);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[64];
                std::snprintf(b, sizeof(b), "R%u %s %s R%u BY R%u", rn,
                              (op == 0x64 || op == 0x6C) ? "|=" : "=",
                              (op == 0x40 || op == 0x48) ? "FEXT" : "FDEP", rx,
                              ry);
                *desc = b;
            }
            return 1;
        }
        default:
            return 0;
        }
    };

    if (cu == 2) {
        if (try_shifter()) return true;
        if (desc) {
            char b[48];
            std::snprintf(b, sizeof(b), "shifter op 0x%02x unsupported", op);
            *desc = b;
        }
        return false;
    }

    // ---- ALU (cu == 0) ----
    if ((op & 0xF0) == 0x70 || (op & 0xF0) == 0xF0) {
        const unsigned rs = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned dx = static_cast<unsigned>((inst >> 4) & 0xF);
        const unsigned dy = static_cast<unsigned>(inst & 0xF);
        const std::uint32_t dxu = static_cast<std::uint32_t>(rf[dx]);
        const std::uint32_t dyu = static_cast<std::uint32_t>(rf[dy]);
        if ((op & 0xF0) == 0xF0) {
            float fdx = 0, fdy = 0;
            std::memcpy(&fdx, &dxu, 4);
            std::memcpy(&fdy, &dyu, 4);
            std::uint32_t su = 0, au = 0;
            const float sum = fdx + fdy, dif = fdx - fdy;
            std::memcpy(&su, &sum, 4);
            std::memcpy(&au, &dif, 4);
            rf[ra] = su;
            rf[rs] = au;
            st &= ~0x0Fu;
            if (sum == 0.0f || dif == 0.0f) st |= 0x01u;
            if (std::isinf(sum) || std::isinf(dif)) st |= 0x02u;
            if ((std::signbit(sum) && sum != 0.0f) ||
                (std::signbit(dif) && dif != 0.0f)) {
                st |= 0x04u;
            }
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[64];
                std::snprintf(b, sizeof(b), "F%u=F%u+F%u; F%u=F%u-F%u", ra, dx,
                              dy, rs, dx, dy);
                *desc = b;
            }
        } else {
            const std::uint64_t sum_w = static_cast<std::uint64_t>(dxu) + dyu;
            const std::uint32_t sum_v = static_cast<std::uint32_t>(sum_w);
            const std::uint32_t ny = ~dyu;
            const std::uint64_t dif_w = static_cast<std::uint64_t>(dxu) + ny + 1u;
            const std::uint32_t dif_v = static_cast<std::uint32_t>(dif_w);
            rf[ra] = sum_v;
            rf[rs] = dif_v;
            const bool az = (sum_v == 0 || dif_v == 0);
            const bool av = ((((dxu ^ sum_v) & (dyu ^ sum_v)) >> 31) != 0) ||
                            ((((dxu ^ dif_v) & (ny ^ dif_v)) >> 31) != 0);
            const bool an = ((sum_v | dif_v) & 0x80000000u) != 0;
            const bool ac = ((sum_w >> 32) != 0) || ((dif_w >> 32) != 0);
            st &= ~0x0Fu;
            if (az) st |= 0x01u;
            if (av) st |= 0x02u;
            if (an) st |= 0x04u;
            if (ac) st |= 0x08u;
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[64];
                std::snprintf(b, sizeof(b), "R%u=R%u+R%u; R%u=R%u-R%u", ra, dx,
                              dy, rs, dx, dy);
                *desc = b;
            }
        }
        return true;
    }

    if (!(op & 0x80)) {
        switch (op) {
        case 0x00:
            if (__builtin_expect(desc != nullptr, 0)) *desc = "(no compute)";
            return true;
        case 0x0A:
        case 0x0B: {
            const bool eq = x32 == y32;
            const bool lt = op == 0x0A
                ? static_cast<std::int32_t>(x32) < static_cast<std::int32_t>(y32)
                : x32 < y32;
            st &= ~0x0Fu;
            if (eq) st |= 0x01;
            if (lt) st |= 0x04;
            st = (st & 0x00FFFFFFu) | ((st >> 1) & 0x7F000000u) |
                 ((!eq && !lt) ? 0x80000000u : 0u);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48];
                std::snprintf(b, sizeof(b), "COMP(R%u,R%u) %s", rx, ry,
                              eq ? "eq" : "ne");
                *desc = b;
            }
            return true;
        }
        case 0x01:
            set_r(add_flags(x32, y32, 0));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u + R%u", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x02:
            set_r(add_flags(x32, ~y32, 1));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u - R%u", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x05:
            set_r(add_flags(x32, y32, (st & 0x08) ? 1u : 0u));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u + R%u + CI", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x06:
            set_r(add_flags(x32, ~y32, (st & 0x08) ? 1u : 0u));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[64]; std::snprintf(b, sizeof(b), "R%u = R%u - R%u + CI - 1", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x09: {
            const std::uint64_t w = static_cast<std::uint64_t>(x32) + y32;
            const std::uint32_t v = static_cast<std::uint32_t>(w >> 1);
            set_r(v);
            alu_flags(v, (w >> 32) != 0);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = (R%u + R%u)/2", rn, rx, ry); *desc = b;
            }
            return true;
        }
        case 0x21:
            set_r(x32);
            alu_flags(x32);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = PASS R%u", rn, rx); *desc = b;
            }
            return true;
        case 0x22:
            set_r(add_flags(~x32, 0, 1));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = -R%u", rn, rx); *desc = b;
            }
            return true;
        case 0x25:
            set_r(add_flags(x32, 0, (st & 0x08) ? 1u : 0u));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u + CI", rn, rx); *desc = b;
            }
            return true;
        case 0x26:
            set_r(add_flags(x32, 0xFFFFFFFFu, (st & 0x08) ? 1u : 0u));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u + CI - 1", rn, rx); *desc = b;
            }
            return true;
        case 0x29:
            set_r(add_flags(x32, 1, 0));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u + 1", rn, rx); *desc = b;
            }
            return true;
        case 0x2A:
            set_r(add_flags(x32, 0xFFFFFFFFu, 0));
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u - 1", rn, rx); *desc = b;
            }
            return true;
        case 0x30: {
            const std::int32_t v = static_cast<std::int32_t>(x32);
            const std::uint32_t a = v < 0 ? 0u - x32 : x32;
            set_r(a);
            alu_flags(a, false, x32 == 0x80000000u);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = ABS R%u", rn, rx); *desc = b;
            }
            return true;
        }
        case 0x40:
            set_r(x32 & y32);
            alu_flags(x32 & y32);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u AND R%u", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x41:
            set_r(x32 | y32);
            alu_flags(x32 | y32);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u OR R%u", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x42:
            set_r(x32 ^ y32);
            alu_flags(x32 ^ y32);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = R%u XOR R%u", rn, rx, ry); *desc = b;
            }
            return true;
        case 0x43:
            set_r(~x32);
            alu_flags(~x32);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = NOT R%u", rn, rx); *desc = b;
            }
            return true;
        case 0x61: {
            const std::uint32_t v = static_cast<std::int32_t>(x32) <
                                            static_cast<std::int32_t>(y32)
                                        ? x32
                                        : y32;
            set_r(v);
            alu_flags(v);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = MIN(R%u,R%u)", rn, rx, ry); *desc = b;
            }
            return true;
        }
        case 0x62: {
            const std::uint32_t v = static_cast<std::int32_t>(x32) >
                                            static_cast<std::int32_t>(y32)
                                        ? x32
                                        : y32;
            set_r(v);
            alu_flags(v);
            if (__builtin_expect(desc != nullptr, 0)) {
                char b[48]; std::snprintf(b, sizeof(b), "R%u = MAX(R%u,R%u)", rn, rx, ry); *desc = b;
            }
            return true;
        }
        default:
            if (try_shifter()) return true;
            if (desc) {
                char b[48];
                std::snprintf(b, sizeof(b), "alu op 0x%02x unsupported", op);
                *desc = b;
            }
            return false;
        }
    }

    // Float ALU (op >= 0x80)
    float fx = 0.0f, fy = 0.0f;
    std::memcpy(&fx, &x32, 4);
    std::memcpy(&fy, &y32, 4);

    switch (op) {
    case 0x81:
        set_f(fx + fy);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = F%u + F%u", rn, rx, ry); *desc = b;
        }
        return true;
    case 0x82:
        set_f(fx - fy);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = F%u - F%u", rn, rx, ry); *desc = b;
        }
        return true;
    case 0x89:
        set_f((fx + fy) * 0.5f);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = (F%u + F%u)/2", rn, rx, ry); *desc = b;
        }
        return true;
    case 0x91: {
        const float s0 = fx + fy;
        set_f(s0 < 0 ? -s0 : s0);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = ABS(F%u + F%u)", rn, rx, ry); *desc = b;
        }
        return true;
    }
    case 0x92: {
        const float d0 = fx - fy;
        set_f(d0 < 0 ? -d0 : d0);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = ABS(F%u - F%u)", rn, rx, ry); *desc = b;
        }
        return true;
    }
    case 0xA1:
        set_f(fx);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = PASS F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xA2:
        set_f(-fx);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = -F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xB0:
        set_f(fx < 0 ? -fx : fx);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = ABS F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xE1:
        set_f(fx < fy ? fx : fy);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = MIN(F%u,F%u)", rn, rx, ry); *desc = b;
        }
        return true;
    case 0xE2:
        set_f(fx > fy ? fx : fy);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = MAX(F%u,F%u)", rn, rx, ry); *desc = b;
        }
        return true;
    case 0xC9: {
        const double d = static_cast<double>(fx);
        const double q = (mode1 & (1u << 15)) ? std::trunc(d)
                                              : std::nearbyint(d);
        const bool ovf = q > 2147483647.0 || q < -2147483648.0;
        const double c = q > 2147483647.0 ? 2147483647.0
                       : q < -2147483648.0 ? -2147483648.0 : q;
        const std::uint32_t v =
            static_cast<std::uint32_t>(static_cast<std::int32_t>(c));
        set_r(v);
        alu_flags(v, false, ovf);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "R%u = FIX F%u", rn, rx); *desc = b;
        }
        return true;
    }
    case 0xCA:
        set_f(static_cast<float>(static_cast<std::int32_t>(x32)));
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = FLOAT R%u", rn, rx); *desc = b;
        }
        return true;
    case 0xDA:
        set_f(std::ldexp(static_cast<float>(static_cast<std::int32_t>(x32)),
                         static_cast<std::int32_t>(y32)));
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = FLOAT R%u BY R%u", rn, rx, ry); *desc = b;
        }
        return true;
    case 0xD9:
    case 0xDD: {
        const double v = std::ldexp(static_cast<double>(fx),
                                    static_cast<std::int32_t>(y32));
        const double q = (op == 0xD9) ? std::nearbyint(v) : std::trunc(v);
        const bool ovf = q > 2147483647.0 || q < -2147483648.0;
        const double c = q > 2147483647.0 ? 2147483647.0
                       : q < -2147483648.0 ? -2147483648.0 : q;
        const std::uint32_t res = static_cast<std::uint32_t>(static_cast<std::int32_t>(c));
        set_r(res);
        alu_flags(res, false, ovf);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48];
            std::snprintf(b, sizeof(b), "R%u = %s F%u BY R%u", rn,
                          op == 0xD9 ? "FIX" : "TRUNC", rx, ry);
            *desc = b;
        }
        return true;
    }
    case 0xCD: {
        const double q = std::trunc(static_cast<double>(fx));
        const bool ovf = q > 2147483647.0 || q < -2147483648.0;
        const double c = q > 2147483647.0 ? 2147483647.0
                       : q < -2147483648.0 ? -2147483648.0 : q;
        const std::uint32_t res = static_cast<std::uint32_t>(static_cast<std::int32_t>(c));
        set_r(res);
        alu_flags(res, false, ovf);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "R%u = TRUNC F%u", rn, rx); *desc = b;
        }
        return true;
    }
    case 0xA5:
        set_f(fx);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = RND F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xBD:
        set_f(std::ldexp(fx, static_cast<std::int32_t>(y32)));
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = SCALB F%u BY R%u", rn, rx, ry); *desc = b;
        }
        return true;
    case 0xAD:
        set_r(((x32 & 0x7FFFFFu) << 8) | 0x80000000u);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "R%u = MANT F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xC1: {
        bool ovf = false;
        const std::uint32_t v = exec_logb(fx, ovf);
        set_r(v);
        alu_flags(v, false, ovf);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "R%u = LOGB F%u", rn, rx); *desc = b;
        }
        return true;
    }
    case 0xC4:
        set_f(fx != 0.0f ? 1.0f / fx : 3.4e38f);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = RECIPS F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xC5:
        set_f(fx > 0.0f ? 1.0f / std::sqrt(fx) : 3.4e38f);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = RSQRTS F%u", rn, rx); *desc = b;
        }
        return true;
    case 0xE0:
        set_f(std::copysign(fx, fy));
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = F%u COPYSIGN F%u", rn, rx, ry); *desc = b;
        }
        return true;
    case 0xE3: {
        const float lim = fy < 0 ? -fy : fy;
        set_f(fx > lim ? lim : fx < -lim ? -lim : fx);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "F%u = CLIP F%u BY F%u", rn, rx, ry); *desc = b;
        }
        return true;
    }
    case 0x8A:
        st &= ~0x0Fu;
        if (fx == fy) st |= 0x01;
        if (fx < fy) st |= 0x04;
        st = (st & 0x00FFFFFFu) | ((st >> 1) & 0x7F000000u) |
             ((fx > fy) ? 0x80000000u : 0u);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48]; std::snprintf(b, sizeof(b), "COMP(F%u,F%u)", rx, ry); *desc = b;
        }
        return true;
    default:
        if (try_shifter()) return true;
        if (desc) {
            char b[48];
            std::snprintf(b, sizeof(b), "float alu op 0x%02x unsupported", op);
            *desc = b;
        }
        return false;
    }
}

template <bool PeY>
bool SharcCore::compute_imm_shift_lane(std::uint64_t inst, std::string* desc) {
    std::uint64_t* const rf = PeY ? s : r;
    std::uint32_t& st = PeY ? astaty : astat;

    const unsigned op6 = static_cast<unsigned>((inst >> 16) & 0x3F);
    const unsigned data = static_cast<unsigned>((inst >> 8) & 0xFF);
    const unsigned dataex = ((inst >> 45) & 7) == 4
                                ? static_cast<unsigned>((inst >> 27) & 0xF)
                                : static_cast<unsigned>((inst >> 24) & 0xF);
    const unsigned data12 = (dataex << 8) | data;
    const unsigned rn = static_cast<unsigned>((inst >> 4) & 0xF);
    const unsigned rx = static_cast<unsigned>(inst & 0xF);
    const std::int32_t sh = static_cast<std::int8_t>(data);
    const std::uint32_t x32 = static_cast<std::uint32_t>(rf[rx]);
    const unsigned o = op6 << 2;

    switch (o) {
    case 0x00:
    case 0x04:
    case 0x08:
    case 0x20:
    case 0x24: {
        rf[rn] = exec_basic_shift(o, x32, sh, static_cast<std::uint32_t>(rf[rn]),
                                  st, true);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[64];
            if (o == 0x08) {
                std::snprintf(b, sizeof(b), "R%u = ROT R%u BY %d", rn, rx, sh);
            } else {
                const char* kind = (o == 0x04 || o == 0x24) ? "ASHIFT" : "LSHIFT";
                const char* assign = (o == 0x20 || o == 0x24) ? "|=" : "=";
                std::snprintf(b, sizeof(b), "R%u %s R%u %s %d", rn, assign, rx,
                              kind, sh);
            }
            *desc = b;
        }
        return true;
    }
    case 0xC0:
    case 0xC4:
    case 0xC8: {
        const unsigned bit = data & 31;
        std::uint32_t v = x32;
        if (o == 0xC0) v |= 1u << bit;
        else if (o == 0xC4) v &= ~(1u << bit);
        else v ^= 1u << bit;
        rf[rn] = v;
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[64];
            std::snprintf(b, sizeof(b), "R%u = B%s R%u BY %u", rn,
                          o == 0xC0 ? "SET" : o == 0xC4 ? "CLR" : "TGL", rx,
                          bit);
            *desc = b;
        }
        return true;
    }
    case 0xCC: {
        const unsigned bit = data & 31;
        st &= ~((1u << 12) | (1u << 13));
        if (!(x32 & (1u << bit))) st |= 1u << 12;
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[48];
            std::snprintf(b, sizeof(b), "BTST R%u BY %u", rx, bit);
            *desc = b;
        }
        return true;
    }
    case 0x40:
    case 0x48:
    case 0x44:
    case 0x4C:
    case 0x64:
    case 0x6C: {
        const unsigned pos = data12 & 0x3F;
        const unsigned len = (data12 >> 6) & 0x3F;
        rf[rn] = exec_fext_fdep(
            o, x32, pos, len, static_cast<std::uint32_t>(rf[rn]), st);
        if (__builtin_expect(desc != nullptr, 0)) {
            char b[64];
            std::snprintf(b, sizeof(b), "R%u = %s R%u BY %u:%u", rn,
                          (o == 0x40 || o == 0x48) ? "FEXT" : "FDEP", rx, pos,
                          len);
            *desc = b;
        }
        return true;
    }
    default:
        if (desc) {
            char b[48];
            std::snprintf(b, sizeof(b), "imm shift op 0x%02x unsupported", o);
            *desc = b;
        }
        return false;
    }
}

bool SharcCore::compute_impl(std::uint64_t inst, std::string* desc) {
    return compute_lane<false>(inst, desc);
}

bool SharcCore::compute(std::uint64_t inst, std::string* desc) {
    return compute_lane<false>(inst, desc);
}

bool SharcCore::compute_imm_shift(std::uint64_t inst, std::string* desc) {
    return compute_imm_shift_lane<false>(inst, desc);
}

// ---------------------------------------------------------------------------
// Interrupts

void SharcCore::raise_interrupt(unsigned vec) {
    const int lb = lirptl_bit(vec);
    if (lb >= 0) lrptl |= 1u << lb;
    else if (vec < 32) irptl |= 1u << vec;
}

bool SharcCore::check_interrupts(std::string* trace) {
    if (__builtin_expect(!has_pending_interrupt(), 1)) return false;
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
        flush_step = steps;
        ++irq_depth;
        ++interrupts_taken;
        idle = false;
        if (__builtin_expect(trace != nullptr, 0)) {
            char b[96];
            std::snprintf(b, sizeof(b), "  >>> interrupt vec %u -> %06x",
                          vec, pc);
            *trace = b;
        }
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Pre-decode cache & core execution

void SharcCore::decode_word(std::uint64_t inst, DecodedInst& d) {
    d.raw = inst;
    const unsigned top3 = static_cast<unsigned>((inst >> 45) & 7);
    const unsigned sub5 = static_cast<unsigned>((inst >> 40) & 0x1F);
    d.sub = static_cast<std::uint8_t>(sub5);

    if (top3 == 0) {
        switch (sub5) {
        case 0x00:
            d.kind = ((inst >> 39) & 1) ? DK_IDLE : DK_NOP;
            return;
        case 0x01: d.kind = DK_T2; d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F); return;
        case 0x02: d.kind = DK_T6B; d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F); return;
        case 0x04: d.kind = DK_T7A; return;
        case 0x06:
        case 0x07:
            d.kind = DK_T8;
            d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F);
            d.b = static_cast<std::uint8_t>(
                (((inst >> 39) & 1) << 4) | (((inst >> 38) & 1) << 3) |
                (((inst >> 26) & 1) << 2) | (((inst >> 24) & 1) << 1) |
                (sub5 == 0x06 ? 1u : 0u));
            return;
        case 0x08:
        case 0x09:
            d.kind = DK_T9;
            d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F);
            d.b = static_cast<std::uint8_t>(
                (((inst >> 39) & 1) << 4) | (((inst >> 38) & 1) << 3) |
                (((inst >> 26) & 1) << 2) | (((inst >> 25) & 1) << 1) |
                ((inst >> 24) & 1));
            d.c = static_cast<std::uint8_t>(sub5 == 0x08 ? 1 : 0);
            return;
        case 0x0A:
        case 0x0B:
            d.kind = DK_T11;
            d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F);
            d.b = static_cast<std::uint8_t>(
                ((sub5 == 0x0B ? 1u : 0u) << 3) |
                (((inst >> 26) & 1) << 2) | (((inst >> 25) & 1) << 1));
            return;
        case 0x0C: d.kind = DK_T12A; return;
        case 0x0D: d.kind = DK_T12B; d.a = static_cast<std::uint8_t>((inst >> 32) & 0x7F); return;
        case 0x0E: d.kind = DK_T13A; d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F); return;
        case 0x0F: d.kind = DK_T17; d.a = static_cast<std::uint8_t>((inst >> 32) & 0x7F); return;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            d.kind = DK_T14;
            d.a = static_cast<std::uint8_t>((inst >> 32) & 0x7F);
            d.b = static_cast<std::uint8_t>(
                (((inst >> 41) & 1) << 1) | ((inst >> 40) & 1));
            return;
        case 0x14:
            d.kind = DK_T18;
            d.a = static_cast<std::uint8_t>((inst >> 37) & 7);
            d.b = static_cast<std::uint8_t>((inst >> 32) & 0xF);
            return;
        case 0x16: d.kind = DK_T19A; return;
        case 0x17: d.kind = DK_T20; d.a = static_cast<std::uint8_t>((inst >> 33) & 0x7F); return;
        default: d.kind = DK_UNSUPPORTED; return;
        }
    } else if (top3 == 1) {
        d.kind = DK_T1;
        d.a = static_cast<std::uint8_t>((inst >> 41) & 7);  // dmi
        d.b = static_cast<std::uint8_t>((inst >> 38) & 7);  // dmm
        d.c = static_cast<std::uint8_t>((inst >> 33) & 0xF); // dreg
        d.d = static_cast<std::uint8_t>((inst >> 30) & 7);  // pmi
        d.e = static_cast<std::uint8_t>((inst >> 27) & 7);  // pmm
        d.f = static_cast<std::uint8_t>((inst >> 23) & 0xF); // pdreg
        d.sub = static_cast<std::uint8_t>(
            (((inst >> 44) & 1) << 1) | ((inst >> 37) & 1)); // dmd | pmd
        return;
    } else if (top3 == 2) {
        d.kind = DK_T3;
        d.a = static_cast<std::uint8_t>((inst >> 41) & 7);   // i
        d.b = static_cast<std::uint8_t>((inst >> 38) & 7);   // m
        d.c = static_cast<std::uint8_t>((inst >> 33) & 0x1F); // cond
        d.d = static_cast<std::uint8_t>((inst >> 23) & 0x7F); // ureg
        d.sub = static_cast<std::uint8_t>(
            (((inst >> 44) & 1) << 2) | (((inst >> 32) & 1) << 1) |
            ((inst >> 31) & 1)); // u | g | d
        return;
    } else if (top3 == 3) {
        if (!((inst >> 44) & 1)) {
            d.kind = DK_T4A;
            d.a = static_cast<std::uint8_t>((inst >> 41) & 7);   // i_low
            d.b = static_cast<std::uint8_t>((inst >> 33) & 0x1F); // cond
            d.c = static_cast<std::uint8_t>((inst >> 27) & 0x3F); // data6
            d.d = static_cast<std::uint8_t>((inst >> 23) & 0xF);  // dreg
            d.sub = static_cast<std::uint8_t>(
                (((inst >> 40) & 1) << 2) | (((inst >> 39) & 1) << 1) |
                ((inst >> 38) & 1)); // g | d | u
        } else if (!((inst >> 43) & 1)) {
            d.kind = DK_T5A;
            d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F);
            d.b = static_cast<std::uint8_t>(
                (((inst >> 38) & 0x1F) << 2) | ((inst >> 31) & 3));
            d.c = static_cast<std::uint8_t>((inst >> 23) & 0x7F);
        } else {
            d.kind = DK_T5B;
            d.a = static_cast<std::uint8_t>((inst >> 33) & 0x1F);
            d.b = static_cast<std::uint8_t>((inst >> 38) & 0xF);
            d.c = static_cast<std::uint8_t>((inst >> 23) & 0xF);
        }
        return;
    } else if (top3 == 4 && !((inst >> 44) & 1)) {
        d.kind = DK_T6A;
        d.a = static_cast<std::uint8_t>((inst >> 41) & 7);
        d.b = static_cast<std::uint8_t>((inst >> 38) & 7);
        d.c = static_cast<std::uint8_t>((inst >> 33) & 0x1F);
        d.d = static_cast<std::uint8_t>((inst >> 23) & 0xF);
        d.sub = static_cast<std::uint8_t>(
            (((inst >> 32) & 1) << 1) | ((inst >> 31) & 1));
        return;
    } else if (top3 == 5) {
        d.kind = DK_T15A;
        d.a = static_cast<std::uint8_t>((inst >> 41) & 7);
        d.b = static_cast<std::uint8_t>((inst >> 32) & 0x7F);
        d.sub = static_cast<std::uint8_t>(
            (((inst >> 44) & 1) << 1) | ((inst >> 40) & 1));
        return;
    }
    d.kind = DK_UNSUPPORTED;
}

void SharcCore::decode_into(std::uint32_t, std::uint64_t inst,
                            DecodedInst& d) const {
    decode_word(inst, d);
}

const SharcCore::DecodedInst& SharcCore::fetch_decoded(std::uint32_t addr) const {
    if (in_ram48(addr)) ensure_pm_valid(addr);
    DecodedInst& d = decode_cache[addr - kDecodeBase];
    if (__builtin_expect(d.kind == DK_INVALID, 0)) {
        decode_into(addr, pm[addr], d);
    }
    return d;
}

template <bool Trace>
SharcCore::Result SharcCore::exec_inst(std::uint32_t pc_now,
                                       const DecodedInst* di,
                                       std::uint64_t inst,
                                       std::string* trace,
                                       bool& did_mem_write,
                                       bool& did_nonspin_ctrl) {
    cur_pc = pc_now;
    DecodedInst local_di;
    if (!di) {
        decode_into(pc_now, inst, local_di);
        di = &local_di;
    }

    char buf[256];
    Result result = Result::ok;
    constexpr bool tr = Trace;

    auto describe = [&](const char* what) {
        if (tr) {
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s", pc_now,
                          static_cast<unsigned long long>(inst), what);
        }
    };
    auto note_unknown = [&](std::uint64_t v) {
        unknown_ops[(static_cast<std::uint32_t>((v >> 20) & 7) << 8) |
                    static_cast<std::uint32_t>((v >> 12) & 0xFF)]++;
    };

    const bool at_loop_end = !loops.empty() && pc_now == loops.back().end;
    const std::size_t loop_idx = at_loop_end ? loops.size() - 1 : SIZE_MAX;

    auto pop_loop = [&]() {
        if (loops.empty()) return;
        const std::size_t idx = loops.back().pcs;
        if (pcstack.size() > idx) pcstack.resize(idx);
        loops.pop_back();
        refresh_cond_loop();
    };
    auto loop_tail = [&]() {
        Loop& l = loops[loop_idx];
        if (l.cond >= 0) {
            bool term;
            if (steps < flush_step + 4) {
                term = false;
            } else if (steps >= 4) {
                term = cond_true_with_astat(static_cast<unsigned>(l.cond),
                                            astat_ring[(steps - 4) & 7]);
            } else {
                term = cond_true(static_cast<unsigned>(l.cond));
            }
            if (spi_log) {
                std::fprintf(stderr,
                             "[loop] cond-loop end %06x cond=%02x term=%d "
                             "astat(e-4)=%08x astat=%08x R12=%llx\n",
                             pc_now, l.cond, term ? 1 : 0,
                             steps >= 4 ? astat_ring[(steps - 4) & 7] : 0,
                             astat, static_cast<unsigned long long>(r[12]));
            }
            if (term) {
                pc = pc_now + 1;
                pop_loop();
            } else {
                pc = l.pcs < pcstack.size() ? pcstack[l.pcs] : l.start;
            }
        } else if (l.count > 1) {
            --l.count;
            pc = l.pcs < pcstack.size() ? pcstack[l.pcs] : l.start;
        } else {
            pc = pc_now + 1;
            pop_loop();
        }
    };
    auto advance = [&]() {
        if (__builtin_expect(at_loop_end, 0)) loop_tail();
        else ++pc;
    };

    bool new_delay = false;
    bool restored_delay = false;
    auto branch = [&](std::uint32_t target, bool call, bool db, bool la,
                      bool ci) {
        if (la && !loops.empty()) {
            pop_loop();
            did_nonspin_ctrl = true;
        }
        if (ci && irq_depth > 0) {
            --irq_depth;
            did_nonspin_ctrl = true;
        }
        if (db) {
            if (call) { pcstack.push_back(pc_now + 3); did_nonspin_ctrl = true; }
            delay_target = target;
            new_delay = true;
            pc = pc_now + 1;
            did_nonspin_ctrl = true;
        } else {
            if (call) { pcstack.push_back(pc_now + 1); did_nonspin_ctrl = true; }
            pc = target;
            flush_step = steps + 1;
        }
    };

    switch (di->kind) {
    case DK_IDLE:
        describe("idle");
        advance();
        idle = true;
        did_nonspin_ctrl = true;
        break;
    case DK_NOP:
        describe("nop");
        advance();
        break;

    case DK_T1: { // DM + PM + compute
        const bool dmd = (di->sub >> 1) & 1;
        const bool pmd = di->sub & 1;
        const unsigned dmi = di->a, dmm = di->b, dreg = di->c;
        const unsigned pmi = di->d, pmm = di->e, pdreg = di->f;
        const std::uint32_t dm_addr = ireg[dmi];
        const std::uint32_t pm_addr = ireg[8 + pmi];
        if (dmd || pmd) did_mem_write = true;

        std::string d;
        std::string* dp = tr ? &d : nullptr;
        bool cok = true;

        {
            const std::uint64_t dm_st = r[dreg];
            const std::uint64_t pm_st = r[pdreg];
            const std::uint64_t dm_ld = dmd ? 0 : read_dm(dm_addr);
            const std::uint64_t pm_ld = pmd ? 0 : (read_pm(pm_addr) & 0xFFFFFFFFull);
            if ((inst & 0x7FFFFFull) != 0) {
                cok = compute_lane<false>(inst, dp);
            } else if (tr) {
                d = "(no compute)";
            }
            if (dmd) write_dm(dm_addr, static_cast<std::uint32_t>(dm_st));
            else r[dreg] = dm_ld;
            if (pmd) write_pm(pm_addr, pm_st);
            else r[pdreg] = pm_ld;
        }
        if (simd()) {
            const bool bd1 = !dmd && dmi == 1 && ((mode1 >> 23) & 1);
            const bool bd9 = !pmd && pmi == 1 && ((mode1 >> 22) & 1);
            const std::uint32_t dma = bd1 ? dm_addr : dm_addr + 1;
            const std::uint32_t pma = bd9 ? pm_addr : pm_addr + 1;
            const std::uint64_t dm_st = s[dreg];
            const std::uint64_t pm_st = s[pdreg];
            const std::uint64_t dm_ld = dmd ? 0 : read_dm(dma);
            const std::uint64_t pm_ld = pmd ? 0 : (read_pm(pma) & 0xFFFFFFFFull);
            if ((inst & 0x7FFFFFull) != 0) {
                cok = compute_lane<true>(inst, dp) && cok;
            }
            if (dmd) write_dm(dma, static_cast<std::uint32_t>(dm_st));
            else s[dreg] = dm_ld;
            if (pmd) write_pm(pma, pm_st);
            else s[pdreg] = pm_ld;
        }
        post_mod(dmi, mreg[dmm]);
        post_mod(8 + pmi, mreg[8 + pmm]);
        if (cok || skip_unknown) {
            if (!cok) note_unknown(inst);
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  DM(I%u,M%u)%sR%u; "
                              "PM(I%u,M%u)%sR%u | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              dmi, dmm, dmd ? "<=" : "=>", dreg, 8 + pmi,
                              8 + pmm, pmd ? "<=" : "=>", pdreg,
                              cok ? d.c_str() : "(skip)");
            }
            advance();
        } else {
            describe(d.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T2:
    case DK_T6B: {
        const unsigned cond = di->a;
        const bool is_imm = (di->kind == DK_T6B);
        std::string d;
        std::string* dp = tr ? &d : nullptr;
        if (tr) d = "(cond false)";
        bool ok = true;
        if (cond_true(cond)) {
            ok = is_imm ? compute_imm_shift_lane<false>(inst, dp)
                        : compute_lane<false>(inst, dp);
        }
        if (simd() && cond_true_with_astat(cond, astaty)) {
            const bool ok_y = is_imm ? compute_imm_shift_lane<true>(inst, dp)
                                     : compute_lane<true>(inst, dp);
            ok = ok && ok_y;
        }
        if (ok || skip_unknown) {
            if (!ok) note_unknown(inst);
            if (tr) {
                std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s%s", pc_now,
                              static_cast<unsigned long long>(inst),
                              ok ? "" : "(skip) ", d.c_str());
            }
            advance();
        } else {
            describe(d.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T3: {
        const unsigned i = di->a, m = di->b, cond = di->c, ureg = di->d;
        const bool u_bit = (di->sub >> 2) & 1;
        const bool g = (di->sub >> 1) & 1;
        const bool d = di->sub & 1;
        const bool x_take = cond_true(cond);
        const bool is_dreg = ((ureg >> 4) & 7) == 0;
        const bool y_take = simd() && cond_true_with_astat(cond, astaty);

        if (!x_take && !y_take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T3 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
            }
            advance();
            break;
        }
        if (d) did_mem_write = true;

        const unsigned ia = i + (g ? 8 : 0);
        const unsigned ma = m + (g ? 8 : 0);
        const std::uint32_t addr = u_bit ? ireg[ia] : (ireg[ia] + mreg[ma]);
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        bool cok = true;
        std::uint64_t val = 0;

        if (x_take) {
            const bool special = (ureg == 0x6B);
            if (d) {
                val = special ? px : get_ureg(ureg);
                if (special) mem_store_ureg(g, addr, ureg);
            } else if (!special) {
                val = g ? (read_pm(addr) & 0xFFFFFFFFull) : read_dm(addr);
            }
            if ((inst & 0x7FFFFFull) != 0) {
                cok = compute_lane<false>(inst, cp);
            } else if (tr) {
                c = "(no compute)";
            }
            if (d) {
                if (!special) {
                    if (g) write_pm(addr, val & 0xFFFFFFFFFFFFull);
                    else write_dm(addr, static_cast<std::uint32_t>(val));
                }
            } else if (special) {
                mem_load_ureg(g, addr, ureg);
                val = px;
            } else {
                set_ureg(ureg, val);
            }
        }
        if (y_take) {
            const bool bd = !d && i == 1 && ((mode1 >> (g ? 22 : 23)) & 1);
            const std::uint32_t ya = bd ? addr : addr + 1;
            std::uint64_t yv = 0;
            if (is_dreg) {
                if (d) yv = s[ureg & 0xF];
                else yv = g ? (read_pm(ya) & 0xFFFFFFFFull) : read_dm(ya);
            }
            if ((inst & 0x7FFFFFull) != 0) {
                cok = compute_lane<true>(inst, cp) && cok;
            }
            if (is_dreg) {
                if (d) {
                    if (g) write_pm(ya, yv);
                    else write_dm(ya, static_cast<std::uint32_t>(yv));
                } else {
                    s[ureg & 0xF] = yv;
                }
            }
        }
        if (u_bit) post_mod(ia, mreg[ma]);
        if (cok || skip_unknown) {
            if (!cok) note_unknown(inst);
            if (tr) {
                const unsigned l = static_cast<unsigned>((inst >> 30) & 1);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s(I%u,M%u) %s %s=0x%llx "
                              "[u%u l%u] | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", i, m, d ? "<=" : "=>",
                              ureg_name(ureg).c_str(),
                              static_cast<unsigned long long>(val), u_bit, l,
                              cok ? c.c_str() : "(skip)");
            }
            advance();
        } else {
            describe(c.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T4A: {
        const bool g = (di->sub >> 2) & 1;
        const bool d = (di->sub >> 1) & 1;
        const bool u = di->sub & 1;
        const unsigned i = di->a + (g ? 8 : 0);
        const unsigned cond = di->b;
        const std::int32_t data6 = di->c;
        const std::int32_t off = (data6 & 0x20) ? data6 - 0x40 : data6;
        const unsigned dreg = di->d;
        const bool x_take = cond_true(cond);
        const bool y_take = simd() && cond_true_with_astat(cond, astaty);
        if (!x_take && !y_take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T4 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
            }
            advance();
            break;
        }
        if (d) did_mem_write = true;
        const std::uint32_t addr = u ? ireg[i] : static_cast<std::uint32_t>(ireg[i] + off);
        bool ok = true;
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        std::uint64_t val = 0;

        if (x_take) {
            val = d ? r[dreg]
                    : (g ? (read_pm(addr) & 0xFFFFFFFFull) : read_dm(addr));
            if ((inst & 0x7FFFFFull) != 0) ok = compute_lane<false>(inst, cp);
            else if (tr) c = "(no compute)";
            if (d) {
                if (g) write_pm(addr, val & 0xFFFFFFFFFFFFull);
                else write_dm(addr, static_cast<std::uint32_t>(val));
            } else {
                r[dreg] = val;
            }
        }
        if (y_take) {
            const bool bd = !d && (i & 7) == 1 && ((mode1 >> (g ? 22 : 23)) & 1);
            const std::uint32_t ya = bd ? addr : addr + 1;
            const std::uint64_t yv =
                d ? s[dreg] : (g ? (read_pm(ya) & 0xFFFFFFFFull) : read_dm(ya));
            if ((inst & 0x7FFFFFull) != 0) ok = compute_lane<true>(inst, cp) && ok;
            if (d) {
                if (g) write_pm(ya, yv & 0xFFFFFFFFFFFFull);
                else write_dm(ya, static_cast<std::uint32_t>(yv));
            } else {
                s[dreg] = yv;
            }
        }
        if (u) post_mod(i, static_cast<std::uint32_t>(off));
        if (ok || skip_unknown) {
            if (!ok) note_unknown(inst);
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s(I%u%+d) %s R%u=0x%llx | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", i, off, d ? "<=" : "=>", dreg,
                              static_cast<unsigned long long>(val),
                              ok ? c.c_str() : "(skip)");
            }
            advance();
        } else {
            describe(c.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T5A: {
        const unsigned cond = di->a, src = di->b, dest = di->c;
        const bool x_take = cond_true(cond);
        const bool y_take = simd() && cond_true_with_astat(cond, astaty);
        if (!x_take && !y_take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T5 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
            }
            advance();
            break;
        }
        auto is_comp = [](unsigned u) -> bool {
            const unsigned g = (u >> 4) & 0xF;
            if (g == 0 || g == 5) return true;
            return u == 0x6C || u == 0x6D || u == 0x70 || u == 0x71 ||
                   u == 0x76 || u == 0x77 || u == 0x78 || u == 0x79 ||
                   u == 0x7E || u == 0x7F;
        };
        auto comp = [](unsigned u) -> unsigned {
            const unsigned g = (u >> 4) & 0xF;
            if (g == 0) return 0x50 | (u & 0xF);
            if (g == 5) return u & 0xF;
            if (u == 0x6C || u == 0x6D || u == 0x70 || u == 0x71 ||
                u == 0x76 || u == 0x77 || u == 0x78 || u == 0x79 ||
                u == 0x7E || u == 0x7F)
                return u ^ 1u;
            return u;
        };
        if (((dest >> 4) & 0xF) == 7 && (dest & 0xF) == 2) did_nonspin_ctrl = true;
        const std::uint64_t src_x = get_ureg(src);
        const std::uint64_t src_y = y_take ? get_ureg(comp(src)) : 0;
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        bool cok = true;
        if (x_take && (inst & 0x7FFFFFull) != 0) cok = compute_lane<false>(inst, cp);
        else if (tr) c = "(no compute)";
        if (y_take && (inst & 0x7FFFFFull) != 0) cok = compute_lane<true>(inst, cp) && cok;
        if (x_take) set_ureg(dest, src_x);
        if (y_take && is_comp(dest)) set_ureg(comp(dest), src_y);
        if (cok || skip_unknown) {
            if (!cok) note_unknown(inst);
            if (tr) {
                std::snprintf(buf, sizeof(buf), "%06x: %012llx  %s = %s | %s",
                              pc_now, static_cast<unsigned long long>(inst),
                              ureg_name(dest).c_str(), ureg_name(src).c_str(),
                              cok ? c.c_str() : "(skip)");
            }
            advance();
        } else {
            describe(c.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T5B: {
        const unsigned cond = di->a, cdreg = di->b, dreg = di->c;
        const bool x_take = cond_true(cond);
        const bool y_take = simd() && cond_true_with_astat(cond, astaty);
        if (!x_take && !y_take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T5 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
            }
            advance();
            break;
        }
        const std::uint64_t old_r = r[dreg];
        const std::uint64_t old_s = s[cdreg];
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        bool cok = true;
        if (x_take && (inst & 0x7FFFFFull) != 0) cok = compute_lane<false>(inst, cp);
        else if (tr) c = "(no compute)";
        if (y_take && (inst & 0x7FFFFFull) != 0) cok = compute_lane<true>(inst, cp) && cok;
        if (x_take) r[dreg] = old_s;
        if (simd() ? y_take : x_take) s[cdreg] = old_r;
        if (cok || skip_unknown) {
            if (!cok) note_unknown(inst);
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  R%u <-> S%u | %s", pc_now,
                              static_cast<unsigned long long>(inst), dreg,
                              cdreg, cok ? c.c_str() : "(skip)");
            }
            advance();
        } else {
            describe(c.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T6A: {
        const bool g = (di->sub >> 1) & 1;
        const bool d = di->sub & 1;
        const unsigned i = di->a + (g ? 8 : 0);
        const unsigned m = di->b + (g ? 8 : 0);
        const unsigned cond = di->c;
        const unsigned dreg = di->d;
        const bool x_take = cond_true(cond);
        const bool y_take = simd() && cond_true_with_astat(cond, astaty);
        if (!x_take && !y_take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T6a not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
            }
            advance();
            break;
        }
        if (d) did_mem_write = true;
        const std::uint32_t addr = ireg[i];
        bool ok = true;
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        std::uint64_t val = 0;
        if (x_take) {
            val = d ? r[dreg]
                    : (g ? (read_pm(addr) & 0xFFFFFFFFull) : read_dm(addr));
            ok = compute_imm_shift_lane<false>(inst, cp);
            if (d) {
                if (g) write_pm(addr, val);
                else write_dm(addr, static_cast<std::uint32_t>(val));
            } else {
                r[dreg] = val;
            }
        }
        if (y_take) {
            const bool bd = !d && (i & 7) == 1 && ((mode1 >> (g ? 22 : 23)) & 1);
            const std::uint32_t ya = bd ? addr : addr + 1;
            const std::uint64_t yv =
                d ? s[dreg] : (g ? (read_pm(ya) & 0xFFFFFFFFull) : read_dm(ya));
            ok = compute_imm_shift_lane<true>(inst, cp) && ok;
            if (d) {
                if (g) write_pm(ya, yv);
                else write_dm(ya, static_cast<std::uint32_t>(yv));
            } else {
                s[dreg] = yv;
            }
        }
        if (ok) {
            post_mod(i, mreg[m]);
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s | %s(I%u,M%u) %s R%u=0x%llx",
                              pc_now, static_cast<unsigned long long>(inst),
                              c.c_str(), g ? "PM" : "DM", i, m,
                              d ? "<=" : "=>", dreg,
                              static_cast<unsigned long long>(val));
            }
            advance();
        } else {
            describe(c.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T7A: {
        const unsigned g = static_cast<unsigned>((inst >> 38) & 1);
        const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
        const unsigned is_low = static_cast<unsigned>((inst >> 30) & 7);
        const unsigned id_low =
            is_low ^ static_cast<unsigned>((inst >> 24) & 7);
        const unsigned ii = is_low + (g ? 8 : 0);
        const unsigned id = id_low + (g ? 8 : 0);
        const unsigned mm =
            static_cast<unsigned>((inst >> 27) & 7) + (g ? 8 : 0);
        const bool x_take = cond_true(cond);
        const bool y_take = simd() && cond_true_with_astat(cond, astaty);
        if (!x_take && !y_take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  T7 not taken (cond %u)", pc_now,
                              static_cast<unsigned long long>(inst), cond);
            }
            advance();
            break;
        }
        if (id == ii) {
            post_mod(ii, mreg[mm], true);
        } else {
            const std::uint32_t sv = ireg[ii];
            post_mod(ii, mreg[mm], true);
            const std::uint32_t nv = ireg[ii];
            ireg[ii] = sv;
            ireg[id] = nv;
        }
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        bool ok = true;
        if (x_take && (inst & 0x7FFFFFull) != 0) ok = compute_lane<false>(inst, cp);
        else if (tr) c = "(no compute)";
        if (y_take && (inst & 0x7FFFFFull) != 0) ok = compute_lane<true>(inst, cp) && ok;
        if (ok || skip_unknown) {
            if (!ok) note_unknown(inst);
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  I%u=MODIFY(I%u,M%u) | %s", pc_now,
                              static_cast<unsigned long long>(inst), id, ii, mm,
                              ok ? c.c_str() : "(skip)");
            }
            advance();
        } else {
            describe(c.c_str());
            result = Result::unsupported;
        }
        break;
    }

    case DK_T8: {
        const unsigned cond = di->a;
        const bool b = (di->b >> 4) & 1;
        const bool a = (di->b >> 3) & 1;
        const bool j = (di->b >> 2) & 1;
        const bool i_bit = (di->b >> 1) & 1;
        const bool is_direct = di->b & 1;
        const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
        const std::uint32_t target = is_direct
            ? static_cast<std::uint32_t>(inst & 0xFFFFFF)
            : static_cast<std::uint32_t>(pc_now + rel);
        const bool take = cond_true(cond);
        if (tr) {
            const unsigned c_bit = static_cast<unsigned>((inst >> 25) & 1);
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  t8 rel=%+d -> %06x j=%u c=%u i=%u "
                          "b=%u a=%u cond=0x%02x %s",
                          pc_now, static_cast<unsigned long long>(inst), rel,
                          target, j, c_bit, i_bit, b, a, cond,
                          take ? "taken" : "not-taken");
        }
        if (take) {
            branch(target, b, j, a, i_bit);
        } else {
            pc = pc_now + 1;
        }
        if (__builtin_expect(at_loop_end && loop_idx < loops.size(), 0)) {
            if (pc == pc_now + 1 && !new_delay) loop_tail();
        }
        break;
    }

    case DK_T9: {
        const unsigned cond = di->a;
        const bool b = (di->b >> 4) & 1;
        const bool a = (di->b >> 3) & 1;
        const bool j = (di->b >> 2) & 1;
        const bool e = (di->b >> 1) & 1;
        const bool ci = di->b & 1;
        std::uint32_t target;
        if (di->c) {
            const unsigned pmi = static_cast<unsigned>((inst >> 30) & 7);
            const unsigned pmm = static_cast<unsigned>((inst >> 27) & 7);
            target = ireg[8 + pmi] + mreg[8 + pmm];
            did_nonspin_ctrl = true;
        } else {
            target = pc_now + static_cast<std::uint32_t>(
                sign_extend((inst >> 27) & 0x3F, 6));
        }
        const bool take = cond_true(cond);
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        bool cok = true;
        const bool do_compute = e ? !take : take;
        if (do_compute && (inst & 0x7FFFFFull) != 0) {
            cok = compute_lane<false>(inst, cp);
            if (simd()) {
                cok = compute_lane<true>(inst, cp) && cok;
            }
        }
        if (!cok && !skip_unknown) {
            describe(c.c_str());
            result = Result::unsupported;
            break;
        }
        if (!cok) note_unknown(inst);
        if (tr) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  t9 %s%s -> %06x cond=0x%02x %s%s%s",
                          pc_now, static_cast<unsigned long long>(inst),
                          b ? "call" : "jump", j ? " (db)" : "", target, cond,
                          take ? "taken" : "not-taken", do_compute ? " | " : "",
                          c.c_str());
        }
        if (take) branch(target, b, j, a, ci);
        else advance();
        break;
    }

    case DK_T11: {
        const unsigned cond = di->a;
        const bool is_rti = (di->b >> 3) & 1;
        const bool j = (di->b >> 2) & 1;
        const bool e = (di->b >> 1) & 1;
        const bool take = cond_true(cond);
        std::string c;
        std::string* cp = tr ? &c : nullptr;
        bool cok = true;
        const bool do_compute = e ? !take : take;
        if (do_compute && (inst & 0x7FFFFFull) != 0) {
            cok = compute_lane<false>(inst, cp);
            if (simd()) {
                cok = compute_lane<true>(inst, cp) && cok;
            }
        }
        if (!cok && !skip_unknown) {
            describe(c.c_str());
            result = Result::unsupported;
            break;
        }
        if (!cok) note_unknown(inst);
        if (!take) {
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s not taken%s%s", pc_now,
                              static_cast<unsigned long long>(inst),
                              is_rti ? "rti" : "rts", do_compute ? " | " : "",
                              c.c_str());
            }
            advance();
            break;
        }
        if (pcstack.empty()) {
            describe("return with empty PC stack");
            result = Result::fault;
            break;
        }
        did_nonspin_ctrl = true;
        const std::uint32_t target = pcstack.back();
        pcstack.pop_back();
        if (is_rti && irq_depth > 0) --irq_depth;
        if (tr) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  %s%s -> %06x%s%s", pc_now,
                          static_cast<unsigned long long>(inst),
                          is_rti ? "rti" : "rts", j ? " (db)" : "", target,
                          do_compute ? " | " : "", c.c_str());
        }
        branch(target, false, j, false, false);
        if (is_rti && !delay_stack.empty()) {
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

    case DK_T12A: {
        did_nonspin_ctrl = true;
        const std::uint32_t count =
            static_cast<std::uint32_t>((inst >> 24) & 0xFFFF);
        const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
        const std::uint32_t end = pc_now + rel;
        pcstack.push_back(pc_now + 1);
        loops.push_back({pc_now + 1, end, count ? count : 1, -1,
                         pcstack.size() - 1});
        if (tr) {
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  do x%u until %06x",
                          pc_now, static_cast<unsigned long long>(inst), count,
                          end);
        }
        ++pc;
        break;
    }

    case DK_T12B: {
        did_nonspin_ctrl = true;
        const unsigned ureg = di->a;
        const std::uint32_t count = static_cast<std::uint32_t>(get_ureg(ureg));
        const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
        const std::uint32_t end = pc_now + rel;
        if (count == 0) {
            pc = end + 1;
        } else {
            pcstack.push_back(pc_now + 1);
            loops.push_back({pc_now + 1, end, count, -1, pcstack.size() - 1});
            ++pc;
        }
        if (tr) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  do x%s(=%u) until %06x", pc_now,
                          static_cast<unsigned long long>(inst),
                          ureg_name(ureg).c_str(), count, end);
        }
        break;
    }

    case DK_T13A: {
        did_nonspin_ctrl = true;
        const unsigned term = di->a;
        const std::int32_t rel = sign_extend(inst & 0xFFFFFF, 24);
        const std::uint32_t end = pc_now + rel;
        pcstack.push_back(pc_now + 1);
        loops.push_back({pc_now + 1, end, 0, static_cast<int>(term),
                         pcstack.size() - 1});
        has_cond_loop = true;
        if (tr) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  do until cond=0x%02x end %06x",
                          pc_now, static_cast<unsigned long long>(inst), term,
                          end);
        }
        ++pc;
        break;
    }

    case DK_T14: {
        const bool g = (di->sub >> 1) & 1;
        const bool d = di->sub & 1;
        const unsigned ureg = di->a;
        const std::uint32_t addr = static_cast<std::uint32_t>(inst);
        // IOP registers (< kRamBase) never perform SIMD dual accesses.
        const bool y_dreg = simd() && ((ureg >> 4) & 7) == 0 && addr >= kRamBase;
        if (d) {
            did_mem_write = true;
            const std::uint64_t val = tr ? get_ureg(ureg) : 0;
            mem_store_ureg(g, addr, ureg);
            if (y_dreg) {
                const std::uint64_t yv = s[ureg & 0xF];
                if (g) write_pm(addr + 1, yv & 0xFFFFFFFFull);
                else write_dm(addr + 1, static_cast<std::uint32_t>(yv));
            }
            if (tr) {
                const unsigned l = static_cast<unsigned>((inst >> 39) & 1);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s = %s (0x%08x) val=0x%llx "
                              "[g=%u l=%u]",
                              pc_now, static_cast<unsigned long long>(inst),
                              g ? "PM" : "DM", ureg_name(ureg).c_str(), addr,
                              static_cast<unsigned long long>(val), g ? 1u : 0u,
                              l);
            }
        } else {
            mem_load_ureg(g, addr, ureg);
            if (y_dreg) {
                s[ureg & 0xF] =
                    g ? (read_pm(addr + 1) & 0xFFFFFFFFull) : read_dm(addr + 1);
            }
            if (tr) {
                const unsigned l = static_cast<unsigned>((inst >> 39) & 1);
                const std::uint64_t val =
                    ureg == 0x6B ? px : get_ureg(ureg);
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  %s = %s(0x%08x) = 0x%llx [g=%u l=%u]",
                              pc_now, static_cast<unsigned long long>(inst),
                              ureg_name(ureg).c_str(), g ? "PM" : "DM", addr,
                              static_cast<unsigned long long>(val), g ? 1u : 0u,
                              l);
            }
        }
        advance();
        break;
    }

    case DK_T15A: {
        const bool g = (di->sub >> 1) & 1;
        const bool d = di->sub & 1;
        const unsigned i = di->a;
        const unsigned ureg = di->b;
        const std::uint32_t off = static_cast<std::uint32_t>(inst);
        const std::uint32_t addr = ireg[i + (g ? 8 : 0)] + off;
        const bool y_dreg = simd() && ((ureg >> 4) & 7) == 0 && addr >= kRamBase;
        std::uint64_t val = 0;
        if (d) {
            did_mem_write = true;
            if (tr) val = ureg == 0x6B ? px : get_ureg(ureg);
            mem_store_ureg(g, addr, ureg);
            if (y_dreg) {
                const std::uint64_t yv = s[ureg & 0xF];
                if (g) write_pm(addr + 1, yv & 0xFFFFFFFFull);
                else write_dm(addr + 1, static_cast<std::uint32_t>(yv));
            }
        } else {
            mem_load_ureg(g, addr, ureg);
            if (y_dreg) {
                s[ureg & 0xF] =
                    g ? (read_pm(addr + 1) & 0xFFFFFFFFull) : read_dm(addr + 1);
            }
            if (tr) val = ureg == 0x6B ? px : get_ureg(ureg);
        }
        if (tr) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  %s(I%u%+d) %s %s=0x%llx", pc_now,
                          static_cast<unsigned long long>(inst), g ? "PM" : "DM",
                          i, static_cast<std::int32_t>(off), d ? "<=" : "=>",
                          ureg_name(ureg).c_str(),
                          static_cast<unsigned long long>(val));
        }
        advance();
        break;
    }

    case DK_T17: {
        const unsigned ureg = di->a;
        const std::uint32_t data = static_cast<std::uint32_t>(inst);
        set_ureg(ureg, data);
        if (((ureg >> 4) & 0xF) == 7 && (ureg & 0xF) == 2) did_nonspin_ctrl = true;
        if (simd() && ((ureg >> 4) & 7) == 0) s[ureg & 0xF] = data;
        if (tr) {
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  set %s = 0x%llx",
                          pc_now, static_cast<unsigned long long>(inst),
                          ureg_name(ureg).c_str(),
                          static_cast<unsigned long long>(data));
        }
        advance();
        break;
    }

    case DK_T18: {
        const unsigned bop = di->a;
        const unsigned sreg = di->b;
        const std::uint32_t data = static_cast<std::uint32_t>(inst);
        std::uint32_t* reg = nullptr;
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
        const std::uint32_t cur = reg ? *reg : 0;
        auto put = [&](std::uint32_t v) {
            if (reg == &mode1) {
                set_mode1(v);
                did_nonspin_ctrl = true;
            } else if (reg) {
                *reg = v;
            }
        };
        switch (bop) {
        case 0: did_nonspin_ctrl = true; put(cur | data); break;
        case 1: did_nonspin_ctrl = true; put(cur & ~data); break;
        case 2: did_nonspin_ctrl = true; put(cur ^ data); break;
        case 4: {
            ++tst_exec;
            const bool ok = reg && (cur & data) == data;
            if (__builtin_expect(collect_btf_stats, 0)) {
                auto& st = tst_sites[cur_pc];
                st.sreg = sreg;
                st.data = data;
                if (ok) ++st.pass;
                else ++st.fail;
            }
            if (ok) {
                if (!(astat & (1u << 18))) ++btf_set;
                astat |= 1u << 18;
            } else {
                if (astat & (1u << 18)) ++btf_clr;
                astat &= ~(1u << 18);
            }
            break;
        }
        case 5: {
            ++tst_exec;
            const bool ok = reg && cur == data;
            if (__builtin_expect(collect_btf_stats, 0)) {
                auto& st = tst_sites[cur_pc];
                st.sreg = sreg;
                st.data = data;
                if (ok) ++st.pass;
                else ++st.fail;
            }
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
            if (tr) {
                std::snprintf(buf, sizeof(buf),
                              "%06x: %012llx  bit %u %s[%s] mask 0x%08x -> 0x%08x",
                              pc_now, static_cast<unsigned long long>(inst),
                              bop, sreg_name(sreg).c_str(), reg ? "reg" : "?",
                              data, reg ? *reg : 0);
            }
            advance();
        }
        break;
    }

    case DK_T19A: {
        const unsigned rev = static_cast<unsigned>((inst >> 39) & 1);
        const unsigned g = static_cast<unsigned>((inst >> 38) & 1);
        const unsigned is_low = static_cast<unsigned>((inst >> 32) & 7);
        const unsigned id_low =
            is_low ^ static_cast<unsigned>((inst >> 35) & 7);
        const unsigned is_ = is_low + (g ? 8 : 0);
        const unsigned id = id_low + (g ? 8 : 0);
        const std::uint32_t data = static_cast<std::uint32_t>(inst);
        const std::uint32_t sv = ireg[is_];
        post_mod(is_, data, true);
        std::uint32_t nv = ireg[is_];
        if (rev) nv = bitrev32(nv);
        if (id != is_) ireg[is_] = sv;
        ireg[id] = nv;
        if (tr) {
            std::snprintf(buf, sizeof(buf),
                          "%06x: %012llx  I%u = %s(I%u + %d)", pc_now,
                          static_cast<unsigned long long>(inst), id,
                          rev ? "BITREV" : "", is_,
                          static_cast<std::int32_t>(data));
        }
        advance();
        break;
    }

    case DK_T20: {
        did_nonspin_ctrl = true;
        const unsigned f = di->a;
        std::string what;
        if (f & (1u << 6)) {
            loops.push_back({pc_now + 1, 0, 0, -1, pcstack.size()});
            if (tr) what += " push-loop";
        }
        if (f & (1u << 5)) {
            if (!loops.empty()) {
                loops.pop_back();
                refresh_cond_loop();
            }
            if (tr) what += " pop-loop";
        }
        if (f & (1u << 4)) {
            status_stack.push_back({mode1, astat, astaty});
            if (tr) what += " push-sts";
        }
        if (f & (1u << 3)) {
            if (!status_stack.empty()) {
                const StatusCtx sc = status_stack.back();
                status_stack.pop_back();
                set_mode1(sc.mode1);
                astat = sc.astat;
                astaty = sc.astaty;
            }
            if (tr) what += " pop-sts";
        }
        if (f & (1u << 2)) {
            pcstack.push_back(0);
            if (tr) what += " push-pc";
        }
        if (f & (1u << 1)) {
            if (!pcstack.empty()) pcstack.pop_back();
            if (tr) what += " pop-pc";
        }
        if (tr && (f & 1u)) what += " flush-cache";
        if (tr) {
            std::snprintf(buf, sizeof(buf), "%06x: %012llx  T20%s", pc_now,
                          static_cast<unsigned long long>(inst), what.c_str());
        }
        advance();
        break;
    }

    default:
        if (tr) {
            describe(x32::ldr::sharc_instruction_class(inst).c_str());
        } else if (trace) {
            *trace = "unsupported";
        }
        result = Result::unsupported;
        break;
    }

    if (result == Result::ok) {
        if (__builtin_expect(new_delay || delay_slots || restored_delay, 0)) {
            if (new_delay) {
                delay_slots = 2;
            } else if (restored_delay) {
                // slots resume on the next instruction
            } else if (--delay_slots == 0) {
                pc = delay_target;
            }
        }
        if (__builtin_expect(has_cond_loop || jit_has_t13a, 0)) {
            astat_ring[steps & 7] = astat;
        }
        if (__builtin_expect(imdw_pending, 0)) {
            imdw = (dm[0x30024] >> 9) & 0xF;
            imdw_pending = false;
        }
        ++steps;
    }
    if (result == Result::unsupported) ++unsupported;
    if (tr) *trace = buf;
    return result;
}

SharcCore::Result SharcCore::step(std::string* trace) {
    if (idle) return Result::idle;
    if (pc >= kMemWords) {
        if (trace) *trace = "pc out of range";
        return Result::fault;
    }
    const std::uint32_t pc_now = pc;
    bool dummy_wr = false, dummy_ctrl = false;
    const DecodedInst* dp = nullptr;
    std::uint64_t raw;
    if (pc_now >= kDecodeBase && pc_now < kDecodeEnd) {
        const DecodedInst& di = fetch_decoded(pc_now);
        dp = &di;
        raw = di.raw;
    } else {
        if (in_ram48(pc_now)) ensure_pm_valid(pc_now);
        raw = pm[pc_now];
    }
    return trace ? exec_inst<true>(pc_now, dp, raw, trace, dummy_wr, dummy_ctrl)
                 : exec_inst<false>(pc_now, dp, raw, nullptr, dummy_wr, dummy_ctrl);
}

bool SharcCore::compile_jit() {
    if (jit_disabled) return false;
    return jit_compile(*this);
}

void SharcCore::drop_jit() const {
    jit_dirty = true;
    jit_run = nullptr;
}

void SharcCore::jit_pop_loop() {
    if (loops.empty()) return;
    const std::size_t idx = loops.back().pcs;
    if (pcstack.size() > idx) pcstack.resize(idx);
    loops.pop_back();
    refresh_cond_loop();
}

SharcCore::Result SharcCore::jit_step_one() {
    if (__builtin_expect(has_pending_interrupt(), 0)) {
        check_interrupts(nullptr);
    }
    if (__builtin_expect(idle, 0)) {
        return Result::idle;
    }
    const std::uint32_t pc_now = pc;
    if (__builtin_expect(pc_now >= kMemWords, 0)) {
        last_error = Result::fault;
        return Result::fault;
    }
    bool mem_wr = false;
    bool ctrl = false;
    Result res;
    if (__builtin_expect(pc_now >= kDecodeBase && pc_now < kDecodeEnd, 1)) {
        const DecodedInst& di = fetch_decoded(pc_now);
        res = exec_inst<false>(pc_now, &di, di.raw, nullptr, mem_wr, ctrl);
    } else {
        if (in_ram48(pc_now)) ensure_pm_valid(pc_now);
        res = exec_inst<false>(pc_now, nullptr, pm[pc_now], nullptr, mem_wr, ctrl);
    }
    last_error = res;
    return res;
}

std::uint64_t SharcCore::run_cycles_interp(std::uint64_t budget,
                                           bool stop_on_compiled) {
    last_error = Result::ok;
    std::uint64_t done = 0;

    // Spin-wait verification tracker (exact zero-side-effect polling loop skip).
    std::uint32_t cand_start = 0, cand_end = 0;
    std::uint64_t cand_step0 = 0;
    std::uint64_t cand_r[16];
    std::uint32_t cand_i[16];
    std::uint32_t cand_ustat[4];
    std::uint32_t cand_astat = 0;
    std::uint32_t cand_flags = 0;
    bool tracking = false;
    bool pure = false;
    const bool dirty_dbg = debug_active();

    while (done < budget) {
        if (__builtin_expect(ep0_pending && steps >= ep0_due_step, 0)) {
            tick_ep_dma();
        }
        tick_core_timer();
        if (__builtin_expect(has_pending_interrupt(), 0)) {
            check_interrupts(nullptr);
            tracking = false;
        }
        if (__builtin_expect(idle, 0)) {
            std::uint64_t rem = budget - done;
            if (ep0_pending && ep0_due_step > steps) {
                rem = std::min(rem, ep0_due_step - steps);
            }
            if ((mode2 & (1u << 5)) && tcount > 0) {
                rem = std::min<std::uint64_t>(rem, tcount);
            }
            if (rem == 0) rem = 1;
            steps += rem;
            done += rem;
            tick_core_timer(rem);
            if (__builtin_expect(ep0_pending && steps >= ep0_due_step, 0)) {
                tick_ep_dma();
            }
            if (__builtin_expect(has_pending_interrupt(), 0)) {
                check_interrupts(nullptr);
                tracking = false;
            }
            continue;
        }
        const std::uint32_t pc_now = pc;
        if (__builtin_expect(pc_now >= kMemWords, 0)) {
            last_error = Result::fault;
            return done;
        }
        if (stop_on_compiled && done > 0 && !jit_dirty && jit_run &&
            delay_slots == 0 && pc_now < jit_is_leader.size() &&
            jit_is_leader[pc_now]) {
            return done;
        }

        if (__builtin_expect(tracking, 0)) {
            if (pc_now == cand_start && pure && !dirty_dbg &&
                delay_slots == 0 && loops.empty() && cand_end > cand_start) {
                const std::uint64_t iter_len = steps - cand_step0;
                if (iter_len >= 2 && iter_len <= 16 && astat == cand_astat &&
                    flags == cand_flags &&
                    std::memcmp(cand_r, r, sizeof(r)) == 0 &&
                    std::memcmp(cand_i, ireg, sizeof(ireg)) == 0 &&
                    std::memcmp(cand_ustat, ustat, sizeof(ustat)) == 0) {
                    const std::uint64_t rem = budget - done;
                    const std::uint64_t align =
                        (8 / std::gcd<std::uint64_t>(iter_len, 8)) * iter_len;
                    if (rem > align + iter_len) {
                        const std::uint64_t skip = ((rem - 1) / align) * align;
                        steps += skip;
                        done += skip;
                        tick_core_timer(skip);
                        cand_step0 = steps;
                        continue;
                    }
                }
                std::memcpy(cand_r, r, sizeof(r));
                std::memcpy(cand_i, ireg, sizeof(ireg));
                std::memcpy(cand_ustat, ustat, sizeof(ustat));
                cand_astat = astat;
                cand_flags = flags;
                cand_step0 = steps;
                pure = true;
                did_iop_read = false;
            } else if (pc_now < cand_start || pc_now > cand_end) {
                tracking = false;
            }
        }

        bool mem_wr = false;
        bool ctrl = false;
        Result res;
        if (__builtin_expect(pc_now >= kDecodeBase && pc_now < kDecodeEnd, 1)) {
            const DecodedInst& di = fetch_decoded(pc_now);
            res = exec_inst<false>(pc_now, &di, di.raw, nullptr, mem_wr, ctrl);
        } else {
            if (in_ram48(pc_now)) ensure_pm_valid(pc_now);
            res = exec_inst<false>(pc_now, nullptr, pm[pc_now], nullptr, mem_wr, ctrl);
        }
        ++done;
        if (__builtin_expect(res != Result::ok, 0)) {
            last_error = res;
            return done;
        }

        if (__builtin_expect(tracking, 0)) {
            if (mem_wr || ctrl || did_iop_read || delay_slots || !loops.empty()) {
                pure = false;
                did_iop_read = false;
            }
        }
        if (__builtin_expect(pc < pc_now && (pc_now - pc) <= 8, 0)) {
            if (!dirty_dbg && !mem_wr && !ctrl && !delay_slots && loops.empty()) {
                if (!tracking || cand_start != pc || cand_end != pc_now) {
                    tracking = true;
                    cand_start = pc;
                    cand_end = pc_now;
                    cand_step0 = steps;
                    std::memcpy(cand_r, r, sizeof(r));
                    std::memcpy(cand_i, ireg, sizeof(ireg));
                    std::memcpy(cand_ustat, ustat, sizeof(ustat));
                    cand_astat = astat;
                    cand_flags = flags;
                    pure = true;
                    did_iop_read = false;
                }
            }
        }
    }
    return done;
}

std::uint64_t SharcCore::run_cycles(std::uint64_t budget) {
    if (jit_disabled || debug_active()) {
        return run_cycles_interp(budget, false);
    }
    last_error = Result::ok;
    std::uint64_t total_done = 0;

    while (total_done < budget) {
        if (!jit_run || jit_dirty) {
            return total_done + run_cycles_interp(budget - total_done, false);
        }
        std::uint64_t rem = budget - total_done;
        if (__builtin_expect(ep0_pending, 0)) {
            const std::uint64_t until_ep =
                (ep0_due_step > steps) ? (ep0_due_step - steps) : 1;
            rem = std::min(rem, until_ep);
        }
        if (__builtin_expect((mode2 & (1u << 5)) != 0 && tcount > 0, 0)) {
            rem = std::min<std::uint64_t>(rem, tcount);
        }
        const std::uint64_t got = jit_run(this, rem);
        total_done += got;
        tick_core_timer(got);
        if (__builtin_expect(ep0_pending && steps >= ep0_due_step, 0)) {
            tick_ep_dma();
        }
        if (idle && total_done < budget && last_error == Result::ok) {
            total_done += run_cycles_interp(budget - total_done, false);
            return total_done;
        }
        if (total_done >= budget || idle || last_error != Result::ok) {
            return total_done;
        }
        if (jit_dirty) {
            jit_miss_steps = 0;
            jit_pending_recompile = false;
            if (jit_recompiles < 16 && compile_jit()) {
                ++jit_recompiles;
                continue;
            }
            return total_done + run_cycles_interp(budget - total_done, false);
        }
        // Uncompiled PC (e.g. indirect jump or post-IRQ mid-block return):
        // seed unseen indirect targets and batch recompiles once miss steps accumulate.
        const bool uncompiled = (pc >= jit_in_cfg.size() || !jit_in_cfg[pc]);
        if (uncompiled && in_ram48(pc)) {
            if (jit_extra_seeds.insert(pc).second) {
                jit_pending_recompile = true;
            }
        }
        const std::uint64_t step_got =
            run_cycles_interp(std::min<std::uint64_t>(64, budget - total_done),
                              true);
        total_done += step_got;
        if (uncompiled) jit_miss_steps += step_got;
        if (idle || last_error != Result::ok) return total_done;
        if (jit_pending_recompile && jit_miss_steps >= 65536 &&
            jit_recompiles < 16) {
            jit_miss_steps = 0;
            jit_pending_recompile = false;
            ++jit_recompiles;
            compile_jit();
        }
    }
    return total_done;
}

} // namespace x32::dsp
