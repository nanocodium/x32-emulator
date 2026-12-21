#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ldr/dsp_ldr.h"

namespace x32::dsp {

// High-speed, cycle- and bit-faithful ADSP-2137x (SHARC) interpreter.
//
// Memory model: unified 32-bit normal-word address space with lazy coherent
// PM (48-bit instruction/PX words) and DM (32-bit data words) views backed by
// the 4 internal SRAM blocks (0x80000..0xFFFFF).
struct SharcCore {
    static constexpr std::uint32_t kMemWords = 0x100000; // 1M words
    static constexpr std::uint32_t kRamBase = 0x80000;
    static constexpr std::uint32_t kSdramBase = 0x4000000u;
    static constexpr std::uint32_t kSdramWords = 0x400000u; // 16 MB external SDRAM window
    static constexpr std::uint32_t kBlockWords = 0x20000;   // normal words
    static constexpr std::uint32_t kBlockBytes = kBlockWords * 4;
    static constexpr std::uint32_t kPageShift = 6;
    static constexpr std::uint32_t kNumPages = kMemWords >> kPageShift;
    static constexpr std::uint32_t kDecodeBase = 0x80000;
    static constexpr std::uint32_t kDecodeEnd = 0x95556; // all valid Block-0 48-bit code

    // Pre-decoded Block-0 instruction representation (kept compact for L1/L2 locality).
    struct DecodedInst {
        std::uint64_t raw = 0;
        std::uint8_t kind = 0; // 0 = invalid/uncached
        std::uint8_t sub = 0;  // sub-operation / condition / flags
        std::uint8_t a = 0;
        std::uint8_t b = 0;
        std::uint8_t c = 0;
        std::uint8_t d = 0;
        std::uint8_t e = 0;
        std::uint8_t f = 0;
    };

    // 80-bit multiplier accumulator (bits 63..0 in lo, sign-extended bits 79..64 in hi).
    struct MrAcc {
        std::uint64_t lo = 0;
        std::int16_t hi = 0;
    };

    mutable std::vector<std::uint64_t> pm;
    std::vector<std::uint32_t> dm;
    std::vector<std::uint8_t> is_code; // address holds a 48-bit instruction word
    mutable std::vector<std::uint8_t> pm_page_valid;
    mutable std::vector<std::uint8_t> dm_page_aliased;
    mutable std::vector<DecodedInst> decode_cache;

    // Sparse external memory (banks above the 1M-word internal space) + flat SDRAM.
    mutable std::vector<std::uint32_t> sdram;
    std::unordered_map<std::uint32_t, std::uint32_t> ext_dm;
    std::unordered_map<std::uint32_t, std::uint64_t> ext_pm;

    std::uint64_t r[16] = {};   // PE X register file
    std::uint64_t s[16] = {};   // PE Y register file (SIMD)
    std::uint32_t ireg[16] = {};
    std::uint32_t mreg[16] = {};
    std::uint32_t lreg[16] = {};
    std::uint32_t breg[16] = {};
    // Secondary (alternate) register sets selected by MODE1 SRRFL/SRRFH/SRD1*/SRD2*.
    std::uint64_t alt_r[16] = {};
    std::uint32_t alt_i[16] = {}, alt_m[16] = {}, alt_l[16] = {},
                  alt_b[16] = {};
    void set_mode1(std::uint32_t v);

    // PX bus-exchange register: PX2 = bits 63-32, PX1 = bits 31-0.
    std::uint64_t px = 0;
    // ADSP-21371 Core Timer registers (ureg 0x6E = TPERIOD, 0x6F = TCOUNT).
    std::uint32_t tperiod = 0;
    std::uint32_t tcount = 0;
    std::uint32_t ustat[4] = {};
    std::uint32_t mode1 = 0;
    std::uint32_t mode2 = 0;
    std::uint32_t mmask = 0;
    std::uint32_t flags = 0;
    std::uint32_t irptl = 0;
    std::uint32_t imask = 0;
    std::uint32_t imaskp = 0;
    std::uint32_t lrptl = 0;
    std::uint32_t stky = 0;
    std::uint32_t astat = 0;
    // Independent 80-bit foreground and background accumulators on PEx and PEy.
    MrAcc mrf{}, mrb{}, msf{}, msb{};
    void swap_lanes();
    bool simd() const { return (mode1 >> 21) & 1; }

