#include "dsp/sharc_jit.h"
#include "dsp/jit_embedded_headers.h"
#include "dsp/sharc_core.h"
#include "dsp/sharc_ops_inl.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numeric>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace x32::dsp {

namespace {

// Bump codegen version whenever emitted code / ABI assumptions change.
std::uint64_t compute_abi_tag() {
    std::uint64_t h = 0x9E3779B97F4A7C15ull;
    auto mix = [&](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    };
    mix(7); // + counted DO loops, cold out-of-line slow helpers, -O3 -fno-math-errno, embedded headers
    mix(embedded::kEmbeddedHeadersHash);
    mix(sizeof(SharcCore));
    mix(sizeof(SharcCore::JitCallbacks));
    mix(offsetof(SharcCore, dm));
    mix(offsetof(SharcCore, sdram));
    mix(offsetof(SharcCore, dm_page_aliased));
    mix(offsetof(SharcCore, r));
    mix(offsetof(SharcCore, s));
    mix(offsetof(SharcCore, ireg));
    mix(offsetof(SharcCore, mreg));
    mix(offsetof(SharcCore, lreg));
    mix(offsetof(SharcCore, breg));
    mix(offsetof(SharcCore, ustat));
    mix(offsetof(SharcCore, mode1));
    mix(offsetof(SharcCore, mode2));
    mix(offsetof(SharcCore, flags));
    mix(offsetof(SharcCore, astat));
    mix(offsetof(SharcCore, astaty));
    mix(offsetof(SharcCore, mrf));
    mix(offsetof(SharcCore, mrb));
    mix(offsetof(SharcCore, msf));
    mix(offsetof(SharcCore, msb));
    mix(offsetof(SharcCore, pc));
    mix(offsetof(SharcCore, pcstack));
    mix(offsetof(SharcCore, loops));
    mix(offsetof(SharcCore, delay_slots));
    mix(offsetof(SharcCore, idle));
    mix(offsetof(SharcCore, steps));
    mix(offsetof(SharcCore, imdw));
    mix(offsetof(SharcCore, imdw_pending));
    mix(offsetof(SharcCore, ep0_pending));
    mix(offsetof(SharcCore, ep0_due_step));
    mix(offsetof(SharcCore, last_error));
    mix(offsetof(SharcCore, jit_dirty));
    mix(offsetof(SharcCore, jit_cb));
    return h;
}

void fnv1a_mix(std::uint64_t& h1, std::uint64_t& h2, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        const std::uint8_t b = static_cast<std::uint8_t>(v >> (8 * i));
        h1 ^= b;
        h1 *= 1099511628211ull;
        h2 ^= b ^ 0xA5u;
        h2 *= 14695981039346656037ull;
    }
}

struct LoopDesc {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
};

struct EmitCtx {
    bool fast_imdw0 = false;
    int simd_mode = -1; // -1=dynamic, 0=SISD only, 1=SIMD active
    bool flags_needed = true;
};

constexpr unsigned kFlagAlu = 1u;
constexpr unsigned kFlagMult = 2u;
constexpr unsigned kFlagShift = 4u;
constexpr unsigned kFlagAll = 7u;

bool writes_ctrl_sreg(unsigned ureg) {
    // mode1 (0x72), irptl/imask/imaskp/lrptl (0x7A..0x7D), pcstack (0x64)
    return ureg == 0x72 || (ureg >= 0x7A && ureg <= 0x7D) || ureg == 0x64;
}

bool is_inline_safe(const SharcCore::DecodedInst& di) {
    const std::uint64_t inst = di.raw;
    switch (di.kind) {
    case SharcCore::DK_NOP:
    case SharcCore::DK_T1:
    case SharcCore::DK_T2:
    case SharcCore::DK_T4A:
    case SharcCore::DK_T5B:
    case SharcCore::DK_T6A:
    case SharcCore::DK_T6B:
    case SharcCore::DK_T7A:
    case SharcCore::DK_T19A:
        return true;
    case SharcCore::DK_T3: {
        const bool d = di.sub & 1;
        return !d || !writes_ctrl_sreg(di.d);
    }
    case SharcCore::DK_T5A:
        return !writes_ctrl_sreg(di.c);
    case SharcCore::DK_T14: {
        const bool d = di.sub & 1;
        const std::uint32_t addr = static_cast<std::uint32_t>(inst);
        if (d && (writes_ctrl_sreg(di.a) || addr == 0x30024u || addr == 0x1826u)) return false;
        return true;
    }
    case SharcCore::DK_T15A: {
        const bool d = di.sub & 1;
        return !d || !writes_ctrl_sreg(di.b);
    }
    case SharcCore::DK_T17:
        return !writes_ctrl_sreg(di.a);
    case SharcCore::DK_T18: {
        const unsigned bop = di.a, sreg = di.b;
        if (bop <= 2 && (sreg == 2 || (sreg >= 0xA && sreg <= 0xD))) return false;
        return bop <= 2 || bop == 4 || bop == 5;
    }
    default:
        return false;
    }
}

bool inst_reads_lcntr(const SharcCore::DecodedInst& di) {
    auto check_ureg = [](unsigned u) { return u == 0x67 || u == 0x68; };
    switch (di.kind) {
    case SharcCore::DK_T2:
    case SharcCore::DK_T6B:
        return di.a == 0x0F;
    case SharcCore::DK_T3:
        return di.c == 0x0F || ((di.sub & 1) && check_ureg(di.d));
    case SharcCore::DK_T4A:
        return di.b == 0x0F;
    case SharcCore::DK_T5A:
        return di.a == 0x0F || check_ureg(di.b);
    case SharcCore::DK_T5B:
        return di.a == 0x0F;
    case SharcCore::DK_T6A:
        return di.c == 0x0F;
    case SharcCore::DK_T7A:
        return ((di.raw >> 33) & 0x1F) == 0x0F;
    case SharcCore::DK_T14:
        return (di.sub & 1) && check_ureg(di.a);
    case SharcCore::DK_T15A:
        return (di.sub & 1) && check_ureg(di.b);
    default:
        return false;
    }
}

bool inst_uses_simd(const SharcCore::DecodedInst& di) {
    switch (di.kind) {
    case SharcCore::DK_NOP:
    case SharcCore::DK_T18:
    case SharcCore::DK_T19A:
        return false;
    case SharcCore::DK_T14:
        return (((di.a >> 4) & 7u) == 0u) &&
               (static_cast<std::uint32_t>(di.raw) >= SharcCore::kRamBase);
    case SharcCore::DK_T15A:
        return ((di.b >> 4) & 7u) == 0u;
    case SharcCore::DK_T17:
        return ((di.a >> 4) & 7u) == 0u;
    default:
        return true;
    }
}

bool is_static_pure_spin(const SharcCore& core,
                          const std::vector<std::uint8_t>& in_cfg,
                          const std::vector<std::uint8_t>& loop_end_flag,
                          std::uint32_t b0,
                          const SharcCore::DecodedInst& di0) {
    if (di0.kind != SharcCore::DK_T8 || loop_end_flag[b0] ||
        ((di0.b >> 3) & 1) || ((di0.b >> 1) & 1)) {
        return false;
    }
    const bool is_call = (di0.b >> 4) & 1;
    const bool is_db = (di0.b >> 2) & 1;
    if (is_db || is_call) return false;
    const bool is_direct = di0.b & 1;
    const std::int32_t rel = inl::sign_extend(di0.raw & 0xFFFFFF, 24);
    const std::uint32_t target = is_direct
        ? static_cast<std::uint32_t>(di0.raw & 0xFFFFFF)
        : static_cast<std::uint32_t>(b0 + rel);
    if (target > b0 || (b0 - target) > 8) return false;
    for (std::uint32_t k = target; k < b0; ++k) {
        if (!in_cfg[k] || loop_end_flag[k]) return false;
        SharcCore::DecodedInst kd{};
        SharcCore::decode_word(core.pm[k], kd);
        if (!is_inline_safe(kd)) return false;
        if (kd.kind == SharcCore::DK_T1 || kd.kind == SharcCore::DK_T3 ||
            kd.kind == SharcCore::DK_T4A || kd.kind == SharcCore::DK_T6A ||
            kd.kind == SharcCore::DK_T14 || kd.kind == SharcCore::DK_T15A) {
            const bool is_wr = (kd.kind == SharcCore::DK_T1)
                ? (((kd.sub >> 1) & 1) || (kd.sub & 1))
                : (kd.kind == SharcCore::DK_T3) ? (kd.sub & 1)
                : (kd.kind == SharcCore::DK_T4A) ? ((kd.sub >> 1) & 1)
                : (kd.sub & 1);
            if (is_wr) return false;
        }
    }
    return true;
}

std::filesystem::path get_jit_cache_dir() {
    if (const char* env = std::getenv("X32_JIT_CACHE"); env && *env) {
        return std::filesystem::path(env);
    }
    std::error_code ec;
    auto td = std::filesystem::temp_directory_path(ec);
    if (ec || td.empty()) td = std::filesystem::path("/tmp");
    return td / "x32_jit_cache";
}

