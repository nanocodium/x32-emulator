#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "ldr/dsp_ldr.h"

namespace x32::dsp {

// Minimal ADSP-2137x (SHARC) interpreter.
//
// Memory model: unified 32-bit normal-word address space with PM (48-bit
// program memory words) and DM (32-bit data memory words) kept separate.
// Instruction field layouts follow the ADSP-21160 Instruction Set Reference
// (Type 14/17/18 formats verified against the stock 4.13 images; Type 8/12
// fields from the opcode tables; condition-code numbering and jump/call
// flag semantics are best-effort until validated by execution).
struct SharcCore {
    static constexpr std::uint32_t kMemWords = 0x100000; // 1M words

    std::vector<std::uint64_t> pm;
    std::vector<std::uint32_t> dm;
    std::vector<bool> is_code; // address holds a 48-bit instruction word
    // Sparse external memory (banks above the 1M-word internal space).
    std::unordered_map<std::uint32_t, std::uint32_t> ext_dm;
    std::unordered_map<std::uint32_t, std::uint64_t> ext_pm;

    std::uint64_t r[16] = {};   // PE X register file
    std::uint64_t s[16] = {};   // PE Y register file (SIMD)
    std::uint32_t ireg[16] = {};
    std::uint32_t mreg[16] = {};
    std::uint32_t lreg[16] = {};
    std::uint32_t breg[16] = {};
    // Secondary (alternate) register sets selected by MODE1 SRRFL (bit10,
    // R0-7), SRRFH (bit7, R8-15), SRD1L (bit4, DAG1 I/M/L/B 0-3), SRD1H
    // (bit3, 4-7), SRD2L (bit6, 8-11), SRD2H (bit5, 12-15). Inactive sets
    // are held here; a MODE1 change swaps the affected groups.
    std::uint64_t alt_r[16] = {};
    std::uint32_t alt_i[16] = {}, alt_m[16] = {}, alt_l[16] = {},
                  alt_b[16] = {};
    void set_mode1(std::uint32_t v);
    // PX bus-exchange register: PX2 = bits 63-32, PX1 = bits 31-0.
    // 48-bit memory <-> PX bits 63-16; data register <-> PX bits 63-24.
    std::uint64_t px = 0;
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
    // Multiplier result (MRF high 40 bits modeled as the high 32).
    std::uint64_t mrf = 0;
    std::uint32_t mrb = 0;
    // PEy (SIMD) status and multiplier results.
    std::uint32_t astaty = 0;
    std::uint32_t stkyy = 0;
    std::uint64_t msf = 0;
    std::uint32_t msb = 0;
    // SIMD (MODE1.PEYEN, bit 21): run an operation on PEy by swapping the
    // PEx and PEy register files / status (R<->S, ASTATx<->ASTATy, ...).
    void swap_lanes();
    bool simd() const { return (mode1 >> 21) & 1; }