    std::uint32_t pc = 0;
    std::vector<std::uint32_t> pcstack;
    struct Loop {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t count = 0;
        int cond = -1; // >=0: Type 13 DO UNTIL <cond> (not counter-based)
        std::size_t pcs = 0;
    };
    struct DelayCtx {
        unsigned slots = 0;
        std::uint32_t target = 0;
    };
    std::vector<DelayCtx> delay_stack;
    struct StatusCtx {
        std::uint32_t mode1 = 0;
        std::uint32_t astat = 0;
        std::uint32_t astaty = 0;
    };
    std::vector<StatusCtx> status_stack;
    std::uint32_t astaty = 0;
    std::uint32_t stkyy = 0;
    std::uint32_t astat_ring[8] = {};
    std::uint64_t flush_step = 0;
    bool has_cond_loop = false;
    void refresh_cond_loop() {
        has_cond_loop = false;
        for (const auto& lp : loops) {
            if (lp.cond >= 0) {
                has_cond_loop = true;
                return;
            }
        }
    }
    std::vector<Loop> loops;
    bool idle = false;
    unsigned delay_slots = 0;
    std::uint32_t delay_target = 0;
    std::uint64_t steps = 0;
    std::uint64_t unsupported = 0;
    bool skip_unknown = false;
    std::unordered_map<std::uint32_t, std::uint64_t> unknown_ops;

    enum class Result { ok, idle, halted, unsupported, fault };
    Result last_error = Result::ok;

    void reset();
    bool load(const std::vector<x32::ldr::MemorySegment>& segs,
              const std::vector<std::uint8_t>& raw, std::string* error);

    Result step(std::string* trace);
    // High-speed execution of up to `budget` cycles (without trace). Returns
    // cycles elapsed (== budget unless stopped by unsupported/fault, check last_error).
    std::uint64_t run_cycles(std::uint64_t budget);

    // Optional native Clang-compiled JIT backend (enabled unless X32_NO_JIT=1).
    using JitRunFn = std::uint64_t (*)(SharcCore*, std::uint64_t);
    struct JitCallbacks {
        std::uint32_t (*read_dm_slow)(const SharcCore*, std::uint32_t);
        void (*write_dm_slow)(SharcCore*, std::uint32_t, std::uint32_t);
        std::uint64_t (*read_pm)(const SharcCore*, std::uint32_t);
        void (*write_pm)(SharcCore*, std::uint32_t, std::uint64_t);
        void (*invalidate_pm_for_dm)(const SharcCore*, std::uint32_t);
        void (*set_mode1)(SharcCore*, std::uint32_t);
        std::uint64_t (*get_ureg)(const SharcCore*, unsigned);
        void (*set_ureg)(SharcCore*, unsigned, std::uint64_t);
        void (*mem_load_ureg)(SharcCore*, bool, std::uint32_t, unsigned);
        void (*mem_store_ureg)(SharcCore*, bool, std::uint32_t, unsigned);
        bool (*check_interrupts)(SharcCore*);
        void (*jit_pop_loop)(SharcCore*);
        Result (*jit_step_one)(SharcCore*);
        void (*note_tst)(SharcCore*, std::uint32_t, unsigned, std::uint32_t, bool);
    };
    const JitCallbacks* jit_cb = nullptr;
    mutable JitRunFn jit_run = nullptr;
    mutable bool jit_dirty = true;
    bool jit_has_t13a = false;
    bool jit_disabled = false;
    std::vector<std::uint8_t> jit_in_cfg;
    std::vector<std::uint8_t> jit_is_leader;
    std::unordered_set<std::uint32_t> jit_extra_seeds;
    std::uint64_t jit_miss_steps = 0;
    bool jit_pending_recompile = false;
    std::uint32_t jit_stable_ticks = 0;
    bool compile_jit();
    void drop_jit() const;
    void jit_pop_loop();
    Result jit_step_one();
    std::uint64_t run_cycles_interp(std::uint64_t budget, bool stop_on_compiled);
    std::uint32_t jit_recompiles = 0;