bool ensure_embedded_headers(const std::filesystem::path& inc_root) {
    struct HdrSpec {
        const char* rel_dir;
        const char* name;
        const unsigned char* data;
        std::size_t len;
    };
    const HdrSpec specs[] = {
        {"ldr", "dsp_ldr.h", embedded::kHdrDspLdr, embedded::kHdrDspLdr_len},
        {"dsp", "sharc_core.h", embedded::kHdrSharcCore, embedded::kHdrSharcCore_len},
        {"dsp", "sharc_ops_inl.h", embedded::kHdrSharcOpsInl, embedded::kHdrSharcOpsInl_len},
    };
    for (const auto& s : specs) {
        const std::filesystem::path dir = inc_root / s.rel_dir;
        const std::filesystem::path dst = dir / s.name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(dst, ec) &&
            std::filesystem::file_size(dst, ec) == s.len) {
            continue;
        }
        std::filesystem::create_directories(dir, ec);
        if (ec) return false;
        const std::filesystem::path tmp = dst.string() + ".tmp." + std::to_string(
#ifdef _WIN32
            static_cast<unsigned long>(::GetCurrentProcessId())
#else
            static_cast<unsigned long>(::getpid())
#endif
        );
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            if (!ofs || !ofs.write(reinterpret_cast<const char*>(s.data),
                                   static_cast<std::streamsize>(s.len))) {
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        std::filesystem::rename(tmp, dst, ec);
        if (ec) {
            if (std::filesystem::is_regular_file(dst, ec) &&
                std::filesystem::file_size(dst, ec) == s.len) {
                std::filesystem::remove(tmp, ec);
                continue;
            }
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    return true;
}

std::string find_jit_compiler() {
    if (const char* env = std::getenv("CXX"); env && *env) {
        return env;
    }
#ifdef _WIN32
    {
        // The compiler shipped beside this program; players have none of their own.
        char self[MAX_PATH] = {};
        const DWORD n = ::GetModuleFileNameA(nullptr, self, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            const auto bin = std::filesystem::path(self).parent_path() / "compiler" / "ucrt64" / "bin";
            const auto own = bin / "g++.exe";
            std::error_code ec;
            if (std::filesystem::is_regular_file(own, ec)) {
                static std::once_flag once;
                std::call_once(once, [&] { // cc1plus finds its DLLs through PATH
                    const char* path = std::getenv("PATH");
                    ::SetEnvironmentVariableA("PATH", (bin.string() + ";" + (path ? path : "")).c_str());
                });
                return own.string();
            }
        }
    }
    const char* cands[] = {"clang++.exe", "g++.exe", "clang++", "g++"};
    for (const char* c : cands) {
        char buf[MAX_PATH] = {};
        if (::SearchPathA(nullptr, c, ".exe", MAX_PATH, buf, nullptr) > 0) {
            return std::string(buf);
        }
    }
#else
    const char* abs_cands[] = {
#ifdef __APPLE__
        "/usr/bin/clang++", "/opt/homebrew/opt/llvm/bin/clang++", "/usr/local/bin/clang++",
#else
        "/usr/bin/clang++", "/usr/bin/g++", "/usr/local/bin/clang++", "/usr/local/bin/g++",
#endif
    };
    for (const char* c : abs_cands) {
        if (::access(c, X_OK) == 0) return c;
    }
    const char* path_env = std::getenv("PATH");
    if (path_env) {
        const char* names[] = {"clang++", "g++"};
        for (const char* name : names) {
            std::string pstr(path_env);
            std::size_t start = 0;
            while (start <= pstr.size()) {
                std::size_t sep = pstr.find(':', start);
                std::string dir = (sep == std::string::npos) ? pstr.substr(start) : pstr.substr(start, sep - start);
                if (!dir.empty()) {
                    std::string full = dir + "/" + name;
                    if (::access(full.c_str(), X_OK) == 0) return full;
                }
                if (sep == std::string::npos) break;
                start = sep + 1;
            }
        }
    }
#endif
    return {};
}

unsigned cond_flag_reads(unsigned cond) {
    if (cond == 0x1Fu) return 0u;
    const unsigned c4 = cond & 0xFu;
    if (c4 <= 4u) return kFlagAlu;
    if (c4 <= 6u) return kFlagMult;
    if (c4 <= 8u) return kFlagShift;
    return 0u;
}

unsigned alu_op_writes(unsigned op) {
    if ((op & 0xF0) == 0x70 || (op & 0xF0) == 0xF0) return kFlagAlu;
    switch (op) {
    case 0x01: case 0x02: case 0x05: case 0x06: case 0x09:
    case 0x0A: case 0x0B: case 0x21: case 0x22: case 0x25:
    case 0x26: case 0x29: case 0x2A: case 0x30:
    case 0x40: case 0x41: case 0x42: case 0x43:
    case 0x61: case 0x62:
    case 0x81: case 0x82: case 0x89: case 0x8A:
    case 0x91: case 0x92: case 0xA1: case 0xA2: case 0xA5:
    case 0xB0: case 0xBD: case 0xC1: case 0xC4: case 0xC5: case 0xC9:
    case 0xCA: case 0xCD: case 0xD9: case 0xDA: case 0xDD:
    case 0xE0: case 0xE1: case 0xE2: case 0xE3:
        return kFlagAlu;
    case 0x44: case 0x48: case 0x4C: case 0x64: case 0x6C: case 0xCC:
        return kFlagShift;
    default:
        return 0u;
    }
}

// Compute ASTAT read/kill/candidate-write bitmasks for an inline-safe inst.
void inst_flag_io(const SharcCore::DecodedInst& di, unsigned& reads,
                  unsigned& writes_cand, unsigned& kills) {
    reads = 0;
    writes_cand = 0;
    kills = 0;
    const std::uint64_t inst = di.raw;
    unsigned cond = 0x1Fu;
    bool has_compute = false;
    bool is_imm_shift = false;

    switch (di.kind) {
    case SharcCore::DK_T1:
        has_compute = true;
        break;
    case SharcCore::DK_T2:
        cond = di.a;
        has_compute = true;
        break;
    case SharcCore::DK_T3: {
        cond = di.c;
        has_compute = true;
        const bool d = di.sub & 1;
        if (d && (di.d == 0x76 || di.d == 0x77)) reads |= kFlagAll;
        if (!d && (di.d == 0x76 || di.d == 0x77)) kills |= kFlagAll;
        break;
    }
    case SharcCore::DK_T4A:
        cond = di.b;
        has_compute = true;
        break;
    case SharcCore::DK_T5A:
        cond = di.a;
        has_compute = true;
        if (di.b == 0x76 || di.b == 0x77) reads |= kFlagAll;
        if (cond == 0x1Fu && (di.c == 0x76 || di.c == 0x77)) kills |= kFlagAll;
        break;
    case SharcCore::DK_T5B:
        cond = di.a;
        has_compute = true;
        break;
    case SharcCore::DK_T6A:
        cond = di.c;
        has_compute = true;
        is_imm_shift = true;
        break;
    case SharcCore::DK_T6B:
        cond = di.a;
        has_compute = true;
        is_imm_shift = true;
        break;
    case SharcCore::DK_T7A:
        cond = static_cast<unsigned>((inst >> 33) & 0x1Fu);
        has_compute = true;
        break;
    case SharcCore::DK_T14:
        if ((di.sub & 1) && (di.a == 0x76 || di.a == 0x77)) reads |= kFlagAll;
        if (!(di.sub & 1) && (di.a == 0x76 || di.a == 0x77)) kills |= kFlagAll;
        break;
    case SharcCore::DK_T15A:
        if ((di.sub & 1) && (di.b == 0x76 || di.b == 0x77)) reads |= kFlagAll;
        if (!(di.sub & 1) && (di.b == 0x76 || di.b == 0x77)) kills |= kFlagAll;
        break;
    case SharcCore::DK_T17:
        if (di.a == 0x76 || di.a == 0x77) kills |= kFlagAll;
        break;
    case SharcCore::DK_T18:
        if (di.b == 6 || di.b == 7) {
            if (di.a <= 2) reads |= kFlagAll; // read-modify-write sreg 6/7
            else reads |= kFlagAll;
        }
        break;
    default:
        break;
    }

    reads |= cond_flag_reads(cond);
    if (has_compute) {
        if (is_imm_shift) {
            const unsigned oo = static_cast<unsigned>((inst >> 16) & 0x3Fu) << 2;
            if (oo == 0x00 || oo == 0x04 || oo == 0x08 || oo == 0x20 ||
                oo == 0x24 || oo == 0x40 || oo == 0x44 || oo == 0x48 ||
                oo == 0x4C || oo == 0x64 || oo == 0x6C || oo == 0xCC) {
                writes_cand = kFlagShift;
            }
        } else if ((inst & 0x7FFFFFull) != 0) {
            const unsigned cu = static_cast<unsigned>((inst >> 20) & 7u);
            const unsigned op = static_cast<unsigned>((inst >> 12) & 0xFFu);
            if (cu == 0) {
                if (op == 0x05 || op == 0x06 || op == 0x25 || op == 0x26) {
                    reads |= kFlagAlu;
                }
                writes_cand = alu_op_writes(op);
            } else if (cu == 1) {
                if (op == 0x30 || (op & 0xC0) != 0) writes_cand = kFlagMult;
            } else if (cu == 2) {
                if (op == 0x00 || op == 0x04 || op == 0x08 || op == 0x20 ||
                    op == 0x24 || op == 0x40 || op == 0x44 || op == 0x48 ||
                    op == 0x4C || op == 0x64 || op == 0x6C || op == 0xCC) {
                    writes_cand = kFlagShift;
                }
            } else if (cu >= 4) {
                writes_cand = kFlagAlu | kFlagMult;
            }
        }
    }
    if (cond == 0x1Fu) kills |= writes_cand;
}

std::vector<std::uint8_t> compute_block_flag_liveness(
    const SharcCore& core, std::uint32_t b0, std::uint32_t b1,
    bool has_t13a) {
    const std::size_t n = b1 - b0 + 1;
    if (has_t13a) return std::vector<std::uint8_t>(n, 1);
    std::vector<std::uint8_t> need(n, 1);
    unsigned live = kFlagAll;
    for (std::size_t idx = n; idx > 0; --idx) {
        SharcCore::DecodedInst di{};
        SharcCore::decode_word(core.pm[b0 + static_cast<std::uint32_t>(idx - 1)], di);
        unsigned rd = 0, wc = 0, kl = 0;
        inst_flag_io(di, rd, wc, kl);
        need[idx - 1] = (wc & live) != 0 ? 1 : 0;
        live = (live & ~kl) | rd;
    }
    return need;
}

std::vector<std::uint8_t> compute_loop_body_flag_liveness(
    const SharcCore& core, std::uint32_t b0, std::uint32_t lend,
    bool has_t13a) {
    const std::size_t n = lend - b0 + 1;
    if (has_t13a) return std::vector<std::uint8_t>(n, 1);
    std::vector<unsigned> rd(n), wc(n), kl(n);
    for (std::size_t i = 0; i < n; ++i) {
        SharcCore::DecodedInst di{};
        SharcCore::decode_word(core.pm[b0 + static_cast<std::uint32_t>(i)], di);
        inst_flag_io(di, rd[i], wc[i], kl[i]);
    }
    // Two backward passes around the back-edge reach fixed point for a single basic-block loop.
    std::vector<std::uint8_t> need(n, 0);
    unsigned live = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (std::size_t idx = n; idx > 0; --idx) {
            const std::size_t k = idx - 1;
            need[k] = (wc[k] & live) != 0 ? 1 : 0;
            live = (live & ~kl[k]) | rd[k];
        }
    }
    return need;
}

const char* dm_rd_fn(const EmitCtx& ctx, bool pm_bus) {
    if (ctx.fast_imdw0) return pm_bus ? "jit_read_pm32_0(*c,dm," : "jit_read_dm0(*c,dm,";
    return pm_bus ? "jit_read_pm32(*c," : "jit_read_dm(*c,";
}

const char* dm_wr_fn(const EmitCtx& ctx, bool pm_bus) {
    if (ctx.fast_imdw0) return pm_bus ? "jit_write_pm32_0(*c,dm,aliased," : "jit_write_dm0(*c,dm,aliased,";
    return pm_bus ? "jit_write_pm32(*c," : "jit_write_dm(*c,";
}

void emit_compute(std::string& o, bool pe_y, std::uint64_t inst,
                  std::uint32_t pc_now, bool flags_needed) {
    if ((inst & 0x7FFFFFull) == 0) return;
    const unsigned cu = static_cast<unsigned>((inst >> 20) & 7);
    const unsigned op = static_cast<unsigned>((inst >> 12) & 0xFF);
    const unsigned rn = static_cast<unsigned>((inst >> 8) & 0xF);
    const unsigned rx = static_cast<unsigned>((inst >> 4) & 0xF);
    const unsigned ry = static_cast<unsigned>(inst & 0xF);
    const char* py = pe_y ? "true" : "false";
    const char* fl = flags_needed ? "true" : "false";
    char buf[256];

    if (cu >= 6) {
        const unsigned rs = static_cast<unsigned>((inst >> 16) & 0xF);
        const unsigned rm = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned xm = static_cast<unsigned>((inst >> 6) & 3);
        const unsigned ym = 4 + static_cast<unsigned>((inst >> 4) & 3);
        const unsigned xa = 8 + static_cast<unsigned>((inst >> 2) & 3);
        const unsigned ya = 12 + static_cast<unsigned>(inst & 3);
        std::snprintf(buf, sizeof(buf),
                      "compute_cu%u<%s,%s>(*c,%u,%u,%u,%u,%u,%u,%u);",
                      cu == 7 ? 7u : 6u, py, fl, rs, rm, ra, xm, ym, xa, ya);
        o += buf;
    } else if (cu >= 4) {
        const unsigned cop = static_cast<unsigned>((inst >> 16) & 0x3F);
        const unsigned rm = static_cast<unsigned>((inst >> 12) & 0xF);
        const unsigned ra = static_cast<unsigned>((inst >> 8) & 0xF);
        const unsigned xm = static_cast<unsigned>((inst >> 6) & 3);
        const unsigned ym = 4 + static_cast<unsigned>((inst >> 4) & 3);
        const unsigned xa = 8 + static_cast<unsigned>((inst >> 2) & 3);
        const unsigned ya = 12 + static_cast<unsigned>(inst & 3);
        std::snprintf(buf, sizeof(buf),
                      "if(!compute_mf<%s,%u,%s>(*c,%u,%u,%u,%u,%u,%u)){c->pc=0x%xu;"
                      "if(!c->skip_unknown){++c->unsupported;c->last_error=SharcCore::Result::unsupported;return done;}}",
                      py, cop, fl, rm, ra, xm, ym, xa, ya, pc_now);
        o += buf;
    } else if (cu == 1) {
        std::snprintf(buf, sizeof(buf),
                      "if(!compute_mult<%s,0x%xu,%s>(*c,%u,%u,%u)){c->pc=0x%xu;"
                      "if(!c->skip_unknown){++c->unsupported;c->last_error=SharcCore::Result::unsupported;return done;}}",
                      py, op, fl, rn, rx, ry, pc_now);
        o += buf;
    } else if (cu == 2) {
        std::snprintf(buf, sizeof(buf),
                      "if(!compute_shifter<%s,2,0x%xu,%s>(*c,%u,%u,%u)){c->pc=0x%xu;"
                      "if(!c->skip_unknown){++c->unsupported;c->last_error=SharcCore::Result::unsupported;return done;}}",
                      py, op, fl, rn, rx, ry, pc_now);
        o += buf;
    } else if (cu == 0) {
        std::snprintf(buf, sizeof(buf),
                      "if(!compute_alu<%s,0x%xu,%s>(*c,0x%llxull,%u,%u,%u)){c->pc=0x%xu;"
                      "if(!c->skip_unknown){++c->unsupported;c->last_error=SharcCore::Result::unsupported;return done;}}",
                      py, op, fl, static_cast<unsigned long long>(inst), rn, rx, ry, pc_now);
        o += buf;
    } else {
        std::snprintf(buf, sizeof(buf),
                      "c->pc=0x%xu;++c->unsupported;c->last_error=SharcCore::Result::unsupported;return done;",
                      pc_now);
        o += buf;
    }
}

void emit_imm_shift(std::string& o, bool pe_y, std::uint64_t inst,
                    std::uint32_t pc_now, bool flags_needed) {
    const unsigned op6 = static_cast<unsigned>((inst >> 16) & 0x3F);
    const unsigned data = static_cast<unsigned>((inst >> 8) & 0xFF);
    const unsigned dataex = ((inst >> 45) & 7) == 4
                                ? static_cast<unsigned>((inst >> 27) & 0xF)
                                : static_cast<unsigned>((inst >> 24) & 0xF);
    const unsigned data12 = (dataex << 8) | data;
    const unsigned rn = static_cast<unsigned>((inst >> 4) & 0xF);
    const unsigned rx = static_cast<unsigned>(inst & 0xF);
    const unsigned oo = op6 << 2;
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "if(!compute_imm_shift<%s,0x%xu,%s>(*c,0x%xu,%u,%u)){c->pc=0x%xu;"
                  "++c->unsupported;c->last_error=SharcCore::Result::unsupported;return done;}",
                  pe_y ? "true" : "false", oo, flags_needed ? "true" : "false",
                  data12, rn, rx, pc_now);
    o += buf;
}