    std::uint32_t pc = 0;
    std::vector<std::uint32_t> pcstack;
    struct Loop {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t count = 0;
        int cond = -1; // >=0: Type 13 DO UNTIL <cond> (not counter-based)
        // Index of this loop's start address on the PC stack. The loop-back
        // target is read from the PC stack (PRM: DO pushes the start on the
        // PC stack), so PCSTK writes retarget it, as the boot kernel does.
        std::size_t pcs = 0;
    };
    // Delayed-branch state saved when an interrupt is taken from IDLE in a
    // delay slot; RTI restores it so the branch completes afterwards.
    struct DelayCtx {
        unsigned slots = 0;
        std::uint32_t target = 0;
    };
    std::vector<DelayCtx> delay_stack;
    // Status stack (Type 20 PUSH/POP STS): MODE1 and ASTAT.
    struct StatusCtx {
        std::uint32_t mode1 = 0;
        std::uint32_t astat = 0;
    };
    std::vector<StatusCtx> status_stack;
    // ASTAT after each of the last 8 executed instructions. Arithmetic
    // (non-LCE) DO UNTIL loops decide termination from the flags after the
    // instruction executed four before the loop's last instruction (PRM:
    // 5-stage pipeline, test at e-4 while e is fetched).
    std::uint32_t astat_ring[8] = {};
    // Index of the first instruction after the last pipeline flush (taken
    // non-delayed branch, RTS/RTI, interrupt entry). If the loop-end
    // instruction is fetched fewer than 4 instructions after a flush, the
    // e-4 execute slot is a bubble and no termination test occurs.
    std::uint64_t flush_step = 0;
    std::vector<Loop> loops;
    bool idle = false;
    // Delayed branch (DB): two delay-slot instructions execute first.
    unsigned delay_slots = 0;
    std::uint32_t delay_target = 0;
    std::uint64_t steps = 0;
    std::uint64_t unsupported = 0;
    // Exploration mode: treat unknown compute opcodes as no-ops, tally them.
    bool skip_unknown = false;
    std::unordered_map<std::uint32_t, std::uint64_t> unknown_ops;

    enum class Result { ok, idle, halted, unsupported, fault };

    void reset();

    // Load a built memory map (from ldr::build_memory_map). 48-bit segments
    // go to PM decoded, everything else to DM.
    bool load(const std::vector<x32::ldr::MemorySegment>& segs,
              const std::vector<std::uint8_t>& raw, std::string* error);

    Result step(std::string* trace);

    // Interrupts (PRM Table B-2). Vectors 0-16,25-27,30+ latch in IRPTL
    // (masked by IMASK); P6I-P13I (17-24) and P17I/P18I (28/29) latch in
    // LIRPTL bits 0-9 (masked by LIRPTL bits 10-19). Taken only when
    // MODE1.IRPTEN (bit 12) is set and no interrupt is already being
    // serviced. Vector address = 0x90000 + 4*vec.
    void raise_interrupt(unsigned vec);
    bool check_interrupts(std::string* trace);
    unsigned irq_depth = 0;
    std::uint64_t interrupts_taken = 0;

    // Compute-field evaluation (single-function ops). Field layout per the
    // SHARC PRM (chapter 12): CU(22-20) | OPCODE(19-12) | Rn(11-8) | Rx(7-4)
    // | Ry(3-0); CU: 000=ALU, 001=Multiplier, 010=Shifter. Returns false
    // when the opcode is not implemented.
    bool compute(std::uint64_t inst, std::string* desc);
    bool compute_impl(std::uint64_t inst, std::string* desc);
    std::uint64_t move_only_forms = 0;
    std::uint64_t short_compute_forms = 0;

    // Type 6 immediate-shift compute: bit22=0 | OPCODE(21-16) | DATA(15-8)
    // | Rn(7-4) | Rx(3-0).
    bool compute_imm_shift(std::uint64_t inst, std::string* desc);

    // Condition-code evaluation (Table 2-4 numbering best-effort).
    bool cond_true(unsigned cond) const;