    enum DecodeKind : std::uint8_t {
        DK_INVALID = 0,
        DK_GENERIC = 1,
        DK_NOP = 2,
        DK_IDLE = 3,
        DK_T1 = 4,
        DK_T2 = 5,
        DK_T3 = 6,
        DK_T4A = 7,
        DK_T5A = 8,
        DK_T5B = 9,
        DK_T6A = 10,
        DK_T6B = 11,
        DK_T7A = 12,
        DK_T8 = 13,
        DK_T9 = 14,
        DK_T11 = 15,
        DK_T12A = 16,
        DK_T12B = 17,
        DK_T13A = 18,
        DK_T14 = 19,
        DK_T15A = 20,
        DK_T17 = 21,
        DK_T18 = 22,
        DK_T19A = 23,
        DK_T20 = 24,
        DK_UNSUPPORTED = 25,
    };
    static void decode_word(std::uint64_t inst, DecodedInst& d);

    void raise_interrupt(unsigned vec);
    void tick_core_timer(std::uint64_t ticks = 1) {
        // MODE2 bit 5 = TIMEN (ADSP-21371 Core Timer enable).
        if (__builtin_expect((mode2 & (1u << 5)) == 0, 1) || ticks == 0) return;
        if (tcount == 0) {
            if (tperiod != 0) {
                tcount = tperiod;
            }
            return;
        }
        if (ticks < tcount) {
            tcount -= static_cast<std::uint32_t>(ticks);
            return;
        }
        const std::uint64_t after = ticks - tcount;
        if (tperiod != 0) {
            tcount = tperiod - static_cast<std::uint32_t>(after % tperiod);
        } else {
            tcount = 0;
        }
        raise_interrupt(5);   // TMZHI (timer = 0, high priority)
        raise_interrupt(31);  // TMZLI (timer = 0, low priority)
    }
    bool has_pending_interrupt() const {
        if (irq_depth > 0 || !(mode1 & (1u << 12))) return false;
        if (delay_slots && !idle) return false;
        return ((irptl & imask) | ((lrptl & (lrptl >> 10)) & 0x3FFu)) != 0;
    }
    bool check_interrupts(std::string* trace);
    unsigned irq_depth = 0;
    std::uint64_t interrupts_taken = 0;

    bool compute(std::uint64_t inst, std::string* desc);
    bool compute_impl(std::uint64_t inst, std::string* desc);
    template <bool PeY>
    bool compute_lane(std::uint64_t inst, std::string* desc);
    template <bool PeY>
    bool compute_imm_shift_lane(std::uint64_t inst, std::string* desc);
    std::uint64_t move_only_forms = 0;
    std::uint64_t short_compute_forms = 0;

    bool compute_imm_shift(std::uint64_t inst, std::string* desc);

    bool cond_true(unsigned cond) const;
    bool cond_true_with_astat(unsigned cond, std::uint32_t astat_v) const;