void emit_simd_open(std::string& o, int simd_mode) {
    if (simd_mode == 1) o += "{";
    else o += "if(__builtin_expect(c->simd(),0)){";
}

void emit_inline_inst(std::string& o, std::uint32_t pc_now,
                      const SharcCore::DecodedInst& di,
                      bool need_ring, int step_off,
                      const EmitCtx& ctx) {
    const std::uint64_t inst = di.raw;
    const bool fn = ctx.flags_needed;
    const bool may_y = (ctx.simd_mode != 0);
    const bool always_y = (ctx.simd_mode == 1);
    char b[2048];
    o += "{";
    switch (di.kind) {
    case SharcCore::DK_NOP:
        break;

    case SharcCore::DK_T1: {
        const bool dmd = (di.sub >> 1) & 1;
        const bool pmd = di.sub & 1;
        const unsigned dmi = di.a, dmm = di.b, dreg = di.c;
        const unsigned pmi = di.d, pmm = di.e, pdreg = di.f;
        std::snprintf(b, sizeof(b),
                      "uint32_t dma=c->ireg[%u],pma=c->ireg[%u];"
                      "uint64_t dms=c->r[%u],pms=c->r[%u];",
                      dmi, 8 + pmi, dreg, pdreg);
        o += b;
        if (!dmd) {
            o += "uint64_t dml="; o += dm_rd_fn(ctx, false); o += "dma);";
        }
        if (!pmd) {
            o += "uint64_t pml="; o += dm_rd_fn(ctx, true); o += "pma);";
        }
        emit_compute(o, false, inst, pc_now, fn);
        if (dmd) {
            o += dm_wr_fn(ctx, false); o += "dma,uint32_t(dms));";
        } else {
            std::snprintf(b, sizeof(b), "c->r[%u]=dml;", dreg);
            o += b;
        }
        if (pmd) {
            o += dm_wr_fn(ctx, true); o += "pma,uint32_t(pms));";
        } else {
            std::snprintf(b, sizeof(b), "c->r[%u]=pml;", pdreg);
            o += b;
        }
        if (may_y) {
            emit_simd_open(o, ctx.simd_mode);
            std::snprintf(b, sizeof(b),
                          "uint32_t yd=%s?dma:dma+1,yp=%s?pma:pma+1;"
                          "uint64_t ydms=c->s[%u],ypms=c->s[%u];",
                          (!dmd && dmi == 1) ? "((c->mode1>>23)&1)" : "false",
                          (!pmd && pmi == 1) ? "((c->mode1>>22)&1)" : "false",
                          dreg, pdreg);
            o += b;
            if (!dmd) {
                o += "uint64_t ydml="; o += dm_rd_fn(ctx, false); o += "yd);";
            }
            if (!pmd) {
                o += "uint64_t ypml="; o += dm_rd_fn(ctx, true); o += "yp);";
            }
            emit_compute(o, true, inst, pc_now, fn);
            if (dmd) {
                o += dm_wr_fn(ctx, false); o += "yd,uint32_t(ydms));";
            } else {
                std::snprintf(b, sizeof(b), "c->s[%u]=ydml;", dreg);
                o += b;
            }
            if (pmd) {
                o += dm_wr_fn(ctx, true); o += "yp,uint32_t(ypms));";
            } else {
                std::snprintf(b, sizeof(b), "c->s[%u]=ypml;", pdreg);
                o += b;
            }
            o += "}";
        }
        std::snprintf(b, sizeof(b),
                      "post_mod_fast(*c,%u,c->mreg[%u]);"
                      "post_mod_fast(*c,%u,c->mreg[%u]);",
                      dmi, dmm, 8 + pmi, 8 + pmm);
        o += b;
        break;
    }

    case SharcCore::DK_T2:
    case SharcCore::DK_T6B: {
        const unsigned cond = di.a;
        const bool is_imm = (di.kind == SharcCore::DK_T6B);
        if (cond != 0x1F) {
            std::snprintf(b, sizeof(b), "if(cond_eval_c<%u>(*c,c->astat)){", cond);
            o += b;
        }
        if (is_imm) emit_imm_shift(o, false, inst, pc_now, fn);
        else emit_compute(o, false, inst, pc_now, fn);
        if (cond != 0x1F) o += "}";
        if (may_y) {
            if (always_y && cond == 0x1F) {
                o += "{";
            } else if (always_y) {
                std::snprintf(b, sizeof(b), "if(cond_eval_c<%u>(*c,c->astaty)){", cond);
                o += b;
            } else {
                std::snprintf(b, sizeof(b),
                              "if(__builtin_expect(c->simd()&&cond_eval_c<%u>(*c,c->astaty),0)){",
                              cond);
                o += b;
            }
            if (is_imm) emit_imm_shift(o, true, inst, pc_now, fn);
            else emit_compute(o, true, inst, pc_now, fn);
            o += "}";
        }
        break;
    }

    case SharcCore::DK_T3: {
        const unsigned i = di.a, m = di.b, cond = di.c, ureg = di.d;
        const bool u_bit = (di.sub >> 2) & 1;
        const bool g = (di.sub >> 1) & 1;
        const bool d = di.sub & 1;
        const bool is_dreg = ((ureg >> 4) & 7) == 0;
        const unsigned ia = i + (g ? 8 : 0), ma = m + (g ? 8 : 0);
        if (may_y) {
            std::snprintf(b, sizeof(b),
                          "bool xt=cond_eval_c<%u>(*c,c->astat),"
                          "yt=%scond_eval_c<%u>(*c,c->astaty);"
                          "if(xt||yt){uint32_t addr=%s;",
                          cond, always_y ? "" : "c->simd()&&", cond,
                          u_bit ? ("c->ireg[" + std::to_string(ia) + "]").c_str()
                                : ("(c->ireg[" + std::to_string(ia) + "]+c->mreg[" + std::to_string(ma) + "])").c_str());
        } else {
            std::snprintf(b, sizeof(b),
                          "if(cond_eval_c<%u>(*c,c->astat)){uint32_t addr=%s;{",
                          cond,
                          u_bit ? ("c->ireg[" + std::to_string(ia) + "]").c_str()
                                : ("(c->ireg[" + std::to_string(ia) + "]+c->mreg[" + std::to_string(ma) + "])").c_str());
        }
        o += b;
        if (may_y) o += "if(xt){";
        o += "uint64_t val=0;";
        if (ureg == 0x6B) {
            if (d) o += "slow_mem_store_ureg(*c," + std::string(g ? "true" : "false") + ",addr,0x6B);";
            emit_compute(o, false, inst, pc_now, fn);
            if (!d) o += "slow_mem_load_ureg(*c," + std::string(g ? "true" : "false") + ",addr,0x6B);";
        } else {
            if (d) {
                std::snprintf(b, sizeof(b), "val=get_ureg_c<%u>(*c);", ureg);
                o += b;
            } else {
                o += "val="; o += dm_rd_fn(ctx, g); o += "addr);";
            }
            emit_compute(o, false, inst, pc_now, fn);
            if (d) {
                o += dm_wr_fn(ctx, g); o += "addr,uint32_t(val));";
            } else {
                std::snprintf(b, sizeof(b), "set_ureg_c<%u>(*c,val);", ureg);
                o += b;
            }
        }
        o += "}";
        if (may_y) {
            o += always_y ? "if(yt){" : "if(__builtin_expect(yt,0)){";
            std::snprintf(b, sizeof(b), "uint32_t ya=%s?addr:addr+1;",
                          (!d && i == 1) ? (g ? "((c->mode1>>22)&1)" : "((c->mode1>>23)&1)") : "false");
            o += b;
            if (is_dreg) {
                if (d) {
                    std::snprintf(b, sizeof(b), "uint64_t yv=c->s[%u];", ureg & 0xF);
                    o += b;
                } else {
                    o += "uint64_t yv="; o += dm_rd_fn(ctx, g); o += "ya);";
                }
            }
            emit_compute(o, true, inst, pc_now, fn);
            if (is_dreg) {
                if (d) {
                    o += dm_wr_fn(ctx, g); o += "ya,uint32_t(yv));";
                } else {
                    std::snprintf(b, sizeof(b), "c->s[%u]=yv;", ureg & 0xF);
                    o += b;
                }
            }
            o += "}";
        }
        if (u_bit) {
            std::snprintf(b, sizeof(b), "post_mod_fast(*c,%u,c->mreg[%u]);", ia, ma);
            o += b;
        }
        o += "}";
        break;
    }

    case SharcCore::DK_T4A: {
        const bool g = (di.sub >> 2) & 1;
        const bool d = (di.sub >> 1) & 1;
        const bool u = di.sub & 1;
        const unsigned i = di.a + (g ? 8 : 0);
        const unsigned cond = di.b;
        const std::int32_t data6 = di.c;
        const std::int32_t off = (data6 & 0x20) ? data6 - 0x40 : data6;
        const unsigned dreg = di.d;
        const std::string addr_expr = u
            ? ("c->ireg[" + std::to_string(i) + "]")
            : ("uint32_t(c->ireg[" + std::to_string(i) + "]+int32_t(" + std::to_string(off) + "))");
        if (may_y) {
            std::snprintf(b, sizeof(b),
                          "bool xt=cond_eval_c<%u>(*c,c->astat),"
                          "yt=%scond_eval_c<%u>(*c,c->astaty);"
                          "if(xt||yt){uint32_t addr=%s;if(xt){",
                          cond, always_y ? "" : "c->simd()&&", cond, addr_expr.c_str());
        } else {
            std::snprintf(b, sizeof(b),
                          "if(cond_eval_c<%u>(*c,c->astat)){uint32_t addr=%s;{",
                          cond, addr_expr.c_str());
        }
        o += b;
        if (d) { std::snprintf(b, sizeof(b), "uint64_t val=c->r[%u];", dreg); o += b; }
        else { o += "uint64_t val="; o += dm_rd_fn(ctx, g); o += "addr);"; }
        emit_compute(o, false, inst, pc_now, fn);
        if (d) { o += dm_wr_fn(ctx, g); o += "addr,uint32_t(val));"; }
        else { std::snprintf(b, sizeof(b), "c->r[%u]=val;", dreg); o += b; }
        o += "}";
        if (may_y) {
            o += always_y ? "if(yt){" : "if(__builtin_expect(yt,0)){";
            std::snprintf(b, sizeof(b), "uint32_t ya=%s?addr:addr+1;",
                          (!d && (i & 7) == 1) ? (g ? "((c->mode1>>22)&1)" : "((c->mode1>>23)&1)") : "false");
            o += b;
            if (d) { std::snprintf(b, sizeof(b), "uint64_t yv=c->s[%u];", dreg); o += b; }
            else { o += "uint64_t yv="; o += dm_rd_fn(ctx, g); o += "ya);"; }
            emit_compute(o, true, inst, pc_now, fn);
            if (d) { o += dm_wr_fn(ctx, g); o += "ya,uint32_t(yv));"; }
            else { std::snprintf(b, sizeof(b), "c->s[%u]=yv;", dreg); o += b; }
            o += "}";
        }
        if (u) {
            std::snprintf(b, sizeof(b), "post_mod_fast(*c,%u,uint32_t(int32_t(%d)));", i, off);
            o += b;
        }
        o += "}";
        break;
    }

    case SharcCore::DK_T5A: {
        const unsigned cond = di.a, src = di.b, dest = di.c;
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
        if (may_y) {
            std::snprintf(b, sizeof(b),
                          "bool xt=cond_eval_c<%u>(*c,c->astat),"
                          "yt=%scond_eval_c<%u>(*c,c->astaty);"
                          "if(xt||yt){uint64_t sx=get_ureg_c<%u>(*c),"
                          "sy=yt?get_ureg_c<%u>(*c):0;",
                          cond, always_y ? "" : "c->simd()&&", cond, src, comp(src));
            o += b;
            o += "if(xt){";
            emit_compute(o, false, inst, pc_now, fn);
            o += "}";
            o += always_y ? "if(yt){" : "if(__builtin_expect(yt,0)){";
            emit_compute(o, true, inst, pc_now, fn);
            o += "}";
            std::snprintf(b, sizeof(b), "if(xt)set_ureg_c<%u>(*c,sx);", dest);
            o += b;
            if (is_comp(dest)) {
                std::snprintf(b, sizeof(b), "%sset_ureg_c<%u>(*c,sy);",
                              always_y ? "if(yt)" : "if(__builtin_expect(yt,0))", comp(dest));
                o += b;
            }
            o += "}";
        } else {
            if (cond != 0x1F) {
                std::snprintf(b, sizeof(b), "if(cond_eval_c<%u>(*c,c->astat)){", cond);
                o += b;
            }
            std::snprintf(b, sizeof(b), "uint64_t sx=get_ureg_c<%u>(*c);", src);
            o += b;
            emit_compute(o, false, inst, pc_now, fn);
            std::snprintf(b, sizeof(b), "set_ureg_c<%u>(*c,sx);", dest);
            o += b;
            if (cond != 0x1F) o += "}";
        }
        break;
    }

    case SharcCore::DK_T5B: {
        const unsigned cond = di.a, cdreg = di.b, dreg = di.c;
        if (may_y) {
            std::snprintf(b, sizeof(b),
                          "bool xt=cond_eval_c<%u>(*c,c->astat),"
                          "yt=%scond_eval_c<%u>(*c,c->astaty);"
                          "if(xt||yt){uint64_t oldr=c->r[%u],olds=c->s[%u];if(xt){",
                          cond, always_y ? "" : "c->simd()&&", cond, dreg, cdreg);
            o += b;
            emit_compute(o, false, inst, pc_now, fn);
            o += "}";
            o += always_y ? "if(yt){" : "if(__builtin_expect(yt,0)){";
            emit_compute(o, true, inst, pc_now, fn);
            o += "}";
            std::snprintf(b, sizeof(b),
                          "if(xt)c->r[%u]=olds;if(%syt:xt)c->s[%u]=oldr;}",
                          dreg, always_y ? "" : "c->simd()?", cdreg);
            o += b;
        } else {
            std::snprintf(b, sizeof(b),
                          "if(cond_eval_c<%u>(*c,c->astat)){uint64_t oldr=c->r[%u],olds=c->s[%u];",
                          cond, dreg, cdreg);
            o += b;
            emit_compute(o, false, inst, pc_now, fn);
            std::snprintf(b, sizeof(b), "c->r[%u]=olds;c->s[%u]=oldr;}", dreg, cdreg);
            o += b;
        }
        break;
    }

    case SharcCore::DK_T6A: {
        const bool g = (di.sub >> 1) & 1;
        const bool d = di.sub & 1;
        const unsigned i = di.a + (g ? 8 : 0), m = di.b + (g ? 8 : 0);
        const unsigned cond = di.c, dreg = di.d;
        if (may_y) {
            std::snprintf(b, sizeof(b),
                          "bool xt=cond_eval_c<%u>(*c,c->astat),"
                          "yt=%scond_eval_c<%u>(*c,c->astaty);"
                          "if(xt||yt){uint32_t addr=c->ireg[%u];if(xt){",
                          cond, always_y ? "" : "c->simd()&&", cond, i);
        } else {
            std::snprintf(b, sizeof(b),
                          "if(cond_eval_c<%u>(*c,c->astat)){uint32_t addr=c->ireg[%u];{",
                          cond, i);
        }
        o += b;
        if (d) { std::snprintf(b, sizeof(b), "uint64_t val=c->r[%u];", dreg); o += b; }
        else { o += "uint64_t val="; o += dm_rd_fn(ctx, g); o += "addr);"; }
        emit_imm_shift(o, false, inst, pc_now, fn);
        if (d) { o += dm_wr_fn(ctx, g); o += "addr,uint32_t(val));"; }
        else { std::snprintf(b, sizeof(b), "c->r[%u]=val;", dreg); o += b; }
        o += "}";
        if (may_y) {
            o += always_y ? "if(yt){" : "if(__builtin_expect(yt,0)){";
            std::snprintf(b, sizeof(b), "uint32_t ya=%s?addr:addr+1;",
                          (!d && (i & 7) == 1) ? (g ? "((c->mode1>>22)&1)" : "((c->mode1>>23)&1)") : "false");
            o += b;
            if (d) { std::snprintf(b, sizeof(b), "uint64_t yv=c->s[%u];", dreg); o += b; }
            else { o += "uint64_t yv="; o += dm_rd_fn(ctx, g); o += "ya);"; }
            emit_imm_shift(o, true, inst, pc_now, fn);
            if (d) { o += dm_wr_fn(ctx, g); o += "ya,uint32_t(yv));"; }
            else { std::snprintf(b, sizeof(b), "c->s[%u]=yv;", dreg); o += b; }
            o += "}";
        }
        std::snprintf(b, sizeof(b), "post_mod_fast(*c,%u,c->mreg[%u]);}", i, m);
        o += b;
        break;
    }

    case SharcCore::DK_T7A: {
        const unsigned g = static_cast<unsigned>((inst >> 38) & 1);
        const unsigned cond = static_cast<unsigned>((inst >> 33) & 0x1F);
        const unsigned is_low = static_cast<unsigned>((inst >> 30) & 7);
        const unsigned id_low = is_low ^ static_cast<unsigned>((inst >> 24) & 7);
        const unsigned ii = is_low + (g ? 8 : 0), id = id_low + (g ? 8 : 0);
        const unsigned mm = static_cast<unsigned>((inst >> 27) & 7) + (g ? 8 : 0);
        if (may_y) {
            std::snprintf(b, sizeof(b),
                          "bool xt=cond_eval_c<%u>(*c,c->astat),"
                          "yt=%scond_eval_c<%u>(*c,c->astaty);"
                          "if(xt||yt){",
                          cond, always_y ? "" : "c->simd()&&", cond);
        } else {
            std::snprintf(b, sizeof(b), "if(cond_eval_c<%u>(*c,c->astat)){", cond);
        }
        o += b;
        if (id == ii) {
            std::snprintf(b, sizeof(b), "post_mod_fast(*c,%u,c->mreg[%u],true);", ii, mm);
            o += b;
        } else {
            std::snprintf(b, sizeof(b),
                          "uint32_t sv=c->ireg[%u];post_mod_fast(*c,%u,c->mreg[%u],true);"
                          "uint32_t nv=c->ireg[%u];c->ireg[%u]=sv;c->ireg[%u]=nv;",
                          ii, ii, mm, ii, ii, id);
            o += b;
        }
        if (may_y) o += "if(xt){";
        emit_compute(o, false, inst, pc_now, fn);
        if (may_y) {
            o += "}";
            o += always_y ? "if(yt){" : "if(__builtin_expect(yt,0)){";
            emit_compute(o, true, inst, pc_now, fn);
            o += "}";
        }
        o += "}";
        break;
    }

    case SharcCore::DK_T14: {
        const bool g = (di.sub >> 1) & 1, d = di.sub & 1;
        const unsigned ureg = di.a;
        const std::uint32_t addr = static_cast<std::uint32_t>(inst);
        const bool is_dreg = ((ureg >> 4) & 7) == 0;
        if (ureg == 0x6B) {
            std::snprintf(b, sizeof(b), "%s(*c,%s,0x%xu,0x6Bu);",
                          d ? "slow_mem_store_ureg" : "slow_mem_load_ureg",
                          g ? "true" : "false", addr);
            o += b;
        } else if (d) {
            std::snprintf(b, sizeof(b), "%s0x%xu,uint32_t(get_ureg_c<%u>(*c)));",
                          dm_wr_fn(ctx, g), addr, ureg);
            o += b;
            if (is_dreg && may_y && addr >= SharcCore::kRamBase) {
                if (!always_y) o += "if(__builtin_expect(c->simd(),0))";
                std::snprintf(b, sizeof(b), "%s0x%xu,uint32_t(c->s[%u]));",
                              dm_wr_fn(ctx, g), addr + 1, ureg & 0xF);
                o += b;
            }
        } else {
            std::snprintf(b, sizeof(b), "set_ureg_c<%u>(*c,%s0x%xu));",
                          ureg, dm_rd_fn(ctx, g), addr);
            o += b;
            if (is_dreg && may_y && addr >= SharcCore::kRamBase) {
                if (!always_y) o += "if(__builtin_expect(c->simd(),0))";
                std::snprintf(b, sizeof(b), "c->s[%u]=%s0x%xu);",
                              ureg & 0xF, dm_rd_fn(ctx, g), addr + 1);
                o += b;
            }
        }
        break;
    }

    case SharcCore::DK_T15A: {
        const bool g = (di.sub >> 1) & 1, d = di.sub & 1;
        const unsigned i = di.a, ureg = di.b;
        const std::uint32_t off = static_cast<std::uint32_t>(inst);
        const bool is_dreg = ((ureg >> 4) & 7) == 0;
        std::snprintf(b, sizeof(b), "uint32_t addr=c->ireg[%u]+0x%xu;", i + (g ? 8 : 0), off);
        o += b;
        if (ureg == 0x6B) {
            std::snprintf(b, sizeof(b), "%s(*c,%s,addr,0x6Bu);",
                          d ? "slow_mem_store_ureg" : "slow_mem_load_ureg",
                          g ? "true" : "false");
            o += b;
        } else if (d) {
            std::snprintf(b, sizeof(b), "%saddr,uint32_t(get_ureg_c<%u>(*c)));",
                          dm_wr_fn(ctx, g), ureg);
            o += b;
            if (is_dreg && may_y) {
                o += always_y ? "if(__builtin_expect(addr>=0x80000u,1))"
                              : "if(__builtin_expect(c->simd()&&addr>=0x80000u,0))";
                std::snprintf(b, sizeof(b), "%saddr+1,uint32_t(c->s[%u]));",
                              dm_wr_fn(ctx, g), ureg & 0xF);
                o += b;
            }
        } else {
            std::snprintf(b, sizeof(b), "set_ureg_c<%u>(*c,%saddr));",
                          ureg, dm_rd_fn(ctx, g));
            o += b;
            if (is_dreg && may_y) {
                o += always_y ? "if(__builtin_expect(addr>=0x80000u,1))"
                              : "if(__builtin_expect(c->simd()&&addr>=0x80000u,0))";
                std::snprintf(b, sizeof(b), "c->s[%u]=%saddr+1);",
                              ureg & 0xF, dm_rd_fn(ctx, g));
                o += b;
            }
        }
        break;
    }

    case SharcCore::DK_T17: {
        const unsigned ureg = di.a;
        const std::uint32_t data = static_cast<std::uint32_t>(inst);
        std::snprintf(b, sizeof(b), "set_ureg_c<%u>(*c,0x%xu);", ureg, data);
        o += b;
        if (((ureg >> 4) & 7) == 0 && may_y) {
            if (!always_y) o += "if(__builtin_expect(c->simd(),0))";
            std::snprintf(b, sizeof(b), "c->s[%u]=0x%xu;", ureg & 0xF, data);
            o += b;
        }
        break;
    }

    case SharcCore::DK_T18: {
        const unsigned bop = di.a, sreg = di.b;
        const std::uint32_t data = static_cast<std::uint32_t>(inst);
        const char* rp = nullptr;
        switch (sreg) {
        case 0x0: rp = "c->ustat[0]"; break;
        case 0x1: rp = "c->ustat[1]"; break;
        case 0x2: rp = "c->mode1"; break;
        case 0x3: rp = "c->mmask"; break;
        case 0x4: rp = "c->mode2"; break;
        case 0x5: rp = "c->flags"; break;
        case 0x6: rp = "c->astat"; break;
        case 0x7: rp = "c->astaty"; break;
        case 0x8: rp = "c->stky"; break;
        case 0x9: rp = "c->stkyy"; break;
        case 0xA: rp = "c->irptl"; break;
        case 0xB: rp = "c->imask"; break;
        case 0xC: rp = "c->imaskp"; break;
        case 0xD: rp = "c->lrptl"; break;
        case 0xE: rp = "c->ustat[2]"; break;
        case 0xF: rp = "c->ustat[3]"; break;
        default: break;
        }
        if (rp) {
            if (bop <= 2) {
                if (sreg == 2) {
                    const char* op = (bop == 0) ? "|" : (bop == 1) ? "&~" : "^";
                    std::snprintf(b, sizeof(b), "slow_set_mode1(*c,c->mode1%s0x%xu);", op, data);
                } else if (bop == 0) {
                    std::snprintf(b, sizeof(b), "%s|=0x%xu;", rp, data);
                } else if (bop == 1) {
                    std::snprintf(b, sizeof(b), "%s&=~0x%xu;", rp, data);
                } else {
                    std::snprintf(b, sizeof(b), "%s^=0x%xu;", rp, data);
                }
                o += b;
            } else {
                std::string conds;
                if (bop == 4) {
                    char cb[64]; std::snprintf(cb, sizeof(cb), "((cur&0x%xu)==0x%xu)", data, data); conds = cb;
                } else {
                    char cb[64]; std::snprintf(cb, sizeof(cb), "(cur==0x%xu)", data); conds = cb;
                }
                std::snprintf(b, sizeof(b),
                              "++c->tst_exec;uint32_t cur=%s;bool ok=%s;"
                              "if(__builtin_expect(c->collect_btf_stats,0))c->jit_cb->note_tst(c,0x%xu,%u,0x%xu,ok);"
                              "if(ok){if(!(c->astat&(1u<<18)))++c->btf_set;c->astat|=1u<<18;}"
                              "else{if(c->astat&(1u<<18))++c->btf_clr;c->astat&=~(1u<<18);}",
                              rp, conds.c_str(), pc_now, sreg, data);
                o += b;
            }
        }
        break;
    }

    case SharcCore::DK_T19A: {
        const unsigned rev = static_cast<unsigned>((inst >> 39) & 1);
        const unsigned g = static_cast<unsigned>((inst >> 38) & 1);
        const unsigned is_low = static_cast<unsigned>((inst >> 32) & 7);
        const unsigned id_low = is_low ^ static_cast<unsigned>((inst >> 35) & 7);
        const unsigned is_ = is_low + (g ? 8 : 0), id = id_low + (g ? 8 : 0);
        const std::uint32_t data = static_cast<std::uint32_t>(inst);
        if (id == is_ && !rev) {
            std::snprintf(b, sizeof(b), "post_mod_fast(*c,%u,0x%xu,true);", is_, data);
        } else {
            std::snprintf(b, sizeof(b),
                          "uint32_t sv=c->ireg[%u];post_mod_fast(*c,%u,0x%xu,true);"
                          "uint32_t nv=%s;%sc->ireg[%u]=nv;",
                          is_, is_, data,
                          rev ? ("bitrev32(c->ireg[" + std::to_string(is_) + "])").c_str()
                              : ("c->ireg[" + std::to_string(is_) + "]").c_str(),
                          (id != is_) ? ("c->ireg[" + std::to_string(is_) + "]=sv;").c_str() : "",
                          id);
        }
        o += b;
        break;
    }

    default:
        break;
    }
    if (need_ring) {
        std::snprintf(b, sizeof(b), "c->astat_ring[(c->steps+%d)&7]=c->astat;", step_off);
        o += b;
    }
    o += "}";
}