    // ---- SPORT + chained DMA peripheral model (ADSP-2137x HWR ch.2/4) ----
    // 8 SPORTs x channels A/B. TCB = {CP, C, IM, II} with the chain pointer
    // addressing II (highest word); CP bit19 = PCI. In TDM (multichannel)
    // mode even SPORTs transmit, odd SPORTs receive; words per frame =
    // popcount(channel-select). Default SPORT interrupt routing (Table 2-22).
    struct SportDma {
        bool active = false;
        std::uint32_t ii = 0, im = 0, c = 0, cp = 0;
        std::uint64_t blocks = 0;
    };
    SportDma sport_dma[8][2];
    std::uint64_t frames = 0;
    std::uint64_t sport_irqs = 0;
    // BTF (ASTAT bit18) diagnostics: TST executions and transitions.
    std::uint64_t tst_exec = 0, btf_set = 0, btf_clr = 0;
    // Distinct BOP TST/XOR sites: pc -> {sreg, data, pass, fail}.
    struct TstSite { std::uint32_t sreg = 0, data = 0; std::uint64_t pass = 0, fail = 0; };
    std::unordered_map<std::uint32_t, TstSite> tst_sites;
    bool sport_log = false;
    // Optional sample source for receive channels / sink for transmit.
    std::uint32_t (*rx_source)(void* ctx, unsigned sport, unsigned ch,
                               unsigned slot, std::uint64_t frame) = nullptr;
    void (*tx_sink)(void* ctx, unsigned sport, unsigned ch, unsigned slot,
                    std::uint64_t frame, std::uint32_t value) = nullptr;
    void* io_ctx = nullptr;
    // ---- SPI slave model (ADSP-2137x HWR ch.12, TIMOD=00 core mode) ----
    // Stock firmware runs the SPI as a 32-bit slave: interrupt (P1I/SPII)
    // latches when RXSPI is full; the per-block routine drains RXSPI and
    // writes TXSPI responses. Feed words via spi_feed (master clocks a
    // word in); firmware TXSPI writes accumulate in spi_tx.
    bool spi_log = false;
    mutable std::deque<std::uint32_t> spi_rx;
    mutable std::uint32_t spi_last_rx = 0;
    std::vector<std::uint32_t> spi_tx;
    // Clock one 32-bit word in from the SPI master. `wire` is the word as
    // shifted MSB-first by the master; with SPICTL.MSBF=0 the slave
    // assembles it LSB-first (bit-reversed). Returns the word the slave
    // shifted out on MISO (wire order). With SPIDMAC DMA enabled the word
    // goes to IISPI (P1I on completion if INTEN); otherwise core mode.
    std::uint32_t spi_feed(std::uint32_t wire);
    std::uint32_t spi_stat() const;
    bool spi_tx_full = false;
    std::uint32_t spi_txshift = 0; // last word loaded for transmission
    std::uint64_t spi_words = 0;
    // Put the core in SPI-slave boot reset state (boot ROM): empty memory,
    // SPICTL=0x4D22, SPIDMAC=7, IISPI=0x98000, IMSPI=1, CSPI=0x180, P1I
    // unmasked, IDLE at the reset vector awaiting the kernel DMA.
    void boot_reset_spi_slave();