    struct SportDma {
        bool active = false;
        std::uint32_t ii = 0, im = 0, c = 0, cp = 0;
        std::uint64_t blocks = 0;
    };
    SportDma sport_dma[8][2];
    unsigned sport_words[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    std::uint8_t active_sport_mask = 0;
    std::uint64_t frames = 0;
    std::uint64_t sport_irqs = 0;

    bool collect_btf_stats = false;
    std::uint64_t tst_exec = 0, btf_set = 0, btf_clr = 0;
    struct TstSite { std::uint32_t sreg = 0, data = 0; std::uint64_t pass = 0, fail = 0; };
    std::unordered_map<std::uint32_t, TstSite> tst_sites;
    bool sport_log = false;

    std::uint32_t (*rx_source)(void* ctx, unsigned sport, unsigned ch,
                               unsigned slot, std::uint64_t frame) = nullptr;
    void (*tx_sink)(void* ctx, unsigned sport, unsigned ch, unsigned slot,
                    std::uint64_t frame, std::uint32_t value) = nullptr;
    void* io_ctx = nullptr;

    bool spi_log = false;
    mutable std::deque<std::uint32_t> spi_rx;
    mutable std::uint32_t spi_last_rx = 0;
    std::vector<std::uint32_t> spi_tx;
    std::uint32_t spi_feed(std::uint32_t wire);
    std::uint32_t spi_stat() const;
    bool spi_tx_full = false;
    std::uint32_t spi_txshift = 0;
    std::uint64_t spi_words = 0;
    void boot_reset_spi_slave();

    static bool in_ram(std::uint32_t a) {
        return a >= kRamBase && a < kRamBase + 4 * kBlockWords;
    }
    static std::uint32_t block_base(std::uint32_t a) {
        return kRamBase + ((a - kRamBase) & ~(kBlockWords - 1));
    }
    static bool in_ram48(std::uint32_t a) {
        return in_ram(a) && ((a - block_base(a)) <= 0x15554u);
    }

    std::uint32_t imdw = 0;
    bool imdw_pending = false;
    bool wide_data(std::uint32_t a) const {
        return in_ram(a) && ((imdw >> ((a - kRamBase) >> 17)) & 1) &&
               in_ram48(a);
    }

    void sync_pm_page(std::uint32_t page) const;
    void ensure_pm_valid(std::uint32_t addr) const {
        if (addr < kMemWords && !pm_page_valid[addr >> kPageShift]) {
            sync_pm_page(addr >> kPageShift);
        }
    }
    void sync_all_ram_pm() const;
    void invalidate_pm_for_dm(std::uint32_t m) const;
    void ram_write48(std::uint32_t n, std::uint64_t w);
    void ram_write32(std::uint32_t m, std::uint32_t v);

    std::uint64_t read48(std::uint32_t addr) const {
        if (addr >= kMemWords) return 0;
        if (in_ram48(addr)) ensure_pm_valid(addr);
        return pm[addr];
    }
    void write48(std::uint32_t addr, std::uint64_t w);
    void mem_store_ureg(bool pm_bus, std::uint32_t addr, unsigned ureg);
    void mem_load_ureg(bool pm_bus, std::uint32_t addr, unsigned ureg);

    static std::uint32_t sport_base(unsigned n);
    static std::uint32_t sport_dma_base(unsigned n, unsigned ch);
    static unsigned sport_vector(unsigned n);
    void update_sport_words(unsigned n);
    void sport_update(unsigned n);
    void sport_load_tcb(unsigned n, unsigned ch, std::uint32_t cp);
    void iop_write(std::uint32_t addr, std::uint32_t value);
    void sport_frame();

    // External Port Delay-Line DMA (DMAC0/DMAC1/CPEP0/CPEP1 -> P9I 0x90050)
    bool ep0_pending = false;
    std::uint64_t ep0_due_step = 0;
    std::uint32_t ep0_cp = 0;
    std::uint32_t ep0_dmac = 0;
    void run_ep_dma(std::uint32_t dmac, std::uint32_t cp);
    void tick_ep_dma() {
        if (ep0_pending && steps >= ep0_due_step) {
            ep0_pending = false;
            run_ep_dma(ep0_dmac, ep0_cp);
            raise_interrupt(20);
        }
    }

    std::unordered_map<std::uint32_t, std::uint64_t>* prof_rd = nullptr;
    std::unordered_map<std::uint32_t, std::uint64_t>* prof_wr = nullptr;

    void post_mod(unsigned i, std::uint32_t delta, bool force_cbuf = false);

    std::uint32_t watch_addr = 0xFFFFFFFFu;
    mutable std::uint64_t watch_hits = 0;
    mutable std::unordered_map<std::uint32_t, std::uint64_t> watch_pcs;
    std::uint32_t watchw_addr = 0xFFFFFFFFu;
    std::unordered_map<std::uint32_t, std::uint64_t> watchw_pcs;
    std::uint32_t cur_pc = 0;

    std::uint32_t wt_lo = 1, wt_hi = 0;
    std::uint64_t wt_left = 0;
    bool wt_reads = false;
    mutable std::uint64_t rt_left = 0;
    char wr_src = 'C';
    std::uint32_t wr_addr = 0;
    void wt_note(char view, std::uint32_t a, std::uint64_t old_v,
                 std::uint64_t new_v);

    bool debug_active() const {
        return prof_rd || prof_wr || wt_left || rt_left ||
               watch_addr != 0xFFFFFFFFu || watchw_addr != 0xFFFFFFFFu;
    }
    std::uint64_t slow_dm_flags() const {
        return reinterpret_cast<std::uintptr_t>(prof_rd) |
               reinterpret_cast<std::uintptr_t>(prof_wr) |
               wt_left | rt_left |
               static_cast<std::uint64_t>(watch_addr + 1u) |
               static_cast<std::uint64_t>(watchw_addr + 1u) |
               static_cast<std::uint64_t>(imdw);
    }
    mutable bool did_iop_read = false; // for spin-wait purity tracking

    std::uint32_t read_dm_slow(std::uint32_t addr) const;
    void write_dm_slow(std::uint32_t addr, std::uint32_t value);

    std::uint32_t read_dm(std::uint32_t addr) const {
        if (__builtin_expect(!slow_dm_flags() &&
                                 (addr - kRamBase) < (kMemWords - kRamBase),
                             1)) {
            return dm[addr];
        }
        if (__builtin_expect(!debug_active(), 1)) {
            if (addr >= kSdramBase && addr < kSdramBase + kSdramWords &&
                !sdram.empty()) {
                return sdram[addr - kSdramBase];
            }
        }
        return read_dm_slow(addr);
    }
    void write_dm(std::uint32_t addr, std::uint32_t value) {
        if (__builtin_expect(!slow_dm_flags() &&
                                 (addr - kRamBase) < (kMemWords - kRamBase),
                             1)) {
            dm[addr] = value;
            if (__builtin_expect(dm_page_aliased[addr >> kPageShift], 0)) {
                invalidate_pm_for_dm(addr);
            }
            return;
        }
        if (__builtin_expect(!debug_active(), 1)) {
            if (addr >= kSdramBase && addr < kSdramBase + kSdramWords &&
                !sdram.empty()) {
                sdram[addr - kSdramBase] = value;
                return;
            }
        }
        write_dm_slow(addr, value);
    }

    std::uint64_t read_pm(std::uint32_t addr) const;
    void write_pm(std::uint32_t addr, std::uint64_t value);

    std::uint64_t get_ureg(unsigned code) const;
    void set_ureg(unsigned code, std::uint64_t value);
    static std::string ureg_name(unsigned code);
    static std::string sreg_name(unsigned sreg);

private:
    const DecodedInst& fetch_decoded(std::uint32_t addr) const;
    void decode_into(std::uint32_t addr, std::uint64_t inst, DecodedInst& out) const;
    template <bool Trace>
    Result exec_inst(std::uint32_t pc_now, const DecodedInst* di, std::uint64_t inst,
                     std::string* trace, bool& did_mem_write, bool& did_branch_nonspin);
};

} // namespace x32::dsp