struct JChunk {
    std::vector<std::uint32_t> leaders;
    std::vector<std::uint32_t> block_end; // matching CFG range end per leader entry
    bool has_spin = false;
};

std::mutex& jit_cache_mu() {
    static std::mutex mu;
    return mu;
}

std::unordered_map<std::uint64_t, SharcCore::JitRunFn>& jit_loaded_map() {
    static std::unordered_map<std::uint64_t, SharcCore::JitRunFn> m;
    return m;
}

} // namespace

bool jit_compile(SharcCore& core) {
    if (core.jit_disabled) return false;

    std::vector<std::uint8_t> in_cfg(SharcCore::kMemWords, 0);
    std::vector<std::uint8_t> loop_end_flag(SharcCore::kMemWords, 0);
    std::vector<std::uint32_t> loop_end_count(SharcCore::kMemWords, 0);
    std::vector<std::uint8_t> is_leader(SharcCore::kMemWords, 0);
    std::vector<LoopDesc> cand_loops;

    std::vector<std::uint32_t> q;
    auto push_seed = [&](std::uint32_t a) {
        if (SharcCore::in_ram48(a)) {
            q.push_back(a);
            is_leader[a] = 1;
        }
    };

    for (std::uint32_t a = 0x90000; a < 0x90100; a += 4) push_seed(a);
    core.ensure_pm_valid(0x90100);
    if (core.pm[0x90100] != 0) push_seed(0x90100);
    push_seed(core.pc);
    for (std::uint32_t a : core.pcstack) push_seed(a);
    for (const auto& lp : core.loops) {
        push_seed(lp.start);
        push_seed(lp.end + 1);
    }
    for (std::uint32_t a : core.jit_extra_seeds) push_seed(a);
    for (std::uint32_t a = SharcCore::kRamBase; a < SharcCore::kMemWords; ++a) {
        if (core.is_code[a]) {
            in_cfg[a] = 1;
            if (a == 0 || !core.is_code[a - 1]) is_leader[a] = 1;
            q.push_back(a);
        }
    }

    std::vector<std::uint8_t> vis(SharcCore::kMemWords, 0);
    bool has_t13a = false;

    for (std::size_t qi = 0; qi < q.size(); ++qi) {
        const std::uint32_t a = q[qi];
        if (!SharcCore::in_ram48(a) || vis[a]) continue;
        vis[a] = 1;
        in_cfg[a] = 1;
        core.ensure_pm_valid(a);
        SharcCore::DecodedInst di{};
        SharcCore::decode_word(core.pm[a], di);
        const std::uint64_t inst = di.raw;

        switch (di.kind) {
        case SharcCore::DK_T8: {
            const unsigned cond = di.a;
            const bool b = (di.b >> 4) & 1;
            const bool j = (di.b >> 2) & 1;
            const bool is_direct = di.b & 1;
            const std::int32_t rel = inl::sign_extend(inst & 0xFFFFFF, 24);
            const std::uint32_t target = is_direct
                ? static_cast<std::uint32_t>(inst & 0xFFFFFF)
                : static_cast<std::uint32_t>(a + rel);
            is_leader[a] = 1;
            push_seed(target);
            if (j) {
                if (SharcCore::in_ram48(a + 1)) { q.push_back(a + 1); is_leader[a + 1] = 1; }
                if (SharcCore::in_ram48(a + 2)) { q.push_back(a + 2); is_leader[a + 2] = 1; }
                if (cond != 0x1F || b) push_seed(a + 3);
            } else {
                if (cond != 0x1F || b) push_seed(a + 1);
            }
            break;
        }
        case SharcCore::DK_T9: {
            const unsigned cond = di.a;
            const bool b = (di.b >> 4) & 1;
            const bool j = (di.b >> 2) & 1;
            is_leader[a] = 1;
            if (!di.c) {
                const std::uint32_t target = a + static_cast<std::uint32_t>(
                    inl::sign_extend((inst >> 27) & 0x3F, 6));
                push_seed(target);
            }
            if (j) {
                if (SharcCore::in_ram48(a + 1)) { q.push_back(a + 1); is_leader[a + 1] = 1; }
                if (SharcCore::in_ram48(a + 2)) { q.push_back(a + 2); is_leader[a + 2] = 1; }
                if (cond != 0x1F || b) push_seed(a + 3);
            } else {
                if (cond != 0x1F || b) push_seed(a + 1);
            }
            break;
        }
        case SharcCore::DK_T11: {
            const unsigned cond = di.a;
            const bool j = (di.b >> 2) & 1;
            is_leader[a] = 1;
            if (j) {
                if (SharcCore::in_ram48(a + 1)) { q.push_back(a + 1); is_leader[a + 1] = 1; }
                if (SharcCore::in_ram48(a + 2)) { q.push_back(a + 2); is_leader[a + 2] = 1; }
                if (cond != 0x1F) push_seed(a + 3);
            } else {
                if (cond != 0x1F) push_seed(a + 1);
            }
            break;
        }
        case SharcCore::DK_T12A:
        case SharcCore::DK_T12B:
        case SharcCore::DK_T13A: {
            if (di.kind == SharcCore::DK_T13A) has_t13a = true;
            const std::int32_t rel = inl::sign_extend(inst & 0xFFFFFF, 24);
            const std::uint32_t end = a + static_cast<std::uint32_t>(rel);
            is_leader[a] = 1;
            push_seed(a + 1);
            if (SharcCore::in_ram48(end)) {
                loop_end_flag[end] = 1;
                ++loop_end_count[end];
                is_leader[end] = 1;
                push_seed(end + 1);
                if (di.kind != SharcCore::DK_T13A && end >= a + 1) {
                    cand_loops.push_back({a + 1, end});
                }
            }
            break;
        }
        case SharcCore::DK_IDLE:
        case SharcCore::DK_T20:
            is_leader[a] = 1;
            push_seed(a + 1);
            break;
        case SharcCore::DK_UNSUPPORTED:
            is_leader[a] = 1;
            break;
        default:
            if (!is_inline_safe(di)) {
                is_leader[a] = 1;
                push_seed(a + 1);
            } else if (SharcCore::in_ram48(a + 1)) {
                q.push_back(a + 1);
            }
            break;
        }
    }

    std::vector<std::uint32_t> cfg_addrs;
    cfg_addrs.reserve(q.size());
    for (std::uint32_t a = SharcCore::kRamBase; a < SharcCore::kMemWords; ++a) {
        if (in_cfg[a]) {
            cfg_addrs.push_back(a);
            SharcCore::DecodedInst d{};
            SharcCore::decode_word(core.pm[a], d);
            if (!is_inline_safe(d) || loop_end_flag[a]) {
                is_leader[a] = 1;
                if (SharcCore::in_ram48(a + 1) && in_cfg[a + 1]) {
                    is_leader[a + 1] = 1;
                }
            }
        }
    }
    if (cfg_addrs.empty()) return false;

    std::unordered_map<std::uint32_t, std::uint32_t> clean_loops;
    for (const auto& lp : cand_loops) {
        if (lp.end < lp.start || (lp.end - lp.start) >= 512) continue;
        if (loop_end_count[lp.end] != 1) continue;
        bool ok = true;
        for (std::uint32_t k = lp.start; k <= lp.end; ++k) {
            if (!in_cfg[k]) { ok = false; break; }
            if (k < lp.end && loop_end_flag[k]) { ok = false; break; }
            SharcCore::DecodedInst d{};
            SharcCore::decode_word(core.pm[k], d);
            if (!is_inline_safe(d)) { ok = false; break; }
        }
        if (ok) {
            clean_loops[lp.start] = lp.end;
            is_leader[lp.start] = 1;
            if (SharcCore::in_ram48(lp.end + 1)) is_leader[lp.end + 1] = 1;
        }
    }

    // Partition leaders into small chunks (~48 instructions max per chunk) so
    // hot functions stay within L1i and avoid host register spills.
    std::vector<JChunk> chunks;
    std::vector<std::uint16_t> leader_chunk(SharcCore::kMemWords, 0xFFFFu);
    {
        JChunk cur;
        std::size_t cur_insts = 0;
        for (std::size_t idx = 0; idx < cfg_addrs.size();) {
            const std::uint32_t b0 = cfg_addrs[idx];
            if (!is_leader[b0]) { ++idx; continue; }
            std::size_t span = 1;
            SharcCore::DecodedInst di0{};
            SharcCore::decode_word(core.pm[b0], di0);
            auto clit = clean_loops.find(b0);
            if (clit != clean_loops.end()) {
                span = (clit->second - b0 + 1);
                while (idx + 1 < cfg_addrs.size() && cfg_addrs[idx + 1] <= clit->second) ++idx;
                ++idx;
            } else if (is_inline_safe(di0) && !loop_end_flag[b0]) {
                std::size_t end_i = idx;
                while (end_i + 1 < cfg_addrs.size() &&
                       cfg_addrs[end_i + 1] == cfg_addrs[end_i] + 1) {
                    const std::uint32_t na = cfg_addrs[end_i + 1];
                    if (is_leader[na]) break;
                    SharcCore::DecodedInst ndi{};
                    SharcCore::decode_word(core.pm[na], ndi);
                    if (!is_inline_safe(ndi) || loop_end_flag[na]) break;
                    ++end_i;
                }
                span = (cfg_addrs[end_i] - b0 + 1);
                idx = end_i + 1;
            } else {
                ++idx;
            }
            if (!cur.leaders.empty() && cur_insts + span > 48) {
                chunks.push_back(std::move(cur));
                cur = JChunk{};
                cur_insts = 0;
            }
            const std::uint16_t cid = static_cast<std::uint16_t>(chunks.size());
            leader_chunk[b0] = cid;
            cur.leaders.push_back(b0);
            cur.block_end.push_back(static_cast<std::uint32_t>(span));
            if (is_static_pure_spin(core, in_cfg, loop_end_flag, b0, di0)) {
                cur.has_spin = true;
            }
            cur_insts += span;
        }
        if (!cur.leaders.empty()) chunks.push_back(std::move(cur));
    }

    std::vector<std::uint8_t> jit_leaders(SharcCore::kMemWords, 0);
    for (std::uint32_t a : cfg_addrs) {
        if (leader_chunk[a] != 0xFFFFu) jit_leaders[a] = 1;
    }

    // Compute dual 64-bit FNV-1a hash over ABI + code words + layout.
    std::uint64_t h1 = 14695981039346656037ull;
    std::uint64_t h2 = 0x517CC1B727220A95ull;
    fnv1a_mix(h1, h2, compute_abi_tag());
    fnv1a_mix(h1, h2, cfg_addrs.size());
    fnv1a_mix(h1, h2, has_t13a ? 1u : 0u);
    for (std::uint32_t a : cfg_addrs) {
        fnv1a_mix(h1, h2, (static_cast<std::uint64_t>(a) << 2) |
                              (is_leader[a] ? 1ull : 0ull) |
                              (loop_end_flag[a] ? 2ull : 0ull));
        fnv1a_mix(h1, h2, core.pm[a]);
    }
    for (const auto& kv : clean_loops) {
        fnv1a_mix(h1, h2, kv.first);
        fnv1a_mix(h1, h2, kv.second);
    }

    char key[64];
    std::snprintf(key, sizeof(key), "%016llx_%016llx",
                  static_cast<unsigned long long>(h1),
                  static_cast<unsigned long long>(h2));

    {
        std::lock_guard<std::mutex> lk(jit_cache_mu());
        auto it = jit_loaded_map().find(h1 ^ h2);
        if (it != jit_loaded_map().end()) {
            core.jit_run = it->second;
            core.jit_dirty = false;
            core.jit_has_t13a = has_t13a;
            core.jit_in_cfg = std::move(in_cfg);
            core.jit_is_leader = std::move(jit_leaders);
            return true;
        }
    }

    const std::filesystem::path cache_dir = get_jit_cache_dir();
    std::error_code dir_ec;
    std::filesystem::create_directories(cache_dir, dir_ec);
#if defined(_WIN32)
    constexpr const char* kShlibExt = ".dll";
#elif defined(__APPLE__)
    constexpr const char* kShlibExt = ".dylib";
#else
    constexpr const char* kShlibExt = ".so";
#endif
    const std::string so_path =
        (cache_dir / (std::string("sharc_") + key + kShlibExt)).string();

    auto try_dlopen = [&](SharcCore::JitRunFn* fn_out) -> bool {
#ifdef _WIN32
        HMODULE h = ::LoadLibraryA(so_path.c_str());
        if (!h) return false;
        auto fn = reinterpret_cast<SharcCore::JitRunFn>(
            reinterpret_cast<void*>(::GetProcAddress(h, "sharc_jit_run")));
        if (!fn) {
            ::FreeLibrary(h);
            return false;
        }
        *fn_out = fn;
        return true;
#else
        void* h = ::dlopen(so_path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) return false;
        auto fn = reinterpret_cast<SharcCore::JitRunFn>(::dlsym(h, "sharc_jit_run"));
        if (!fn) {
            ::dlclose(h);
            return false;
        }
        *fn_out = fn;
        return true;
#endif
    };

    SharcCore::JitRunFn fn = nullptr;
    if (!try_dlopen(&fn)) {
        const std::string cxx = find_jit_compiler();
        if (cxx.empty()) {
            static std::atomic<bool> g_warned_no_cxx{false};
            if (!g_warned_no_cxx.exchange(true)) {
                std::fprintf(stderr, "x32dsp: no C++ compiler in PATH/CXX; falling back to interpreter\n");
            }
            core.jit_disabled = true;
            return false;
        }
        char hdr_tag[32];
        std::snprintf(hdr_tag, sizeof(hdr_tag), "%016llx",
                      static_cast<unsigned long long>(embedded::kEmbeddedHeadersHash));
        const std::filesystem::path inc_dir = cache_dir / "include" / hdr_tag;
        if (!ensure_embedded_headers(inc_dir)) {
            return false;
        }
#ifdef _WIN32
        const unsigned long pid = static_cast<unsigned long>(::GetCurrentProcessId());
#else
        const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
        static std::atomic<unsigned long> g_jit_seq{0};
        const unsigned long seq = g_jit_seq.fetch_add(1);
        const std::size_t n_tu = std::min<std::size_t>(12, chunks.size());
        std::vector<std::string> tu_src(n_tu);
        for (std::size_t ti = 0; ti < n_tu; ++ti) {
            tu_src[ti].reserve(chunks.size() * 2048 / n_tu + 4096);
            tu_src[ti] += "#define X32_JIT_DYLIB 1\n";
            tu_src[ti] += "#ifdef _WIN32\n#define X32_JIT_LOCAL\n#else\n"
                          "#define X32_JIT_LOCAL __attribute__((visibility(\"hidden\")))\n#endif\n";
            tu_src[ti] += "#include \"dsp/sharc_ops_inl.h\"\n";
            tu_src[ti] += "using namespace x32::dsp;\n";
            tu_src[ti] += "using namespace x32::dsp::inl;\n\n";
        }

        auto emit_goto = [&](std::string& o, std::uint32_t target, std::uint16_t cur_cid) {
            char gb[128];
            if (SharcCore::in_ram48(target) && in_cfg[target] && is_leader[target] &&
                leader_chunk[target] == cur_cid) {
                std::snprintf(gb, sizeof(gb), "if(__builtin_expect(done<budget,1))goto B_%06x;return done;\n", target);
            } else {
                std::snprintf(gb, sizeof(gb), "return done;\n");
            }
            o += gb;
        };

        auto emit_db_slot_safe = [&](std::uint32_t addr, SharcCore::DecodedInst& out) -> bool {
            if (!SharcCore::in_ram48(addr) || !in_cfg[addr] || loop_end_flag[addr]) return false;
            SharcCore::decode_word(core.pm[addr], out);
            return is_inline_safe(out);
        };

        char b[2048];
        for (std::size_t ci = 0; ci < chunks.size(); ++ci) {
            std::string& code = tu_src[ci % n_tu];
            const JChunk& ch = chunks[ci];
            const std::uint16_t cur_cid = static_cast<std::uint16_t>(ci);

            std::snprintf(b, sizeof(b),
                          "extern \"C\" X32_JIT_LOCAL\n"
                          "std::uint64_t sharc_chunk_%zu(SharcCore* __restrict c, "
                          "std::uint64_t done, std::uint64_t budget) {\n"
                          "std::uint32_t* __restrict dm = c->dm.data();\n"
                          "const std::uint8_t* __restrict aliased = c->dm_page_aliased.data();\n",
                          ci);
            code += b;
            if (ch.has_spin) {
                code += "std::uint32_t spin_pc=0,spin_astat=0,spin_flags=0;\n"
                        "std::uint64_t spin_step=0;\n"
                        "std::uint64_t spin_r[16]={};\n"
                        "std::uint32_t spin_i[16]={},spin_u[4]={};\n";
            }
            code += "dispatch:\n"
                    "if(__builtin_expect(done>=budget||c->has_pending_interrupt()||"
                    "c->idle||c->jit_dirty||c->last_error!=SharcCore::Result::ok,0))return done;\n"
                    "switch(c->pc){\n";
            for (std::uint32_t b0 : ch.leaders) {
                std::snprintf(b, sizeof(b), "case 0x%xu:goto B_%06x;\n", b0, b0);
                code += b;
            }
            code += "default:return done;\n}\n";

            for (std::uint32_t b0 : ch.leaders) {
                std::snprintf(b, sizeof(b), "B_%06x:\n", b0);
                code += b;

                SharcCore::DecodedInst di0{};
                SharcCore::decode_word(core.pm[b0], di0);

                // Case 1: Clean innermost DO loop fast path (single counted loop body)
                auto clit = clean_loops.find(b0);
                if (clit != clean_loops.end()) {
                    const std::uint32_t lend = clit->second;
                    const std::uint32_t llen = lend - b0 + 1;
                    bool reads_cnt = false;
                    bool loop_simd = false;
                    for (std::uint32_t k = b0; k <= lend; ++k) {
                        SharcCore::DecodedInst kd{};
                        SharcCore::decode_word(core.pm[k], kd);
                        if (inst_reads_lcntr(kd)) reads_cnt = true;
                        if (inst_uses_simd(kd)) loop_simd = true;
                    }
                    const auto body_fl = compute_loop_body_flag_liveness(core, b0, lend, has_t13a);
                    const auto tail_fl = compute_block_flag_liveness(core, b0, lend, has_t13a);
                    std::vector<std::uint8_t> merged_fl(llen);
                    for (std::uint32_t k = 0; k < llen; ++k) {
                        merged_fl[k] = (body_fl[k] | tail_fl[k]) ? 1u : 0u;
                    }

                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(!c->loops.empty()&&c->loops.back().start==0x%xu&&"
                                  "c->loops.back().end==0x%xu&&"
                                  "(c->loops.back().pcs>=c->pcstack.size()||c->pcstack[c->loops.back().pcs]==0x%xu),1)){\n"
                                  "if(__builtin_expect(c->imdw!=0,0)){c->pc=0x%xu;"
                                  "if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;++done;goto dispatch;}\n",
                                  b0, lend, b0, b0);
                    code += b;

                    auto emit_loop_variant = [&](int simd_mode) {
                        std::snprintf(b, sizeof(b),
                                      "const std::uint32_t lcnt=c->loops.back().count;\n"
                                      "const std::uint32_t total=lcnt?lcnt:1u;\n"
                                      "const std::uint64_t avail=(budget>done)?((budget-done)/%uu):0u;\n"
                                      "const std::uint32_t iters=static_cast<std::uint32_t>(total<avail?total:avail);\n"
                                      "if(__builtin_expect(iters>0u,1)){\n"
                                      "for(std::uint32_t it=0;it<iters;++it){\n",
                                      llen);
                        code += b;
                        if (reads_cnt) {
                            code += "c->loops.back().count=total-it;\n";
                        }
                        for (std::uint32_t k = b0; k <= lend; ++k) {
                            SharcCore::DecodedInst kd{};
                            SharcCore::decode_word(core.pm[k], kd);
                            EmitCtx ectx{true, simd_mode, merged_fl[k - b0] != 0};
                            emit_inline_inst(code, k, kd, has_t13a, static_cast<int>(k - b0), ectx);
                            code += "\n";
                        }
                        if (has_t13a) {
                            std::snprintf(b, sizeof(b), "c->steps+=%uu;}\n", llen);
                            code += b;
                        } else {
                            code += "}\n";
                            std::snprintf(b, sizeof(b), "c->steps+=static_cast<std::uint64_t>(iters)*%uu;\n", llen);
                            code += b;
                        }
                        std::snprintf(b, sizeof(b),
                                      "done+=static_cast<std::uint64_t>(iters)*%uu;\n"
                                      "if(iters==total){c->pc=0x%xu;c->jit_cb->jit_pop_loop(c);\n",
                                      llen, lend + 1);
                        code += b;
                        emit_goto(code, lend + 1, cur_cid);
                        std::snprintf(b, sizeof(b),
                                      "}else{c->loops.back().count=total-iters;c->pc=0x%xu;\n"
                                      "if(__builtin_expect(done>=budget,0))return done;}\n"
                                      "}\n"
                                      "c->pc=0x%xu;while(done<budget){"
                                      "if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;"
                                      "++done;if(c->idle)return budget;}return done;\n",
                                      b0, b0);
                        code += b;
                    };

                    if (llen <= 64 && loop_simd) {
                        code += "if(__builtin_expect(!c->simd(),1)){\n";
                        emit_loop_variant(0);
                        code += "}else{\n";
                        emit_loop_variant(1);
                        code += "}\n}\n";
                    } else {
                        emit_loop_variant(loop_simd ? -1 : 0);
                        code += "}\n";
                    }
                    // Continue only as fallback if reached directly outside an active loop!
                }

                // Case 2: Inline-safe contiguous basic block run [b0 .. b1]
                if (is_inline_safe(di0) && !loop_end_flag[b0]) {
                    std::uint32_t b1 = b0;
                    while (SharcCore::in_ram48(b1 + 1) && in_cfg[b1 + 1] && !is_leader[b1 + 1]) {
                        SharcCore::DecodedInst ndi{};
                        SharcCore::decode_word(core.pm[b1 + 1], ndi);
                        if (!is_inline_safe(ndi) || loop_end_flag[b1 + 1]) break;
                        ++b1;
                    }
                    const std::uint32_t len = b1 - b0 + 1;
                    bool block_simd = false;
                    for (std::uint32_t k = b0; k <= b1; ++k) {
                        SharcCore::DecodedInst kd{};
                        SharcCore::decode_word(core.pm[k], kd);
                        if (inst_uses_simd(kd)) { block_simd = true; break; }
                    }
                    const auto fl = compute_block_flag_liveness(core, b0, b1, has_t13a);

                    auto emit_block_body = [&](bool fast_imdw0, int simd_mode) {
                        for (std::uint32_t k = b0; k <= b1; ++k) {
                            SharcCore::DecodedInst kd{};
                            SharcCore::decode_word(core.pm[k], kd);
                            EmitCtx ectx{fast_imdw0, simd_mode, fl[k - b0] != 0};
                            emit_inline_inst(code, k, kd, has_t13a, static_cast<int>(k - b0), ectx);
                            code += "\n";
                        }
                        std::snprintf(b, sizeof(b), "done+=%u;c->steps+=%u;c->pc=0x%xu;\n",
                                      len, len, b1 + 1);
                        code += b;
                        if (SharcCore::in_ram48(b1 + 1) && in_cfg[b1 + 1]) {
                            emit_goto(code, b1 + 1, cur_cid);
                        } else {
                            code += "goto dispatch;\n";
                        }
                    };

                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(c->imdw!=0,0)){c->pc=0x%xu;"
                                  "if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;++done;goto dispatch;}\n"
                                  "if(__builtin_expect(done+%u<=budget,1)){\n",
                                  b0, len);
                    code += b;
                    if (!block_simd) {
                        emit_block_body(true, 0);
                    } else if (len >= 3 && len <= 48) {
                        code += "if(__builtin_expect(!c->simd(),1)){\n";
                        emit_block_body(true, 0);
                        code += "}else{\n";
                        emit_block_body(true, 1);
                        code += "}\n";
                    } else {
                        emit_block_body(true, -1);
                    }
                    code += "}else{\n";
                    std::snprintf(b, sizeof(b),
                                  "c->pc=0x%xu;while(done<budget){"
                                  "if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;"
                                  "++done;if(c->idle)return budget;}return done;\n}\n",
                                  b0);
                    code += b;
                    continue;
                }

                // Case 2b: Safe count-based DO loop end instruction
                if (is_inline_safe(di0) && loop_end_flag[b0]) {
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                  "if(__builtin_expect(!c->loops.empty()&&c->loops.back().end==0x%xu&&c->loops.back().cond>=0,0)){\n"
                                  "c->pc=0x%xu;if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;++done;goto dispatch;}\n",
                                  b0, b0, b0);
                    code += b;
                    EmitCtx ectx{false, -1, true};
                    emit_inline_inst(code, b0, di0, has_t13a, 0, ectx);
                    std::snprintf(b, sizeof(b),
                                  "++done;++c->steps;\n"
                                  "if(!c->loops.empty()&&c->loops.back().end==0x%xu){\n"
                                  "auto& lp=c->loops.back();\n"
                                  "if(lp.count>1){--lp.count;c->pc=lp.pcs<c->pcstack.size()?c->pcstack[lp.pcs]:lp.start;}\n"
                                  "else{c->pc=0x%xu;c->jit_cb->jit_pop_loop(c);}\n"
                                  "}else{c->pc=0x%xu;}\ngoto dispatch;\n",
                                  b0, b0 + 1, b0 + 1);
                    code += b;
                    continue;
                }

                // Case 3: Control / branch / loop / system instructions
                if (di0.kind == SharcCore::DK_IDLE && !loop_end_flag[b0]) {
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done<budget,1)){"
                                  "c->pc=0x%xu;++c->steps;c->idle=true;return budget;}return done;\n",
                                  b0 + 1);
                    code += b;
                } else if (di0.kind == SharcCore::DK_T8 && !loop_end_flag[b0] &&
                           !((di0.b >> 3) & 1) && !((di0.b >> 1) & 1)) {
                    // JUMP / CALL (both immediate and DB delayed-branch variants, non-LA, non-CI)
                    const unsigned cond = di0.a;
                    const bool is_call = (di0.b >> 4) & 1;
                    const bool is_db = (di0.b >> 2) & 1;
                    const bool is_direct = di0.b & 1;
                    const std::int32_t rel = inl::sign_extend(di0.raw & 0xFFFFFF, 24);
                    const std::uint32_t target = is_direct
                        ? static_cast<std::uint32_t>(di0.raw & 0xFFFFFF)
                        : static_cast<std::uint32_t>(b0 + rel);

                    SharcCore::DecodedInst di1{}, di2{};
                    const bool db_ok = !is_db || (emit_db_slot_safe(b0 + 1, di1) &&
                                                  emit_db_slot_safe(b0 + 2, di2));
                    if (!db_ok) {
                        std::snprintf(b, sizeof(b),
                                      "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                      "c->pc=0x%xu;if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;"
                                      "++done;goto dispatch;\n", b0, b0);
                        code += b;
                        continue;
                    }
                    const std::uint32_t need_cyc = is_db ? 3u : 1u;
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done+%u>budget,0)){c->pc=0x%xu;"
                                  "while(done<budget){if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;++done;}return done;}\n",
                                  need_cyc, b0);
                    code += b;
                    std::snprintf(b, sizeof(b), "if(cond_eval_c<%u>(*c,c->astat)){\n", cond);
                    code += b;
                    if (!is_db && !is_call) {
                        bool static_pure = (target <= b0 && (b0 - target) <= 8);
                        if (static_pure) {
                            for (std::uint32_t k = target; k < b0; ++k) {
                                if (!in_cfg[k] || loop_end_flag[k]) { static_pure = false; break; }
                                SharcCore::DecodedInst kd{};
                                SharcCore::decode_word(core.pm[k], kd);
                                if (!is_inline_safe(kd)) { static_pure = false; break; }
                                if (kd.kind == SharcCore::DK_T1 || kd.kind == SharcCore::DK_T3 ||
                                    kd.kind == SharcCore::DK_T4A || kd.kind == SharcCore::DK_T6A ||
                                    kd.kind == SharcCore::DK_T14 || kd.kind == SharcCore::DK_T15A) {
                                    const bool is_wr = (kd.kind == SharcCore::DK_T1)
                                        ? (((kd.sub >> 1) & 1) || (kd.sub & 1))
                                        : (kd.kind == SharcCore::DK_T3) ? (kd.sub & 1)
                                        : (kd.kind == SharcCore::DK_T4A) ? ((kd.sub >> 1) & 1)
                                        : (kd.sub & 1);
                                    if (is_wr) { static_pure = false; break; }
                                }
                            }
                        }
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        code += "++done;++c->steps;c->flush_step=c->steps;\n";
                        if (static_pure) {
                            const std::uint64_t iter_len = b0 - target + 1;
                            const std::uint64_t align =
                                (8 / std::gcd<std::uint64_t>(iter_len, 8)) * iter_len;
                            std::snprintf(b, sizeof(b),
                                          "if(spin_pc==0x%xu&&(c->steps-spin_step)==%llu&&!c->did_iop_read&&"
                                          "c->astat==spin_astat&&c->flags==spin_flags&&"
                                          "std::memcmp(spin_r,c->r,sizeof(spin_r))==0&&"
                                          "std::memcmp(spin_i,c->ireg,sizeof(spin_i))==0&&"
                                          "std::memcmp(spin_u,c->ustat,sizeof(spin_u))==0){\n"
                                          "std::uint64_t rem=budget-done;\n"
                                          "if(rem>%llu){std::uint64_t sk=((rem-1)/%llu)*%llu;done+=sk;c->steps+=sk;}\n"
                                          "}\n"
                                          "spin_pc=0x%xu;spin_step=c->steps;c->did_iop_read=false;"
                                          "spin_astat=c->astat;spin_flags=c->flags;"
                                          "std::memcpy(spin_r,c->r,sizeof(spin_r));"
                                          "std::memcpy(spin_i,c->ireg,sizeof(spin_i));"
                                          "std::memcpy(spin_u,c->ustat,sizeof(spin_u));\n",
                                          b0, static_cast<unsigned long long>(iter_len),
                                          static_cast<unsigned long long>(align + iter_len),
                                          static_cast<unsigned long long>(align),
                                          static_cast<unsigned long long>(align), b0);
                            code += b;
                        }
                    } else if (!is_db && is_call) {
                        std::snprintf(b, sizeof(b), "c->pcstack.push_back(0x%xu);", b0 + 1);
                        code += b;
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        code += "++done;++c->steps;c->flush_step=c->steps;\n";
                    } else {
                        // DB taken (jump or call): push return addr, run b0+1 & b0+2 slots
                        if (is_call) {
                            std::snprintf(b, sizeof(b), "c->pcstack.push_back(0x%xu);", b0 + 3);
                            code += b;
                        }
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        EmitCtx sctx{false, -1, true};
                        emit_inline_inst(code, b0 + 1, di1, has_t13a, 1, sctx);
                        emit_inline_inst(code, b0 + 2, di2, has_t13a, 2, sctx);
                        code += "done+=3;c->steps+=3;\n";
                    }
                    std::snprintf(b, sizeof(b), "c->pc=0x%xu;\n", target);
                    code += b;
                    emit_goto(code, target, cur_cid);
                    code += "}else{\n";
                    if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                    std::snprintf(b, sizeof(b), "++done;++c->steps;c->pc=0x%xu;\n", b0 + 1);
                    code += b;
                    emit_goto(code, b0 + 1, cur_cid);
                    code += "}\n";
                } else if (di0.kind == SharcCore::DK_T9 && !loop_end_flag[b0] &&
                           !((di0.b >> 3) & 1) && !(di0.b & 1)) {
                    // Indirect or 6-bit rel JUMP/CALL (+ parallel compute, optional DB, non-LA, non-CI)
                    const unsigned cond = di0.a;
                    const bool is_call = (di0.b >> 4) & 1;
                    const bool is_db = (di0.b >> 2) & 1;
                    const bool e_bit = (di0.b >> 1) & 1;
                    SharcCore::DecodedInst di1{}, di2{};
                    const bool db_ok = !is_db || (emit_db_slot_safe(b0 + 1, di1) &&
                                                  emit_db_slot_safe(b0 + 2, di2));
                    if (!db_ok) {
                        std::snprintf(b, sizeof(b),
                                      "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                      "c->pc=0x%xu;if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;"
                                      "++done;goto dispatch;\n", b0, b0);
                        code += b;
                        continue;
                    }
                    const std::uint32_t need_cyc = is_db ? 3u : 1u;
                    code += "{";
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done+%u>budget,0)){c->pc=0x%xu;"
                                  "while(done<budget){if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;++done;}return done;}\n",
                                  need_cyc, b0);
                    code += b;
                    if (di0.c) {
                        const unsigned pmi = static_cast<unsigned>((di0.raw >> 30) & 7);
                        const unsigned pmm = static_cast<unsigned>((di0.raw >> 27) & 7);
                        std::snprintf(b, sizeof(b), "uint32_t target=c->ireg[%u]+c->mreg[%u];",
                                      8 + pmi, 8 + pmm);
                    } else {
                        const std::uint32_t target = b0 + static_cast<std::uint32_t>(
                            inl::sign_extend((di0.raw >> 27) & 0x3F, 6));
                        std::snprintf(b, sizeof(b), "uint32_t target=0x%xu;", target);
                    }
                    code += b;
                    std::snprintf(b, sizeof(b), "bool take=cond_eval_c<%u>(*c,c->astat);", cond);
                    code += b;
                    if ((di0.raw & 0x7FFFFFull) != 0) {
                        std::snprintf(b, sizeof(b), "if(%s){", e_bit ? "!take" : "take");
                        code += b;
                        emit_compute(code, false, di0.raw, b0, true);
                        code += "}";
                    }
                    code += "if(take){";
                    if (is_db) {
                        if (is_call) {
                            std::snprintf(b, sizeof(b), "c->pcstack.push_back(0x%xu);", b0 + 3);
                            code += b;
                        }
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        EmitCtx sctx{false, -1, true};
                        emit_inline_inst(code, b0 + 1, di1, has_t13a, 1, sctx);
                        emit_inline_inst(code, b0 + 2, di2, has_t13a, 2, sctx);
                        code += "done+=3;c->steps+=3;c->pc=target;\n";
                    } else {
                        if (is_call) {
                            std::snprintf(b, sizeof(b), "c->pcstack.push_back(0x%xu);", b0 + 1);
                            code += b;
                        }
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        code += "++done;++c->steps;c->flush_step=c->steps;c->pc=target;\n";
                    }
                    code += "goto dispatch;\n}else{";
                    if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                    std::snprintf(b, sizeof(b), "++done;++c->steps;c->pc=0x%xu;\n", b0 + 1);
                    code += b;
                    emit_goto(code, b0 + 1, cur_cid);
                    code += "}}\n";
                } else if (di0.kind == SharcCore::DK_T11 && !loop_end_flag[b0] &&
                           !((di0.b >> 3) & 1)) {
                    // RTS (conditional/unconditional, optional parallel compute, optional DB)
                    const unsigned cond = di0.a;
                    const bool is_db = (di0.b >> 2) & 1;
                    const bool e_bit = (di0.b >> 1) & 1;
                    SharcCore::DecodedInst di1{}, di2{};
                    const bool db_ok = !is_db || (emit_db_slot_safe(b0 + 1, di1) &&
                                                  emit_db_slot_safe(b0 + 2, di2));
                    if (!db_ok) {
                        std::snprintf(b, sizeof(b),
                                      "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                      "c->pc=0x%xu;if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;"
                                      "++done;goto dispatch;\n", b0, b0);
                        code += b;
                        continue;
                    }
                    const std::uint32_t need_cyc = is_db ? 3u : 1u;
                    code += "{";
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done+%u>budget,0)){c->pc=0x%xu;"
                                  "while(done<budget){if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;++done;}return done;}\n",
                                  need_cyc, b0);
                    code += b;
                    std::snprintf(b, sizeof(b), "bool take=cond_eval_c<%u>(*c,c->astat);", cond);
                    code += b;
                    if ((di0.raw & 0x7FFFFFull) != 0) {
                        std::snprintf(b, sizeof(b), "if(%s){", e_bit ? "!take" : "take");
                        code += b;
                        emit_compute(code, false, di0.raw, b0, true);
                        code += "}";
                    }
                    std::snprintf(b, sizeof(b),
                                  "if(take){"
                                  "if(__builtin_expect(c->pcstack.empty(),0)){c->pc=0x%xu;c->last_error=SharcCore::Result::fault;return done;}\n"
                                  "uint32_t ret=c->pcstack.back();c->pcstack.pop_back();",
                                  b0);
                    code += b;
                    if (is_db) {
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        EmitCtx sctx{false, -1, true};
                        emit_inline_inst(code, b0 + 1, di1, has_t13a, 1, sctx);
                        emit_inline_inst(code, b0 + 2, di2, has_t13a, 2, sctx);
                        code += "done+=3;c->steps+=3;c->pc=ret;goto dispatch;\n";
                    } else {
                        if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                        code += "++done;++c->steps;c->flush_step=c->steps;c->pc=ret;goto dispatch;\n";
                    }
                    code += "}else{";
                    if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                    std::snprintf(b, sizeof(b), "++done;++c->steps;c->pc=0x%xu;\n", b0 + 1);
                    code += b;
                    emit_goto(code, b0 + 1, cur_cid);
                    code += "}}\n";
                } else if (di0.kind == SharcCore::DK_T12A && !loop_end_flag[b0]) {
                    const std::uint32_t count = static_cast<std::uint32_t>((di0.raw >> 24) & 0xFFFF);
                    const std::int32_t rel = inl::sign_extend(di0.raw & 0xFFFFFF, 24);
                    const std::uint32_t end = b0 + static_cast<std::uint32_t>(rel);
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                  "c->pcstack.push_back(0x%xu);"
                                  "c->loops.push_back({0x%xu,0x%xu,%u,-1,c->pcstack.size()-1});",
                                  b0, b0 + 1, b0 + 1, end, count ? count : 1);
                    code += b;
                    if (has_t13a) code += "c->astat_ring[c->steps&7]=c->astat;";
                    std::snprintf(b, sizeof(b), "++done;++c->steps;c->pc=0x%xu;\n", b0 + 1);
                    code += b;
                    emit_goto(code, b0 + 1, cur_cid);
                } else if (di0.kind == SharcCore::DK_T12B && !loop_end_flag[b0]) {
                    const unsigned ureg = di0.a;
                    const std::int32_t rel = inl::sign_extend(di0.raw & 0xFFFFFF, 24);
                    const std::uint32_t end = b0 + static_cast<std::uint32_t>(rel);
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                  "{\nstd::uint32_t cnt=static_cast<std::uint32_t>(get_ureg_c<%u>(*c));\n"
                                  "if(cnt==0){c->pc=0x%xu;%s++done;++c->steps;goto dispatch;}\n"
                                  "c->pcstack.push_back(0x%xu);"
                                  "c->loops.push_back({0x%xu,0x%xu,cnt,-1,c->pcstack.size()-1});"
                                  "%s++done;++c->steps;c->pc=0x%xu;\n",
                                  b0, ureg, end + 1,
                                  has_t13a ? "c->astat_ring[c->steps&7]=c->astat;" : "",
                                  b0 + 1, b0 + 1, end,
                                  has_t13a ? "c->astat_ring[c->steps&7]=c->astat;" : "",
                                  b0 + 1);
                    code += b;
                    emit_goto(code, b0 + 1, cur_cid);
                    code += "}\n";
                } else {
                    std::snprintf(b, sizeof(b),
                                  "if(__builtin_expect(done>=budget,0)){c->pc=0x%xu;return done;}\n"
                                  "c->pc=0x%xu;if(c->jit_cb->jit_step_one(c)!=SharcCore::Result::ok)return done;"
                                  "++done;if(__builtin_expect(c->ep0_pending,0))return done;goto dispatch;\n",
                                  b0, b0);
                    code += b;
                }
            }
            code += "}\n\n";
        }

        // Sparse dispatch TU mapping only compiled chunk entry slots into 683 KB BSS LUT.
        std::string disp;
        disp.reserve(4096 + chunks.size() * 192 + cfg_addrs.size() * 16);
        disp += "#define X32_JIT_DYLIB 1\n"
                "#ifdef _WIN32\n#define X32_JIT_LOCAL\n#define X32_JIT_EXPORT __declspec(dllexport)\n"
                "#else\n#define X32_JIT_LOCAL __attribute__((visibility(\"hidden\")))\n"
                "#define X32_JIT_EXPORT __attribute__((visibility(\"default\")))\n#endif\n"
                "#include \"dsp/sharc_core.h\"\n"
                "#include <algorithm>\n#include <cstdint>\n\n";
        disp += "using ChunkFn = std::uint64_t (*)(x32::dsp::SharcCore*, std::uint64_t, std::uint64_t);\n";
        for (std::size_t ci = 0; ci < chunks.size(); ++ci) {
            std::snprintf(b, sizeof(b),
                          "extern \"C\" X32_JIT_LOCAL "
                          "std::uint64_t sharc_chunk_%zu(x32::dsp::SharcCore*, std::uint64_t, std::uint64_t);\n",
                          ci);
            disp += b;
        }
        disp += "\nstatic const ChunkFn kChunks[] = {\n";
        for (std::size_t ci = 0; ci < chunks.size(); ++ci) {
            std::snprintf(b, sizeof(b), "    &sharc_chunk_%zu,\n", ci);
            disp += b;
        }
        disp += "};\n\nstatic std::uint16_t kChunkOf[4u * 0x15555u];\n"
                "namespace {\nstruct SlotPair { std::uint32_t slot; std::uint16_t cid; };\n"
                "static const SlotPair kPairs[] = {\n";
        for (std::uint32_t blk = 0; blk < 4u; ++blk) {
            for (std::uint32_t off = 0; off < 0x15555u; ++off) {
                const std::uint32_t a = SharcCore::kRamBase + (blk << 17) + off;
                const std::uint16_t cid = leader_chunk[a];
                if (cid != 0xFFFFu) {
                    std::snprintf(b, sizeof(b), "    {%uu, %uu},\n",
                                  blk * 0x15555u + off, cid);
                    disp += b;
                }
            }
        }
        disp += "};\n__attribute__((constructor)) void init_chunk_table() {\n"
                "    std::fill_n(kChunkOf, 4u * 0x15555u, std::uint16_t(0xFFFFu));\n"
                "    for (const auto& p : kPairs) kChunkOf[p.slot] = p.cid;\n"
                "}\n}\n\nextern \"C\" X32_JIT_EXPORT std::uint64_t sharc_jit_run(x32::dsp::SharcCore* c, std::uint64_t budget) {\n"
                "    std::uint64_t done = 0;\n"
                "    while (done < budget && !c->idle && !c->jit_dirty &&\n"
                "           c->last_error == x32::dsp::SharcCore::Result::ok) {\n"
                "        if (__builtin_expect(c->ep0_pending && c->steps >= c->ep0_due_step, 0)) return done;\n"
                "        if (__builtin_expect(c->has_pending_interrupt(), 0)) {\n"
                "            if (c->jit_cb->check_interrupts(c)) continue;\n"
                "        }\n"
                "        if (__builtin_expect(c->delay_slots != 0, 0)) {\n"
                "            if (c->jit_cb->jit_step_one(c) != x32::dsp::SharcCore::Result::ok) return done;\n"
                "            ++done;\n"
                "            continue;\n"
                "        }\n"
                "        const std::uint32_t pc = c->pc;\n"
                "        if (__builtin_expect(pc < 0x80000u || pc >= 0x100000u, 0)) return done;\n"
                "        const std::uint32_t blk = (pc - 0x80000u) >> 17;\n"
                "        const std::uint32_t off = (pc - 0x80000u) & 0x1FFFFu;\n"
                "        if (__builtin_expect(off > 0x15554u, 0)) return done;\n"
                "        const std::uint16_t cid = kChunkOf[(blk * 0x15555u) + off];\n"
                "        if (__builtin_expect(cid == 0xFFFFu, 0)) return done;\n"
                "        std::uint64_t step_budget = budget;\n"
                "        if (__builtin_expect(c->ep0_pending, 0)) {\n"
                "            const std::uint64_t until_ep = c->ep0_due_step - c->steps;\n"
                "            if (done + until_ep < step_budget) step_budget = done + until_ep;\n"
                "        }\n"
                "        done = kChunks[cid](c, done, step_budget);\n"
                "    }\n"
                "    return done;\n"
                "}\n";

        const std::size_t total_units = n_tu + 1;
        std::vector<std::string> cpp_paths(total_units), obj_paths(total_units);
        std::vector<std::string> sources(total_units);
        const std::string tmp_prefix = (cache_dir / ("tmp_" + std::to_string(pid) + "_" + std::to_string(seq))).string();
        for (std::size_t i = 0; i < n_tu; ++i) {
            cpp_paths[i] = tmp_prefix + "_tu" + std::to_string(i) + ".cpp";
            obj_paths[i] = tmp_prefix + "_tu" + std::to_string(i) + ".o";
            sources[i] = std::move(tu_src[i]);
        }
        cpp_paths[n_tu] = tmp_prefix + "_disp.cpp";
        obj_paths[n_tu] = tmp_prefix + "_disp.o";
        sources[n_tu] = std::move(disp);

        const std::string inc_s = inc_dir.string();
