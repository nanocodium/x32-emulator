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

    std::uint32_t pc = 0;
    std::vector<std::uint32_t> pcstack;
    struct Loop {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t count = 0;
    };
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
    std::deque<std::uint32_t> spi_rx;
    std::uint32_t spi_last_rx = 0;
    std::vector<std::uint32_t> spi_tx;
    void spi_feed(std::uint32_t word);
    std::uint32_t spi_stat() const;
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