    // Internal RAM (PRM ch.7 "Mixing 32-Bit Words and 48-Bit Words"): each
    // block k (base B = 0x80000 + k*0x20000) is one byte-addressed array.
    // Normal-word address a is a 48-bit word at bytes 6(a-B) for
    // instruction fetches and combined-PX transfers, and a 32-bit word at
    // bytes 4(a-B) for ordinary data accesses. Evidence: the SPI boot kernel
    // DMAs 384 normal words to 0x98000 to load 256 instructions at 0x90000,
    // and the ARM verifies the IVT by reading 0x9800C/D (expects 0x73E).
    // pm[] / dm[] are coherent decoded caches of the two views.
    static constexpr std::uint32_t kRamBase = 0x80000;
    static constexpr std::uint32_t kBlockWords = 0x20000;   // normal words
    static constexpr std::uint32_t kBlockBytes = kBlockWords * 4;
    std::vector<std::uint8_t> ram; // 4 blocks
    static bool in_ram(std::uint32_t a) {
        return a >= kRamBase && a < kRamBase + 4 * kBlockWords;
    }
    static std::uint32_t block_base(std::uint32_t a) {
        return kRamBase + ((a - kRamBase) / kBlockWords) * kBlockWords;
    }
    static bool in_ram48(std::uint32_t a) {
        return in_ram(a) && (a - block_base(a)) * 6 + 6 <= kBlockBytes;
    }
    // SYSCTL (0x30024) IMDW0-3 (bits 9-12): when set, ordinary data
    // accesses to that block are 3-column (40-bit, bits 47-8) instead of
    // 32-bit. Latched at the end of each instruction (an IOP write takes
    // effect after the instruction that issues it; the boot kernel's
    // handoff relies on a PM write and a SYSCTL write in one instruction).
    std::uint32_t imdw = 0; // bit k = IMDWk in effect
    bool wide_data(std::uint32_t a) const {
        return in_ram(a) && ((imdw >> ((a - kRamBase) / kBlockWords)) & 1) &&
               in_ram48(a);
    }
    void ram_write48(std::uint32_t n, std::uint64_t w);
    void ram_write32(std::uint32_t m, std::uint32_t v);
    // 48-bit data access helpers.
    std::uint64_t read48(std::uint32_t addr) const { return pm[addr]; }
    void write48(std::uint32_t addr, std::uint64_t w);
    // Width-aware data moves for a universal register (handles PX/PX1/
    // PX2 alignment and 48-bit vs 32-bit address ranges).
    void mem_store_ureg(bool pm_bus, std::uint32_t addr, unsigned ureg);
    void mem_load_ureg(bool pm_bus, std::uint32_t addr, unsigned ureg);
    static std::uint32_t sport_base(unsigned n);
    static std::uint32_t sport_dma_base(unsigned n, unsigned ch);
    static unsigned sport_vector(unsigned n);
    void sport_update(unsigned n);
    void sport_load_tcb(unsigned n, unsigned ch, std::uint32_t cp);
    void iop_write(std::uint32_t addr, std::uint32_t value);
    // Advance one audio frame (one sample period): every active DMA
    // channel moves one TDM frame of words.
    void sport_frame();

    // Access profiling: when non-null, per-0x40-word-page read/write counts
    // (index = addr>>6, ext addresses folded by >>6 & 0xFFFFF).
    std::unordered_map<std::uint32_t, std::uint64_t>* prof_rd = nullptr;
    std::unordered_map<std::uint32_t, std::uint64_t>* prof_wr = nullptr;

    // DAG post-modify with circular buffering (Ln != 0, MODE1.CBUFEN bit24).
    void post_mod(unsigned i, std::uint32_t delta);

    // Debug read watchpoint: counts reads of one address, remembers PCs.
    std::uint32_t watch_addr = 0xFFFFFFFFu;
    mutable std::uint64_t watch_hits = 0;
    mutable std::unordered_map<std::uint32_t, std::uint64_t> watch_pcs;
    std::uint32_t watchw_addr = 0xFFFFFFFFu;
    std::unordered_map<std::uint32_t, std::uint64_t> watchw_pcs;
    std::uint32_t cur_pc = 0; // PC of the instruction being executed

    // Storage-level write trace: every change to dm[] (32-bit view) or
    // pm[] (48-bit view) whose address is in [wt_lo, wt_hi], including
    // byte-alias updates. src: 'C' CPU, 'S' SPORT DMA, 'P' SPI DMA.
    std::uint32_t wt_lo = 1, wt_hi = 0;
    std::uint64_t wt_left = 0;
    bool wt_reads = false;              // also log reads in range
    mutable std::uint64_t rt_left = 0;
    char wr_src = 'C';
    std::uint32_t wr_addr = 0; // address issued by the access
    void wt_note(char view, std::uint32_t a, std::uint64_t old_v,
                 std::uint64_t new_v);

    std::uint32_t read_dm(std::uint32_t addr) const;
    void write_dm(std::uint32_t addr, std::uint32_t value);
    std::uint64_t read_pm(std::uint32_t addr) const;
    void write_pm(std::uint32_t addr, std::uint64_t value);

    std::uint64_t get_ureg(unsigned code) const;
    void set_ureg(unsigned code, std::uint64_t value);
    static std::string ureg_name(unsigned code);
    static std::string sreg_name(unsigned sreg);
};

} // namespace x32::dsp