#ifdef _WIN32
        auto quote_win = [](const std::string& s) -> std::string {
            std::string q = "\"";
            for (char ch : s) {
                if (ch == '"') q += "\\\"";
                else q += ch;
            }
            q += "\"";
            return q;
        };
        auto spawn_win = [&](const std::vector<std::string>& args) -> HANDLE {
            std::string cmd;
            for (std::size_t k = 0; k < args.size(); ++k) {
                if (k) cmd += ' ';
                cmd += quote_win(args[k]);
            }
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            std::vector<char> mutable_cmd(cmd.begin(), cmd.end());
            mutable_cmd.push_back('\0');
            if (!::CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                                  CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                return nullptr;
            }
            ::CloseHandle(pi.hThread);
            return pi.hProcess;
        };
        bool all_ok = true;
        std::vector<HANDLE> procs(total_units, nullptr);
        for (std::size_t i = 0; i < total_units; ++i) {
            {
                std::ofstream ofs(cpp_paths[i], std::ios::trunc);
                if (!ofs || !(ofs.write(sources[i].data(), static_cast<std::streamsize>(sources[i].size())))) {
                    all_ok = false;
                    break;
                }
            }
            sources[i].clear();
            sources[i].shrink_to_fit();
            procs[i] = spawn_win({
                cxx, "-O3", "-fno-math-errno", "-fno-trapping-math",
                "-march=native", "-std=c++20", "-fno-exceptions", "-fno-rtti", "-w",
                // Win64 aligns the stack to 16 bytes only, and GCC spills 32-byte AVX registers to it.
                "-Wa,-muse-unaligned-vector-move",
                "-I", inc_s, "-c", cpp_paths[i], "-o", obj_paths[i]
            });
            if (!procs[i]) all_ok = false;
        }
        for (std::size_t i = 0; i < total_units; ++i) {
            if (procs[i]) {
                ::WaitForSingleObject(procs[i], INFINITE);
                DWORD code_ex = 1;
                if (!::GetExitCodeProcess(procs[i], &code_ex) || code_ex != 0) all_ok = false;
                ::CloseHandle(procs[i]);
            }
            std::error_code ec;
            std::filesystem::remove(cpp_paths[i], ec);
        }
        const std::string tmp_so = so_path + ".tmp." + std::to_string(pid) + "_" + std::to_string(seq) + kShlibExt;
        if (all_ok) {
            std::vector<std::string> link_args = {cxx, "-shared", "-static"};
            for (const auto& op : obj_paths) link_args.push_back(op);
            link_args.push_back("-o");
            link_args.push_back(tmp_so);
            HANDLE lproc = spawn_win(link_args);
            DWORD code_ex = 1;
            if (!lproc) {
                all_ok = false;
            } else {
                ::WaitForSingleObject(lproc, INFINITE);
                if (!::GetExitCodeProcess(lproc, &code_ex) || code_ex != 0) all_ok = false;
                ::CloseHandle(lproc);
            }
        }
