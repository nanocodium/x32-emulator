NEW = r'''bool SharcCore::compute(std::uint64_t inst, std::string* desc) {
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
    auto alu_flags = [&](std::uint32_t v) {
        astat &= ~0x07u;
        if (v == 0) astat |= 0x01;                    // AZ
        if (v & 0x80000000u) astat |= 0x04;           // AN
    };
    float fx = 0.0f, fy = 0.0f;
    std::memcpy(&fx, &x32, 4);
    std::memcpy(&fy, &y32, 4);
    auto set_f = [&](float v) {
        std::uint32_t u;
        std::memcpy(&u, &v, 4);
        set_r(u);
    };

    if (cu == 1) {
        // ---- Multiplier (Tables 12-5/12-6) ----
        if (op == 0x30) { // Fn = Fx*Fy
            set_f(fx * fy);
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
            if (x32 & (1u << bit)) astat |= 1u << 13; // BTF
            else astat &= ~(1u << 13);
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
        default:
            std::snprintf(b, sizeof(b), "shifter op 0x%02x unsupported", op);
            if (desc) *desc = b;
            return false;
        }
        if (desc) *desc = b;
        return true;
    }

    // ---- ALU (cu == 0) ----
    const bool is_float = (op & 0x80) != 0;
    if (!is_float) {
        switch (op) {
        case 0x01: set_r(x32 + y32); alu_flags(x32 + y32);
            std::snprintf(b, sizeof(b), "R%u = R%u + R%u", rn, rx, ry); break;
        case 0x02: { const std::uint32_t v = x32 - y32; set_r(v);
            alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u - R%u", rn, rx, ry); break; }
        case 0x05: { const std::uint32_t v = x32 + y32 +
                        ((astat & 0x08) ? 1u : 0u);
            set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u + R%u + CI", rn, rx, ry);
            break; }
        case 0x06: { const std::uint32_t v = x32 - y32 +
                        ((astat & 0x08) ? 0u : 0xFFFFFFFFu);
            set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u - R%u + CI - 1", rn, rx,
                          ry); break; }
        case 0x09: { const std::uint32_t v = (x32 + y32) >> 1; set_r(v);
            alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = (R%u + R%u)/2", rn, rx, ry);
            break; }
        case 0x21: set_r(x32);
            std::snprintf(b, sizeof(b), "R%u = PASS R%u", rn, rx); break;
        case 0x22: { const std::uint32_t v = 0u - x32; set_r(v);
            alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = -R%u", rn, rx); break; }
        case 0x25: { const std::uint32_t v = x32 + ((astat & 0x08) ? 1u : 0u);
            set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u + CI", rn, rx); break; }
        case 0x26: { const std::uint32_t v = x32 + ((astat & 0x08) ? 0u : 0xFFFFFFFFu);
            set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u + CI - 1", rn, rx); break; }
        case 0x29: { const std::uint32_t v = x32 + 1; set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u + 1", rn, rx); break; }
        case 0x2A: { const std::uint32_t v = x32 - 1; set_r(v); alu_flags(v);
            std::snprintf(b, sizeof(b), "R%u = R%u - 1", rn, rx); break; }
        case 0x30: { const std::int32_t v = static_cast<std::int32_t>(x32);
            const std::uint32_t a = v < 0 ? 0u - x32 : x32;
            set_r(a); alu_flags(a);
            std::snprintf(b, sizeof(b), "R%u = ABS R%u", rn, rx); break; }
        case 0x40: set_r(x32 & y32);
            std::snprintf(b, sizeof(b), "R%u = R%u AND R%u", rn, rx, ry); break;
        case 0x41: set_r(x32 | y32);
            std::snprintf(b, sizeof(b), "R%u = R%u OR R%u", rn, rx, ry); break;
        case 0x42: set_r(x32 ^ y32);
            std::snprintf(b, sizeof(b), "R%u = R%u XOR R%u", rn, rx, ry); break;
        case 0x43: set_r(~x32);
            std::snprintf(b, sizeof(b), "R%u = NOT R%u", rn, rx); break;
        case 0x61: set_r(static_cast<std::int32_t>(x32) <
                         static_cast<std::int32_t>(y32) ? x32 : y32);
            std::snprintf(b, sizeof(b), "R%u = MIN(R%u,R%u)", rn, rx, ry);
            break;
        case 0x62: set_r(static_cast<std::int32_t>(x32) >
                         static_cast<std::int32_t>(y32) ? x32 : y32);
            std::snprintf(b, sizeof(b), "R%u = MAX(R%u,R%u)", rn, rx, ry);
            break;
        default:
            std::snprintf(b, sizeof(b), "alu op 0x%02x unsupported", op);
            if (desc) *desc = b;
            return false;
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
    case 0xC9: { // Rn = FIX Fx
        const std::uint32_t v = static_cast<std::uint32_t>(fx);
        set_r(v);
        std::snprintf(b, sizeof(b), "R%u = FIX F%u", rn, rx); break; }
    case 0xCA: // Fn = FLOAT Rx
        set_f(static_cast<float>(static_cast<std::int32_t>(x32)));
        std::snprintf(b, sizeof(b), "F%u = FLOAT R%u", rn, rx); break;
    default:
        std::snprintf(b, sizeof(b), "float alu op 0x%02x unsupported", op);
        if (desc) *desc = b;
        return false;
    }
    if (desc) *desc = b;
    return true;
}

bool SharcCore::compute_imm_shift(std::uint64_t inst, std::string* desc) {
    // Type 6: bit22=0 | OPCODE(21-16) | DATA(15-8) | Rn(7-4) | Rx(3-0).
    // The 6-bit opcode is the top 6 bits of the shifter opcodes.
    const unsigned op6 = static_cast<unsigned>((inst >> 16) & 0x3F);
    const unsigned data = static_cast<unsigned>((inst >> 8) & 0xFF);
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
    default:
        std::snprintf(b, sizeof(b), "imm shift op 0x%02x unsupported",
                      op6 << 2);
        if (desc) *desc = b;
        return false;
    }
    if (desc) *desc = b;
    return true;
}'''

path = r"D:\x32\emulator\src\dsp\sharc_core.cpp"
lines = open(path, encoding="utf-8").read().splitlines(keepends=True)
# lines are 0-based; compute() = lines[236] .. lines[483] (1-based 237..484)
assert "bool SharcCore::compute(" in lines[236], lines[236]
assert lines[483].rstrip() == "}", repr(lines[483])
out = lines[:236] + [NEW + "\n"] + lines[484:]
open(path, "w", encoding="utf-8", newline="").write("".join(out))
print("replaced compute(), new file line count:", len(out))