#else
        auto spawn_proc = [](const std::vector<std::string>& args) -> pid_t {
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& s : args) argv.push_back(const_cast<char*>(s.c_str()));
            argv.push_back(nullptr);
            pid_t child = -1;
            if (::posix_spawnp(&child, args[0].c_str(), nullptr, nullptr,
                               argv.data(), environ) != 0) {
                return -1;
            }
            return child;
        };

        bool all_ok = true;
        std::vector<pid_t> child_pids(total_units, -1);
        for (std::size_t i = 0; i < total_units; ++i) {
            {
                std::ofstream ofs(cpp_paths[i], std::ios::trunc);
                if (!ofs || !(ofs.write(sources[i].data(), static_cast<std::streamsize>(sources[i].size())))) {
                    all_ok = false;
                    break;
                }
            }
            sources[i].clear();
            sources[i].shrink_to_fit();
            std::vector<std::string> cargs = {
                cxx, "-O3", "-fno-math-errno", "-fno-trapping-math",
#if !defined(__APPLE__) && (defined(__x86_64__) || defined(_M_X64))
                "-march=native",
#endif
                "-std=c++20", "-fPIC", "-fno-exceptions", "-fno-rtti", "-w",
                "-I", inc_s, "-c", cpp_paths[i], "-o", obj_paths[i]
            };
            child_pids[i] = spawn_proc(cargs);
            if (child_pids[i] < 0) all_ok = false;
        }
        for (std::size_t i = 0; i < total_units; ++i) {
            if (child_pids[i] > 0) {
                int st = 0;
                if (::waitpid(child_pids[i], &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
                    all_ok = false;
                }
            }
            std::error_code ec;
            std::filesystem::remove(cpp_paths[i], ec);
        }

        const std::string tmp_so = so_path + ".tmp." + std::to_string(pid) + "_" + std::to_string(seq);
        if (all_ok) {
            std::vector<std::string> link_args = {cxx, "-shared", "-fPIC"};
            for (const auto& op : obj_paths) link_args.push_back(op);
            link_args.push_back("-o");
            link_args.push_back(tmp_so);
            pid_t lpid = spawn_proc(link_args);
            int st = 0;
            if (lpid < 0 || ::waitpid(lpid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
                all_ok = false;
            }
        }
#endif
        for (const auto& op : obj_paths) {
            std::error_code ec;
            std::filesystem::remove(op, ec);
        }
        if (!all_ok) {
            std::error_code ec;
            std::filesystem::remove(tmp_so, ec);
            return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmp_so, so_path, ec);
        if (ec) {
            std::filesystem::remove(tmp_so, ec);
            return false;
        }
        if (!try_dlopen(&fn)) return false;
    }

    {
        std::lock_guard<std::mutex> lk(jit_cache_mu());
        jit_loaded_map()[h1 ^ h2] = fn;
    }
    core.jit_run = fn;
    core.jit_dirty = false;
    core.jit_has_t13a = has_t13a;
    core.jit_in_cfg = std::move(in_cfg);
    core.jit_is_leader = std::move(jit_leaders);
    return true;
}

} // namespace x32::dsp
