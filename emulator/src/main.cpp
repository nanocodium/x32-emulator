#include <algorithm>
#include <cmath>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "dcp/container.h"
#include "dcp/md5.h"
#include "dsp/dsp_server.h"
#include "stagebox/s16_server.h"
#include "dsp/sharc_core.h"
#include "emu/elf32.h"
#include "emu/qemu_runner.h"
#include "ldr/dsp_ldr.h"
#include "model/board.h"
#include "model/boot_config.h"
#include "model/sd_image.h"
#ifdef _WIN32
#include "win/supervise.h"
#endif

namespace {

void usage() {
    std::cout <<
        "x32emu - Behringer X32 / Midas M32 firmware emulator (stage 1: loader + QEMU bring-up)\n"
        "\n"
        "Usage:\n"
        "  x32emu inspect <firmware.update> [--hw-rev A|M|O|R|T]\n"
        "  x32emu verify  <firmware.update>\n"
        "  x32emu extract <firmware.update> <outdir>\n"
        "  x32emu tamper  <firmware.update> <member> <old-text> <new-text> <out.update>\n"
        "  x32emu mk-sd   <firmware.update> <out.img> [--label corefs]\n"
        "  x32emu mk-elf  <firmware.update> <out.elf> [--hw-rev X] [--config STR]\n"
        "  x32emu dsp-inspect <firmware.update> [--member PATH]\n"
        "  x32emu dsp-disasm  <firmware.update> [--member PATH] [--all]\n"
        "  x32emu dsp-image   <firmware.update> [--member PATH] [--out FILE]\n"
        "  x32emu dsp-run     <firmware.update> [--member PATH] [--entry ADDR]\n"
        "                     [--steps N] [--trace] [--regs]\n"
        "  x32emu dsp-server  --sock PATH [--tone-ch N] [--tone-freq HZ] [--tone-amp A]\n"
        "                     [--wav-out FILE] [--wav-in FILE]\n"
        "                     [--audio-out none|auto|coreaudio|pulse] [--audio-out-dev NAME]\n"
        "                     [--audio-in none|auto|coreaudio|pulse] [--audio-in-dev NAME] [--audio-in-ch N]\n"
        "                     [--out-tap main|monitor] [--pcm-bridge tcp:HOST:PORT]\n"
        "                     [--xusb|--no-xusb] [--xusb-name NAME] [--list-audio] [--stats FILE]\n"
        "  x32emu dsp-bench   <rec.txt> [--seconds S] [--verbose]\n"
        "  x32emu run     <firmware.update> [--hw-rev X] [--workdir DIR] [--timeout N] [--qemu PATH]\n"
        "                 [--sd SD.img] [--gui] [--vnc SPEC] [--monitor SPEC] [--osc] [--no-trace]\n"
        "\n"
        "  --gui         live console: VNC on :5932, HMP monitor on 4590, OSC on UDP 10023\n"
        "  --vnc SPEC    VNC spec (e.g. 0.0.0.0:32); default off\n"
        "  --monitor SPEC HMP monitor spec; default off\n"
        "  --osc         forward UDP 10023 to the guest (implies user networking)\n"
        "  --timeout 0   run interactively (no timeout wrapper)\n";
}

const char* arg_value(int argc, char** argv, const std::string& flag) {
    for (int i = 0; i + 1 < argc; ++i) {
        if (flag == argv[i]) return argv[i + 1];
    }
    return nullptr;
}

bool has_flag(int argc, char** argv, const std::string& flag) {
    for (int i = 0; i < argc; ++i) {
        if (flag == argv[i]) return true;
    }
    return false;
}

std::string human_size(std::size_t n) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%zu", n);
    return buf;
}

void print_diagnostics(const x32::dcp::Container& c, const std::string& hw_rev) {
    const auto& rev = c.revision();
    // firmware version = leading numeric field of the revision string
    std::string version = rev;
    const auto dash = version.find('-');
    if (dash != std::string::npos) version = version.substr(0, dash);

    std::printf("Firmware:      %s\n", version.c_str());
    std::printf("Revision:      %s\n", rev.c_str());
    std::printf("Members:       %zu\n", c.members().size());
    std::printf("Image size:    %u blocks (%s bytes)\n", c.packsize_blocks(), human_size(c.raw().size()).c_str());

    const auto sel = x32::model::select_full_size_x32(c, hw_rev);
    std::printf("Model:         %s (surface hw rev %s)\n", sel.model.c_str(), sel.hw_rev.c_str());
    std::printf("Main ARM:      %s\n", sel.main_arm.empty() ? "MISSING" : sel.main_arm.c_str());
    std::printf("Mix DSP:       %s\n", sel.has_mix_dsp ? "present (binary/mixdsp_image_48k_2)" : "MISSING");
    std::printf("FX DSP:        %s\n", sel.has_fx_dsp ? "present (binary/fxdsp_image_48k_2)" : "MISSING");
    std::printf("FPGA Xilinx:   %s\n", sel.has_fpga_xilinx ? "present" : "-");
    std::printf("FPGA Lattice:  %s\n", sel.has_fpga_lattice ? "present" : "-");
    std::printf("Surface MCUs:  %zu present\n", sel.surface_mcus.size());
    for (const auto& m : sel.surface_mcus) {
        std::printf("               %s\n", m.c_str());
    }
    if (!sel.missing_required.empty()) {
        std::printf("Missing required for full-size X32:\n");
        for (const auto& m : sel.missing_required) std::printf("               %s\n", m.c_str());
    }
}

x32::dcp::Member* find_member(x32::dcp::Container& c, const std::string& path) {
    for (auto& m : c.members()) {
        if (m.path == path) return const_cast<x32::dcp::Member*>(&m);
    }
    return nullptr;
}

std::vector<std::uint8_t> read_member_plain(const x32::dcp::Container& c, const std::string& path) {
    for (const auto& m : c.members()) {
        if (m.path == path) return c.decrypt_member(m);
    }
    return {};
}

int cmd_inspect(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::string herr;
    const bool header_ok = c.verify_header(&herr);
    std::printf("Header MD5s:   %s%s\n", header_ok ? "OK" : "BAD", header_ok ? "" : (" (" + herr + ")").c_str());
    const char* hw = arg_value(argc, argv, "--hw-rev");
    print_diagnostics(c, hw ? hw : "A");
    return header_ok ? 0 : 1;
}

int cmd_verify(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::string herr;
    const bool header_ok = c.verify_header(&herr);
    std::vector<std::string> failures;
    const bool members_ok = c.verify_members(&failures);
    std::printf("header: %s\n", header_ok ? "OK" : herr.c_str());
    std::printf("members: %s (%zu/%zu)\n", members_ok ? "OK" : "FAILURES",
                c.members().size() - failures.size(), c.members().size());
    for (const auto& f : failures) std::printf("  BAD %s\n", f.c_str());
    return (header_ok && members_ok) ? 0 : 1;
}

int cmd_extract(int argc, char** argv) {
    if (argc < 4) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> report;
    const bool ok = c.extract(argv[3], &report);
    for (const auto& r : report) std::printf("%s\n", r.c_str());
    std::printf("verified %zu/%zu\n", c.members().size() - std::count_if(report.begin(), report.end(),
                [](const std::string& s) { return s.rfind("BAD", 0) == 0; }), c.members().size());
    return ok ? 0 : 1;
}

int cmd_tamper(int argc, char** argv) {
    if (argc < 7) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    auto* m = find_member(c, argv[3]);
    if (!m) {
        std::fprintf(stderr, "member not found: %s\n", argv[3]);
        return 1;
    }
    auto pt = c.decrypt_member(*m);
    std::string text(pt.begin(), pt.end());
    const std::string old_s = argv[4];
    const std::string new_s = argv[5];
    if (old_s.size() != new_s.size()) {
        std::fprintf(stderr, "old/new must be same length for in-place tamper\n");
        return 1;
    }
    const auto pos = text.find(old_s);
    if (pos == std::string::npos) {
        std::fprintf(stderr, "text not found in member\n");
        return 1;
    }
    text.replace(pos, old_s.size(), new_s);
    std::vector<std::uint8_t> pt2(text.begin(), text.end());
    c.encrypt_member(*m, pt2);
    c.reseal();
    if (!c.save(argv[6], &err)) {
        std::fprintf(stderr, "save failed: %s\n", err.c_str());
        return 1;
    }
    std::printf("wrote %s\n", argv[6]);
    x32::dcp::Container check;
    std::string verr;
    check.load(argv[6], &verr);
    std::vector<std::string> failures;
    const bool ok = check.verify_header(&verr) && check.verify_members(&failures);
    std::printf("re-verify: %s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}

int cmd_mk_sd(int argc, char** argv) {
    if (argc < 4) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    const char* lab = arg_value(argc, argv, "--label");
    const std::string label = lab ? lab : "corefs";
    if (!x32::model::build_sd_image(c, argv[3], label, &err)) {
        std::fprintf(stderr, "mk-sd failed: %s\n", err.c_str());
        return 1;
    }
    std::printf("wrote %s (128 MB, corefs label '%s')\n", argv[3], label.c_str());
    return 0;
}

int cmd_mk_elf(int argc, char** argv) {
    if (argc < 4) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    const auto image = read_member_plain(c, "binary/dcpapp.bin");
    if (image.empty()) {
        std::fprintf(stderr, "binary/dcpapp.bin not found in %s\n", argv[2]);
        return 1;
    }
    const char* cfg = arg_value(argc, argv, "--config");
    const std::string payload = cfg ? cfg : x32::model::default_x32_boot_config();
    const auto boot_config = x32::model::build_boot_config(payload);
    const auto elf = x32::emu::make_elf32_arm(image, 0x80000000u, 0x80000000u,
                                              boot_config.empty() ? 0 : 0x78000000u, boot_config);
    if (!x32::emu::write_file(argv[3], elf)) {
        std::fprintf(stderr, "failed to write %s\n", argv[3]);
        return 1;
    }
    std::printf("wrote %s (%zu bytes, entry 0x80000000, config '%s')\n",
                argv[3], elf.size(), payload.c_str());
    return 0;
}

int cmd_dsp_inspect(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> targets;
    if (const char* m = arg_value(argc, argv, "--member")) {
        targets.push_back(m);
    } else {
        for (const auto& mem : c.members()) {
            if (mem.path.find("dsp_image") != std::string::npos) {
                targets.push_back(mem.path);
            }
        }
    }
    if (targets.empty()) {
        std::fprintf(stderr, "no DSP members found (use --member)\n");
        return 1;
    }
    int failures = 0;
    for (const auto& path : targets) {
        auto image = read_member_plain(c, path);
        if (image.empty()) {
            std::fprintf(stderr, "%s: not found\n", path.c_str());
            ++failures;
            continue;
        }
        x32::ldr::BootStream bs;
        std::string perr;
        x32::ldr::parse_boot_stream(image, &bs, &perr);
        std::printf("\n%s (%zu bytes)\n", path.c_str(), image.size());
        std::printf("  boot kernel:  0x000-0x%03x\n", bs.sections_start);
        std::printf("  sections:     %zu (parsed to 0x%x of 0x%zx)\n",
                    bs.sections.size(), bs.parsed_end, image.size());

        if (has_flag(argc, argv, "--all")) {
            for (const auto& s : bs.sections) {
                std::printf("    @%06x #%02x %-14s count=%-7u addr=0x%08x",
                            s.offset, s.tag, bs.tag_name(s.tag).c_str(),
                            s.count, s.address);
                if (s.data_size) std::printf("  data=%u B", s.data_size);
                std::printf("\n");
            }
        } else {
            // summary: per-tag histogram and the largest sections
            struct Stat { int count = 0; std::uint64_t bytes = 0; };
            std::vector<std::pair<std::uint32_t, Stat>> hist;
            for (const auto& s : bs.sections) {
                int idx = -1;
                for (std::size_t i = 0; i < hist.size(); ++i) {
                    if (hist[i].first == s.tag) { idx = static_cast<int>(i); break; }
                }
                if (idx < 0) { hist.push_back({ s.tag, {} }); idx = static_cast<int>(hist.size()) - 1; }
                hist[idx].second.count++;
                hist[idx].second.bytes += s.data_size;
            }
            for (const auto& h : hist) {
                std::printf("    %-14s sections=%-4d data=%llu B\n",
                            bs.tag_name(h.first).c_str(), h.second.count,
                            static_cast<unsigned long long>(h.second.bytes));
            }
            std::printf("    trailing after FINAL_INIT: %zu bytes\n",
                        image.size() - bs.parsed_end);
        }
        if (!perr.empty()) ++failures;
    }
    return failures ? 1 : 0;
}

int cmd_dsp_disasm(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> targets;
    if (const char* m = arg_value(argc, argv, "--member")) {
        targets.push_back(m);
    } else {
        for (const auto& mem : c.members()) {
            if (mem.path.find("dsp_image") != std::string::npos) {
                targets.push_back(mem.path);
            }
        }
    }
    const bool all = has_flag(argc, argv, "--all");
    for (const auto& path : targets) {
        auto image = read_member_plain(c, path);
        if (image.empty()) continue;
        x32::ldr::BootStream bs;
        x32::ldr::parse_boot_stream(image, &bs, nullptr);
        std::printf("\n%s\n", path.c_str());
        std::size_t shown = 0;
        const std::size_t limit = all ? SIZE_MAX : 140;
        for (const auto& s : bs.sections) {
            if (s.tag == 0x05) { // INIT48 program
                std::size_t words = std::min<std::size_t>(s.count, s.data_size / 6);
                std::printf("  -- INIT48 @0x%06x (%zu instructions) --\n",
                            s.address, words);
                for (std::size_t i = 0; i < words; ++i) {
                    if (shown++ >= limit) break;
                    const std::uint64_t w =
                        x32::ldr::sharc_decode_instruction(
                            image.data() + s.data_offset + i * 6);
                    const std::uint32_t addr = s.address + i;
                    std::printf("    %06x: %012llx  %s", addr,
                                static_cast<unsigned long long>(w),
                                x32::ldr::sharc_instruction_class(w).c_str());
                    std::uint32_t tgt = 0;
                    std::uint32_t count = 0;
                    std::uint32_t end = 0;
                    if (x32::ldr::sharc_direct_target(w, addr, &tgt)) {
                        std::printf("  -> 0x%06x", tgt);
                    } else if (x32::ldr::sharc_loop_info(w, addr, &count, &end)) {
                        std::printf("  x%u until 0x%06x", count, end);
                    }
                    std::printf("\n");
                }
            } else if (s.tag == 0x04 && all) { // INIT32 data
                std::size_t words = s.data_size / 4;
                std::printf("  -- INIT32 @0x%06x (%zu words) --\n", s.address,
                            words);
                for (std::size_t i = 0; i < words && shown++ < limit; ++i) {
                    std::uint32_t v = 0;
                    for (int b = 0; b < 4; ++b) {
                        v |= static_cast<std::uint32_t>(image[s.data_offset + i * 4 + b]) << (8 * b);
                    }
                    std::printf("    %06x: %08x\n",
                                static_cast<unsigned>(s.address + i),
                                static_cast<unsigned>(v));
                }
            }
            if (shown >= limit) break;
        }
        if (shown >= limit && !all) {
            std::printf("    ... (use --all for the full listing)\n");
        }
    }
    return 0;
}

bool write_dsp_image(const std::string& path,
                     const std::vector<x32::ldr::MemorySegment>& segs,
                     const std::vector<std::uint8_t>& raw) {
    // X32DSPIM container:
    //   magic "X32DSPIM", u32 version=1, u32 segment_count,
    //   per segment: u32 address, u32 count, u32 word_bytes, u32 data_size,
    //                data_size bytes (48-bit words re-emitted little-endian).
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto w32 = [&f](std::uint32_t v) {
        const std::uint8_t b[4] = {
            static_cast<std::uint8_t>(v),
            static_cast<std::uint8_t>(v >> 8),
            static_cast<std::uint8_t>(v >> 16),
            static_cast<std::uint8_t>(v >> 24)};
        f.write(reinterpret_cast<const char*>(b), 4);
    };
    f.write("X32DSPIM", 8);
    w32(1);
    w32(static_cast<std::uint32_t>(segs.size()));
    for (const auto& s : segs) {
        w32(s.address);
        w32(s.count);
        w32(s.word_bytes);
        w32(s.data_size);
        if (!s.data_size) continue;
        if (s.word_bytes == 6) {
            for (std::uint32_t i = 0; i < s.count; ++i) {
                const std::uint64_t w = x32::ldr::sharc_decode_instruction(
                    raw.data() + s.data_offset + i * 6);
                std::uint8_t b[6];
                for (int k = 0; k < 6; ++k) {
                    b[k] = static_cast<std::uint8_t>(w >> (8 * k));
                }
                f.write(reinterpret_cast<const char*>(b), 6);
            }
        } else {
            f.write(reinterpret_cast<const char*>(raw.data() + s.data_offset),
                    s.data_size);
        }
    }
    return f.good();
}

int cmd_dsp_image(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> targets;
    if (const char* m = arg_value(argc, argv, "--member")) {
        targets.push_back(m);
    } else {
        for (const auto& mem : c.members()) {
            if (mem.path.find("dsp_image") != std::string::npos) {
                targets.push_back(mem.path);
            }
        }
    }
    const char* out = arg_value(argc, argv, "--out");
    for (const auto& path : targets) {
        auto image = read_member_plain(c, path);
        if (image.empty()) continue;
        x32::ldr::BootStream bs;
        x32::ldr::parse_boot_stream(image, &bs, nullptr);
        std::vector<x32::ldr::MemorySegment> segs;
        x32::ldr::build_memory_map(bs, &segs, nullptr);

        std::uint64_t words48 = 0, words32 = 0, words_zero = 0, payload = 0;
        for (const auto& s : segs) {
            if (s.word_bytes == 6 && s.data_size) words48 += s.count;
            else if (s.data_size) words32 += s.count;
            else words_zero += s.count;
            payload += s.data_size;
        }
        std::printf("\n%s (%zu bytes)\n", path.c_str(), image.size());
        std::printf("  segments: %zu  code: %llu words (48-bit)  data: %llu "
                    "words (32-bit)  zero: %llu words  payload: %llu bytes\n",
                    segs.size(),
                    static_cast<unsigned long long>(words48),
                    static_cast<unsigned long long>(words32),
                    static_cast<unsigned long long>(words_zero),
                    static_cast<unsigned long long>(payload));

        auto sorted = segs;
        std::sort(sorted.begin(), sorted.end(),
                  [](const x32::ldr::MemorySegment& a,
                     const x32::ldr::MemorySegment& b) {
                      return a.address < b.address;
                  });
        std::printf("  memory regions:\n");
        std::size_t i = 0;
        while (i < sorted.size()) {
            std::uint64_t a = sorted[i].address;
            std::uint64_t end = a + sorted[i].count;
            std::uint64_t n48 = 0, n32 = 0, nz = 0;
            std::size_t j = i;
            while (j < sorted.size() && sorted[j].address <= end) {
                const auto& s = sorted[j];
                end = std::max<std::uint64_t>(end, s.address + s.count);
                if (s.word_bytes == 6 && s.data_size) n48 += s.count;
                else if (s.data_size) n32 += s.count;
                else nz += s.count;
                ++j;
            }
            std::printf("    0x%06llx-0x%06llx  %6llu words",
                        static_cast<unsigned long long>(a),
                        static_cast<unsigned long long>(end),
                        static_cast<unsigned long long>(end - a));
            if (n48) std::printf("  code:%llu", static_cast<unsigned long long>(n48));
            if (n32) std::printf("  init:%llu", static_cast<unsigned long long>(n32));
            if (nz) std::printf("  zero:%llu", static_cast<unsigned long long>(nz));
            std::printf("\n");
            i = j;
        }
        if (out) {
            std::string out_path = out;
            if (targets.size() > 1) {
                const std::filesystem::path op(out);
                const std::string member =
                    std::filesystem::path(path).filename().string();
                out_path = (op.parent_path() /
                            (op.stem().string() + "_" + member +
                             op.extension().string())).string();
            }
            if (write_dsp_image(out_path, segs, image)) {
                std::printf("  wrote %s\n", out_path.c_str());
            } else {
                std::fprintf(stderr, "  write failed: %s\n", out_path.c_str());
            }
        }
    }
    return 0;
}

int cmd_dsp_run(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    std::vector<std::string> targets;
    if (const char* m = arg_value(argc, argv, "--member")) {
        targets.push_back(m);
    } else {
        for (const auto& mem : c.members()) {
            if (mem.path.find("dsp_image") != std::string::npos) {
                targets.push_back(mem.path);
            }
        }
    }
    const char* entry_arg = arg_value(argc, argv, "--entry");
    const char* steps_arg = arg_value(argc, argv, "--steps");
    const std::uint64_t max_steps =
        steps_arg ? std::strtoull(steps_arg, nullptr, 0) : 200;
    const bool trace = has_flag(argc, argv, "--trace");
    const bool dump_regs = has_flag(argc, argv, "--regs");
    const bool skip_unknown = has_flag(argc, argv, "--skip-unknown");

    for (const auto& path : targets) {
        auto image = read_member_plain(c, path);
        if (image.empty()) continue;
        x32::ldr::BootStream bs;
        x32::ldr::parse_boot_stream(image, &bs, nullptr);
        std::vector<x32::ldr::MemorySegment> segs;
        x32::ldr::build_memory_map(bs, &segs, nullptr);

        x32::dsp::SharcCore core;
        // --spi-boot: real SPI-slave boot from reset. The core starts in
        // the boot-ROM state (empty RAM, SPI DMA armed for the 256-word
        // kernel) and the raw LDR file is clocked in word by word exactly
        // as the ARM sends it (MSB-first wire word = bitrev32(file LE word),
        // verified 12694/12694 against captured CSPI1 traffic).
        const bool spi_boot = has_flag(argc, argv, "--spi-boot");
        std::vector<std::uint32_t> boot_wire;
        if (spi_boot) {
            core.boot_reset_spi_slave();
            for (std::size_t i = 0; i + 4 <= image.size(); i += 4) {
                std::uint32_t w = 0;
                for (int b = 0; b < 4; ++b)
                    w |= static_cast<std::uint32_t>(image[i + b]) << (8 * b);
                std::uint32_t rev = 0;
                for (int k = 0; k < 32; ++k) rev |= ((w >> k) & 1u) << (31 - k);
                boot_wire.push_back(rev);
            }
        } else if (!core.load(segs, image, &err)) {
            std::fprintf(stderr, "%s: load failed: %s\n", path.c_str(),
                         err.c_str());
            continue;
        }
        core.skip_unknown = skip_unknown;
        if (spi_boot) {
            // pc/idle set by boot_reset_spi_slave
        } else if (entry_arg) {
            core.pc = static_cast<std::uint32_t>(
                std::strtoul(entry_arg, nullptr, 0));
        } else {
            // Reset vector (RSTI) inside the FINAL_INIT-loaded IVT.
            core.pc = 0x90004;
            bool have_ivt = false;
            for (const auto& s : bs.sections) have_ivt |= (s.tag == 0);
            if (!have_ivt) {
                for (const auto& s : bs.sections) {
                    if (s.tag == 0x05) {
                        core.pc = s.address;
                        break;
                    }
                }
            }
        }
        std::printf("\n%s  entry=0x%06x  steps<=%llu\n", path.c_str(),
                    core.pc, static_cast<unsigned long long>(max_steps));
        std::uint64_t ran = 0;
        std::uint64_t t0 = core.unsupported;
        const char* irq_arg = arg_value(argc, argv, "--irq");
        const char* irq_at_arg = arg_value(argc, argv, "--irq-at");
        const char* irq_per_arg = arg_value(argc, argv, "--irq-period");
        const int irq_vec = irq_arg ? std::atoi(irq_arg) : -1;
        const char* tf_arg = arg_value(argc, argv, "--trace-from");
        const std::uint64_t trace_from =
            tf_arg ? std::strtoull(tf_arg, nullptr, 0) : 0;
        const std::uint64_t irq_at =
            irq_at_arg ? std::strtoull(irq_at_arg, nullptr, 0) : 0;
        const std::uint64_t irq_per =
            irq_per_arg ? std::strtoull(irq_per_arg, nullptr, 0) : 0;
        const char* ss_arg = arg_value(argc, argv, "--sample-steps");
        const std::uint64_t sample_steps =
            ss_arg ? std::strtoull(ss_arg, nullptr, 0) : 0;
        core.sport_log = has_flag(argc, argv, "--sport-log");
        core.spi_log = has_flag(argc, argv, "--spi-log");
        // --spi-feed 2a,..... : master-clocked 32-bit words for the DSP
        // SPI slave, one every --spi-feed-every instructions (default 1000).
        std::vector<std::uint32_t> spi_feed;
        if (const char* sf = arg_value(argc, argv, "--spi-feed")) {
            const char* p = sf;
            while (*p) {
                spi_feed.push_back(
                    static_cast<std::uint32_t>(std::strtoul(p, nullptr, 0)));
                while (*p && *p != ',') ++p;
                if (*p == ',') ++p;
            }
        }
        const char* sfe_arg = arg_value(argc, argv, "--spi-feed-every");
        std::uint64_t feed_every =
            sfe_arg ? std::strtoull(sfe_arg, nullptr, 0) : 1000;
        std::size_t feed_idx = 0;
        if (spi_boot) {
            // the boot stream goes first, then any --spi-feed words
            spi_feed.insert(spi_feed.begin(), boot_wire.begin(),
                            boot_wire.end());
            // ARM boot sender: CSPI1 CONREG 0x01F4003B -> DATARATE 4 ->
            // 66.5 MHz / 2^6 = 1.039 MHz; a 32-bit word takes 30.8 us =
            // ~8190 cycles of the 266 MHz SHARC. No DSP flow control.
            if (!sfe_arg) feed_every = 8190;
        }
        // --spi-handshake: after the image, send the ARM's verification
        // frame (FEDCBA98 0009800C 00000002 0 0 0) and report replies.
        const bool spi_hs = has_flag(argc, argv, "--spi-handshake");
        const std::size_t hs_at = spi_feed.size();
        if (spi_hs) {
            const std::uint32_t hs[6] = {0xFEDCBA98u, 0x0009800Cu, 2u,
                                         0u, 0u, 0u};
            spi_feed.insert(spi_feed.end(), hs, hs + 6);
        }
        std::vector<std::uint32_t> spi_replies;
        std::uint64_t feed_gap = 0; // extra idle steps before the handshake
        if (const char* g = arg_value(argc, argv, "--spi-hs-delay"))
            feed_gap = std::strtoull(g, nullptr, 0);
        // Audio probe: --rx-tone feeds a 1 kHz sine (-12 dBFS, 32-bit
        // left-justified signed) on every receive slot; transmit words are
        // tallied per SPORT/channel/slot (nonzero count and peak).
        struct AudioProbe {
            bool tone = false;
            double freq = 1000.0;
            int slot = -1; // driven RX slot (-1 = all)
            std::uint64_t nz[8][2][16] = {};
            std::uint64_t sum[8][2][16] = {}; // sum |sample| (mean abs)
            std::uint32_t peak[8][2][16] = {};
            std::uint32_t last[8][2][16] = {};
        };
        static AudioProbe probe;
        probe = AudioProbe{};
        probe.tone = has_flag(argc, argv, "--rx-tone");
        if (const char* rf = arg_value(argc, argv, "--rx-freq"))
            probe.freq = std::strtod(rf, nullptr);
        if (const char* rs = arg_value(argc, argv, "--rx-slot"))
            probe.slot = std::atoi(rs);
        core.io_ctx = &probe;
        core.rx_source = [](void* ctx, unsigned, unsigned, unsigned slot,
                            std::uint64_t frame) -> std::uint32_t {
            auto* p = static_cast<AudioProbe*>(ctx);
            if (!p->tone) return 0;
            if (p->slot >= 0 && static_cast<int>(slot) != p->slot) return 0;
            const double v =
                0.25 * std::sin(2.0 * 3.14159265358979 * p->freq *
                                static_cast<double>(frame) / 48000.0);
            return static_cast<std::uint32_t>(
                static_cast<std::int32_t>(v * 2147483647.0));
        };
        // --tx-cap N,C,SLOT,FILE captures signed 32-bit LE PCM for one
        // transmit tap across the run (deterministic audio validation).
        struct TxCap {
            bool on = false;
            unsigned n = 0, ch = 0, slot = 0;
            std::FILE* f = nullptr;
        };
        static TxCap cap;
        cap = TxCap{};
        if (const char* tc = arg_value(argc, argv, "--tx-cap")) {
            unsigned n = 0, sl = 0;
            char ch = 'A', path[512] = {};
            if (std::sscanf(tc, "%u,%c,%u,%511s", &n, &ch, &sl, path) == 4) {
                cap.on = true;
                cap.n = n;
                cap.ch = (ch == 'B' || ch == 'b') ? 1 : 0;
                cap.slot = sl;
                cap.f = std::fopen(path, "wb");
                if (!cap.f) {
                    std::fprintf(stderr, "tx-cap: cannot open %s\n", path);
                    cap.on = false;
                }
            }
        }
        core.tx_sink = [](void* ctx, unsigned n, unsigned ch, unsigned slot,
                          std::uint64_t, std::uint32_t value) {
            auto* p = static_cast<AudioProbe*>(ctx);
            if (slot >= 16) return;
            p->last[n][ch][slot] = value;
            if (cap.on && n == cap.n && ch == cap.ch && slot == cap.slot &&
                cap.f) {
                const std::int32_t s = static_cast<std::int32_t>(value);
                std::fwrite(&s, 4, 1, cap.f);
            }
            if (!value) return;
            ++p->nz[n][ch][slot];
            const std::int32_t sv = static_cast<std::int32_t>(value);
            const std::uint64_t mag = static_cast<std::uint64_t>(
                sv < 0 ? -static_cast<std::int64_t>(sv) : sv);
            p->sum[n][ch][slot] += mag;
            if (mag > p->peak[n][ch][slot])
                p->peak[n][ch][slot] = static_cast<std::uint32_t>(mag);
        };
        const bool prof = has_flag(argc, argv, "--profile-mem");
        if (!trace && !prof && max_steps >= 5000000 && spi_feed.empty()) {
            core.compile_jit();
        }
        std::unordered_map<std::uint32_t, std::uint64_t> prd, pwr;
        while (ran < max_steps) {
            if (prof && !core.prof_rd && core.interrupts_taken > 0) {
                core.prof_rd = &prd;
                core.prof_wr = &pwr;
            }
            if (feed_every && feed_idx < spi_feed.size() &&
                ran % feed_every == 0) {
                if (feed_idx == hs_at && feed_gap) {
                    --feed_gap; // let the booted program run first
                } else {
                    const std::uint32_t rep =
                        core.spi_feed(spi_feed[feed_idx]);
                    if (feed_idx >= hs_at) spi_replies.push_back(rep);
                    ++feed_idx;
                }
            }
            if (sample_steps && ran && ran % sample_steps == 0) {
                core.sport_frame();
            }
            if (irq_vec >= 0 && ran >= irq_at &&
                (ran == irq_at ||
                 (irq_per && (ran - irq_at) % irq_per == 0))) {
                core.raise_interrupt(static_cast<unsigned>(irq_vec));
            }
            const bool tr = trace && ran >= trace_from;
            if (!tr && !prof) {
                std::uint64_t next_ev = max_steps;
                if (trace && ran < trace_from && trace_from < next_ev) {
                    next_ev = trace_from;
                }
                if (feed_every && (feed_idx < spi_feed.size() || feed_gap)) {
                    const std::uint64_t nf =
                        ((ran / feed_every) + 1) * feed_every;
                    if (nf < next_ev) next_ev = nf;
                }
                if (sample_steps) {
                    const std::uint64_t ns =
                        ((ran / sample_steps) + 1) * sample_steps;
                    if (ns < next_ev) next_ev = ns;
                }
                if (irq_vec >= 0) {
                    if (ran < irq_at && irq_at < next_ev) next_ev = irq_at;
                    else if (ran >= irq_at && irq_per) {
                        const std::uint64_t ni =
                            irq_at + (((ran - irq_at) / irq_per) + 1) * irq_per;
                        if (ni < next_ev) next_ev = ni;
                    }
                }
                const std::uint64_t chunk = next_ev - ran;
                const std::uint64_t got = core.run_cycles(chunk);
                ran += got;
                if (got < chunk && core.last_error != x32::dsp::SharcCore::Result::ok) {
                    const auto r = core.last_error;
                    std::printf("  stopped: %s at pc=0x%06x after %llu steps\n",
                                r == x32::dsp::SharcCore::Result::fault ? "fault"
                                : r == x32::dsp::SharcCore::Result::unsupported
                                    ? "unsupported"
                                    : "halted",
                                core.pc, static_cast<unsigned long long>(ran));
                    break;
                }
                continue;
            }
            std::string iline;
            if (core.check_interrupts(tr ? &iline : nullptr) && tr) {
                std::printf("%s\n", iline.c_str());
            }
            std::string line;
            auto r = core.step(tr ? &line : nullptr);
            ++ran;
            if (r == x32::dsp::SharcCore::Result::idle) continue; // waiting
            if (tr || r != x32::dsp::SharcCore::Result::ok) {
                std::printf("  %-96s%s\n", line.c_str(),
                            r == x32::dsp::SharcCore::Result::ok ? "" : " <<");
            }
            if (r != x32::dsp::SharcCore::Result::ok) {
                std::printf("  stopped: %s at pc=0x%06x after %llu steps\n",
                            r == x32::dsp::SharcCore::Result::idle ? "idle"
                            : r == x32::dsp::SharcCore::Result::fault ? "fault"
                            : r == x32::dsp::SharcCore::Result::unsupported
                                ? "unsupported"
                                : "halted",
                            core.pc, static_cast<unsigned long long>(ran));
                break;
            }
        }
        if (cap.f) {
            std::fclose(cap.f);
            cap.f = nullptr;
        }
        std::printf("  final pc=0x%06x  loops=%zu  pcstack=%zu  "
                    "unsupported=%llu\n",
                    core.pc, core.loops.size(), core.pcstack.size(),
                    static_cast<unsigned long long>(core.unsupported - t0));
        std::printf("  mode1=%08x imask=%08x lirptl=%08x irptl=%08x "
                    "interrupts_taken=%llu\n",
                    core.mode1, core.imask, core.lrptl, core.irptl,
                    static_cast<unsigned long long>(core.interrupts_taken));
        if (spi_boot || spi_hs) {
            core.sync_all_ram_pm();
            std::printf("  spi: words_in=%llu fed=%zu/%zu idle=%d\n",
                        static_cast<unsigned long long>(core.spi_words),
                        feed_idx, spi_feed.size(), core.idle ? 1 : 0);
            std::printf("  IVT P1I @0x90030: %012llx %012llx  P6I @0x90044: "
                        "%012llx  reset @0x90004: %012llx %012llx\n",
                        static_cast<unsigned long long>(core.pm[0x90030]),
                        static_cast<unsigned long long>(core.pm[0x90031]),
                        static_cast<unsigned long long>(core.pm[0x90044]),
                        static_cast<unsigned long long>(core.pm[0x90004]),
                        static_cast<unsigned long long>(core.pm[0x90005]));
            if (!spi_replies.empty()) {
                std::printf("  handshake replies (wire order):");
                for (auto v : spi_replies) std::printf(" %08x", v);
                std::printf("\n");
            }
            // Compare against the statically parsed LDR image.
            x32::dsp::SharcCore ref;
            if (ref.load(segs, image, &err)) {
                ref.sync_all_ram_pm();
                std::size_t pm_diff = 0, dm_diff = 0, first_pm = 0,
                            first_dm = 0;
                for (std::uint32_t a = 0x90000; a < 0x100000; ++a) {
                    if (ref.is_code[a] && ref.pm[a] != core.pm[a]) {
                        if (!pm_diff++) first_pm = a;
                    }
                }
                for (std::uint32_t a = 0x98000; a < 0x100000; ++a) {
                    if (ref.dm[a] != core.dm[a]) {
                        if (!dm_diff++) first_dm = a;
                    }
                }
                std::printf("  vs static LDR image: code words differing=%zu"
                            " (first %05zx)  data words differing=%zu (first "
                            "%05zx)\n",
                            pm_diff, first_pm, dm_diff, first_dm);
            }
        }
        if (sample_steps) {
            std::printf("  sport: frames=%llu irqs=%llu blocks:",
                        static_cast<unsigned long long>(core.frames),
                        static_cast<unsigned long long>(core.sport_irqs));
            for (unsigned n = 0; n < 8; ++n)
                for (unsigned ch = 0; ch < 2; ++ch)
                    if (core.sport_dma[n][ch].blocks)
                        std::printf(" SP%u%c=%llu", n, ch ? 'B' : 'A',
                                    static_cast<unsigned long long>(
                                        core.sport_dma[n][ch].blocks));
            std::printf("\n");
            for (unsigned n = 0; n < 8; ++n)
                for (unsigned ch = 0; ch < 2; ++ch)
                    for (unsigned sl = 0; sl < 16; ++sl)
                        if (probe.nz[n][ch][sl])
                            std::printf("  tx SP%u%c slot%u: nonzero=%llu "
                                        "peak=%08x avg=%08x last=%08x\n",
                                        n, ch ? 'B' : 'A', sl,
                                        static_cast<unsigned long long>(
                                            probe.nz[n][ch][sl]),
                                        probe.peak[n][ch][sl],
                                        static_cast<std::uint32_t>(
                                            probe.sum[n][ch][sl] /
                                            probe.nz[n][ch][sl]),
                                        probe.last[n][ch][sl]);
            if (!core.spi_tx.empty()) {
                std::printf("  spi tx words=%zu first:",
                            core.spi_tx.size());
                for (std::size_t i = 0;
                     i < core.spi_tx.size() && i < 16; ++i)
                    std::printf(" %08x", core.spi_tx[i]);
                std::printf("\n");
            }
        }
        if (prof) {
            core.prof_rd = core.prof_wr = nullptr;
            std::map<std::uint32_t, std::pair<std::uint64_t, std::uint64_t>> pg;
            for (const auto& kv : prd) pg[kv.first].first = kv.second;
            for (const auto& kv : pwr) pg[kv.first].second = kv.second;
            std::printf("  mem profile (page=addr>>6: reads writes):\n");
            for (const auto& kv : pg) {
                std::printf("    %08x-%08x r=%llu w=%llu\n", kv.first << 6,
                            (kv.first << 6) + 0x3F,
                            static_cast<unsigned long long>(kv.second.first),
                            static_cast<unsigned long long>(kv.second.second));
            }
        }
        if (!core.unknown_ops.empty()) {
            std::printf("  skipped unknown ops (cu<<8|op):");
            for (const auto& kv : core.unknown_ops) {
                std::printf(" %03x:%llu", kv.first,
                            static_cast<unsigned long long>(kv.second));
            }
            std::printf("\n");
        }
        if (dump_regs) {
            std::printf("  R: ");
            for (int i = 0; i < 16; ++i) {
                std::printf("R%d=%llx ", i,
                            static_cast<unsigned long long>(core.r[i]));
            }
            std::printf("\n  I: ");
            for (int i = 0; i < 8; ++i) {
                std::printf("I%d=%x ", i, core.ireg[i]);
            }
            std::printf("\n  M: ");
            for (int i = 0; i < 8; ++i) {
                std::printf("M%d=%x ", i, core.mreg[i]);
            }
            std::printf("\n  L: ");
            for (int i = 0; i < 8; ++i) {
                std::printf("L%d=%x ", i, core.lreg[i]);
            }
            std::printf("\n  B: ");
            for (int i = 0; i < 8; ++i) {
                std::printf("B%d=%x ", i, core.breg[i]);
            }
            std::printf("\n  mode1=%08x mode2=%08x ustat1=%08x ustat2=%08x "
                        "ustat3=%08x ustat4=%08x astat=%08x\n",
                        core.mode1, core.mode2, core.ustat[0], core.ustat[1],
                        core.ustat[2], core.ustat[3], core.astat);
        }
    }
    return 0;
}

int cmd_run(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    x32::dcp::Container c;
    std::string err;
    if (!c.load(argv[2], &err)) {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 1;
    }
    const char* hw = arg_value(argc, argv, "--hw-rev");
    print_diagnostics(c, hw ? hw : "A");

    const auto image = read_member_plain(c, "binary/dcpapp.bin");
    if (image.empty()) {
        std::fprintf(stderr, "binary/dcpapp.bin not found\n");
        return 1;
    }
    std::printf("dcpapp.bin:    %zu bytes, ARM entry 0x80000000\n", image.size());

    const char* wd = arg_value(argc, argv, "--workdir");
    const std::string workdir = wd ? wd : "x32emu-work";
    const char* tmo = arg_value(argc, argv, "--timeout");
    const int timeout = tmo ? std::atoi(tmo) : 20;
    std::string qemu = arg_value(argc, argv, "--qemu") ? arg_value(argc, argv, "--qemu") : x32::emu::find_qemu_system_arm();
    std::printf("QEMU:          %s\n", qemu.c_str());

    // Bootloader hand-off: configuration blob in IRAM (0x78000000).
    const char* cfg = arg_value(argc, argv, "--config");
    const std::string payload = cfg ? cfg : x32::model::default_x32_boot_config();
    const auto boot_config = x32::model::build_boot_config(payload);
    std::printf("Boot config:   %s\n", payload.c_str());

    std::vector<std::string> extra;
    const char* sd = arg_value(argc, argv, "--sd");
    if (sd) {
        extra.push_back("-drive");
        extra.push_back(std::string("if=sd,index=0,format=raw,file=") + sd);
        std::printf("SD card:       %s\n", sd);
    }

    x32::emu::QemuDisplayOptions display;
    if (has_flag(argc, argv, "--gui")) {
        display.vnc = "0.0.0.0:32";
        display.monitor = "tcp:127.0.0.1:4590,server,nowait";
        display.nic = "user,hostfwd=udp::10023-:10023";
    }
    if (const char* v = arg_value(argc, argv, "--vnc")) display.vnc = v;
    if (const char* m = arg_value(argc, argv, "--monitor")) display.monitor = m;
    if (has_flag(argc, argv, "--osc") && display.nic.empty()) {
        display.nic = "user,hostfwd=udp::10023-:10023";
    }
    if (has_flag(argc, argv, "--no-trace")) display.trace = false;
    if (!display.vnc.empty()) std::printf("VNC:           %s (port 5932 for :32)\n", display.vnc.c_str());
    if (!display.nic.empty()) std::printf("OSC:           udp localhost:10023 -> guest\n");

    const auto r = x32::emu::run_imx25(qemu, image, 0x80000000u, workdir, timeout,
                                       boot_config, extra, display);
    std::printf("command:       %s\n", r.command.c_str());
    std::printf("exit:          %d%s\n", r.exit_code, r.timed_out ? " (timeout; expected for a running console)" : "");
    if (!r.stdout_text.empty()) std::printf("qemu stdout:\n%s\n", r.stdout_text.c_str());
    if (!r.serial_log.empty()) std::printf("guest serial (first 2 KB):\n%.2048s\n", r.serial_log.c_str());
    if (!r.qemu_log.empty()) std::printf("qemu trace (unimplemented/guest errors, first 4 KB):\n%.4096s\n", r.qemu_log.c_str());
    return 0;
}

// dsp-replay <rec.txt> <cs> --mark-ms T
//
// Replays a CSPI1 recording made by the patched QEMU (X32_CSPI_REC: lines
// "t_ns cs word reply") into one real SHARC core:
//  1. boot from the boot-ROM reset state with the recorded boot stream at
//     its recorded timing (this is the LDR image the ARM actually sent),
//     followed by the recorded verify frame;
//  2. runtime FIQ-engine frames recorded before T: every WRITE frame that
//     changes DSP memory (vs. a shadow of earlier writes) is clocked into
//     the DSP's own SPI ISR at the CONREG wire rate (16.6 MHz, 512 SHARC
//     cycles per word). Read frames (meters) and identical rewrites are
//     skipped and long idle gaps are compressed (documented caveat);
//  3. audio: a 1 kHz sine at -12 dBFS on every SPORT RX slot, SPORT frames
//     every 5541 cycles (266 MHz / 48 kHz); the TX of every slot is
//     measured (RMS) in a window W1 after settling;
//  4. the frames recorded at/after T (the parameter change) are clocked in
//     the same way, the audio settles, and window W2 is measured.
// Output: per TX slot, RMS in W1 and W2 and the change in dB.
int cmd_dsp_replay(int argc, char** argv) {
    if (argc < 4) { usage(); return 2; }
    // Optional: dump every (request word, real SHARC reply) pair so the QEMU
    // DSP stub can be driven from real DSP state (bring-up/co-sim experiments).
    FILE* reply_dump = nullptr;
    if (const char* rp = arg_value(argc, argv, "--dump-replies")) {
        reply_dump = std::fopen(rp, "w");
        if (!reply_dump) {
            std::fprintf(stderr, "cannot open reply dump: %s\n", rp);
            return 1;
        }
    }
    const char* path = argv[2];
    const unsigned want_cs = static_cast<unsigned>(std::atoi(argv[3]));
    const char* mark_arg = arg_value(argc, argv, "--mark-ms");
    const double mark_ns = mark_arg ? std::strtod(mark_arg, nullptr) * 1e6 : 1e30;
    const double settle_s = arg_value(argc, argv, "--settle-s")
        ? std::strtod(arg_value(argc, argv, "--settle-s"), nullptr) : 0.25;
    const double win_s = arg_value(argc, argv, "--window-s")
        ? std::strtod(arg_value(argc, argv, "--window-s"), nullptr) : 0.1;
    const double freq = arg_value(argc, argv, "--freq")
        ? std::strtod(arg_value(argc, argv, "--freq"), nullptr) : 1000.0;
    constexpr double kCclk = 266.0e6;           // SHARC core clock
    constexpr std::uint64_t kSampleSteps = 5541; // 266 MHz / 48 kHz
    constexpr std::uint64_t kWireSteps = 512;    // 32 bits @ 16.6 MHz

    std::FILE* f = std::fopen(path, "r");
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path); return 1; }
    std::vector<std::pair<std::int64_t, std::uint32_t>> rec;
    {
        long long t; unsigned cs; unsigned w, rep;
        while (std::fscanf(f, "%lld %u %x %x", &t, &cs, &w, &rep) == 4)
            if (cs == want_cs) rec.push_back({t, w});
        std::fclose(f);
    }
    // Boot stream ends with the verify frame (last occurrence).
    const std::uint32_t kMagic = 0xFEDCBA98u;
    std::size_t boot_end = 0;
    for (std::size_t i = 0; i + 5 < rec.size(); ++i) {
        if (rec[i].second == kMagic && rec[i + 1].second == 0x0009800Cu &&
            rec[i + 2].second == 2 && rec[i + 3].second == 0 &&
            rec[i + 4].second == 0 && rec[i + 5].second == 0) {
            boot_end = i + 6;
            break; // the first verify frame terminates the boot phase
        }
    }
    if (!boot_end) { std::fprintf(stderr, "no verify frame for cs%u\n", want_cs); return 1; }

    // Decode runtime frames; keep memory-changing write frames.
    struct Frame { std::int64_t t; std::vector<std::uint32_t> words; std::uint32_t addr; std::uint32_t cnt; };
    std::vector<Frame> phase_a, phase_b;
    std::unordered_map<std::uint32_t, std::uint32_t> shadow;
    std::size_t total_frames = 0, read_frames = 0, dup_frames = 0;
    for (std::size_t i = boot_end; i + 2 < rec.size();) {
        if (rec[i].second != kMagic) { ++i; continue; }
        const std::uint32_t hdr = rec[i + 1].second, cnt = rec[i + 2].second;
        const bool write = hdr & (1u << 30);
        const std::size_t j = i + 3 + (write ? 0 : 1);
        ++total_frames;
        if (j + cnt > rec.size()) break;
        if (!write) { ++read_frames; i = j + cnt; continue; }
        bool changes = false;
        const std::uint32_t base = hdr & 0xFFFFF;
        for (std::uint32_t k = 0; k < cnt; ++k) {
            std::uint32_t v = rec[j + k].second;
            if (v == 0xFEDCBA97u) v = kMagic;
            auto it = shadow.find(base + k);
            if (it == shadow.end() || it->second != v) { changes = true; shadow[base + k] = v; }
        }
        if (!changes) { ++dup_frames; i = j + cnt; continue; }
        Frame fr{rec[i].first, {}, base, cnt};
        for (std::size_t k = i; k < j + cnt; ++k) fr.words.push_back(rec[k].second);
        (static_cast<double>(rec[i].first) < mark_ns ? phase_a : phase_b).push_back(std::move(fr));
        i = j + cnt;
    }
    std::printf("cs%u: %zu words; boot %zu words; runtime frames %zu "
                "(reads %zu, identical rewrites %zu, applied: %zu before mark, "
                "%zu at/after mark)\n", want_cs, rec.size(), boot_end,
                total_frames, read_frames, dup_frames, phase_a.size(),
                phase_b.size());
    for (const auto& fr : phase_b)
        std::printf("  mark frame t=%.3f ms addr %05x x%u\n", fr.t / 1e6, fr.addr, fr.cnt);

    x32::dsp::SharcCore core;
    core.boot_reset_spi_slave();
    if (const char* wa = arg_value(argc, argv, "--watch-rd"))
        core.watch_addr = static_cast<std::uint32_t>(std::strtoul(wa, nullptr, 16));
    if (const char* ww = arg_value(argc, argv, "--watch-wr"))
        core.watchw_addr = static_cast<std::uint32_t>(std::strtoul(ww, nullptr, 16));
    // --wtrace LO,HI,N : log storage writes in [LO,HI] (whole run, incl. boot)
    if (const char* wt = arg_value(argc, argv, "--wtrace")) {
        unsigned lo = 1, hi = 0;
        unsigned long long n = 0;
        std::sscanf(wt, "%x,%x,%llu", &lo, &hi, &n);
        core.wt_lo = lo; core.wt_hi = hi; core.wt_left = n;
        if (has_flag(argc, argv, "--wtrace-reads")) {
            core.wt_reads = true;
            core.rt_left = n;
        }
    }
    struct Probe {
        double freq = 1000.0;
        int only_n = -1, only_ch = -1, only_slot = -1; // --rx-only n,A|B,slot
        bool multitone = false; // --multitone: input k gets 200*(k+1) Hz
        bool mix_dsp = false;   // cs0: SP2A/SP2B/SP3B carry IEEE-754 float RX
        std::vector<float> cap[8][2][16];
        bool measure = false;
        double sumsq[8][2][16] = {};
        std::uint64_t n[8][2][16] = {};
    };
    static Probe pr;
    pr = Probe{};
    pr.freq = freq;
    pr.mix_dsp = (want_cs == 0);
    if (const char* ro = arg_value(argc, argv, "--rx-only")) {
        unsigned n = 0, sl = 0;
        char ch = 'A';
        if (std::sscanf(ro, "%u,%c,%u", &n, &ch, &sl) == 3) {
            pr.only_n = static_cast<int>(n);
            pr.only_ch = (ch == 'B' || ch == 'b') ? 1 : 0;
            pr.only_slot = static_cast<int>(sl);
        }
    }
    pr.multitone = has_flag(argc, argv, "--multitone");
    core.io_ctx = &pr;
    core.rx_source = [](void* ctx, unsigned n, unsigned ch, unsigned slot,
                        std::uint64_t frame) -> std::uint32_t {
        auto* p = static_cast<Probe*>(ctx);
        auto pack_rx = [&](double v) -> std::uint32_t {
            // Mix DSP 0x9031e..0x9032d copies SP2A/SP2B/SP3B (0xB8140..0xB81FF)
            // directly without FLOAT conversion; SP0A/B, SP1A/B, SP3A use Q31.
            if (p->mix_dsp && (n == 2 || (n == 3 && ch == 1))) {
                const float fv = static_cast<float>(v);
                std::uint32_t bits = 0;
                std::memcpy(&bits, &fv, sizeof(bits));
                return bits;
            }
            return static_cast<std::uint32_t>(
                static_cast<std::int32_t>(v * 2147483647.0));
        };
        if (p->multitone) {
            // RX SPORTs are numbered by order; input index k (0..127)
            const unsigned k = (n * 2 + ch) * 8 + (slot & 7);
            const double f = 200.0 * (k + 1);
            const double v = 0.02 * std::sin(2.0 * 3.14159265358979 * f *
                                             static_cast<double>(frame) / 48000.0);
            return pack_rx(v);
        }
        if (p->only_n >= 0 &&
            (static_cast<int>(n) != p->only_n ||
             static_cast<int>(ch) != p->only_ch ||
             static_cast<int>(slot) != p->only_slot))
            return 0;
        const double v = 0.25 * std::sin(2.0 * 3.14159265358979 * p->freq *
                                         static_cast<double>(frame) / 48000.0);
        return pack_rx(v);
    };
    core.tx_sink = [](void* ctx, unsigned n, unsigned ch, unsigned slot,
                      std::uint64_t, std::uint32_t value) {
        auto* p = static_cast<Probe*>(ctx);
        if (!p->measure || slot >= 16) return;
        const double s = static_cast<std::int32_t>(value) / 2147483648.0;
        p->sumsq[n][ch][slot] += s * s;
        ++p->n[n][ch][slot];
        p->cap[n][ch][slot].push_back(static_cast<float>(s));
    };

    std::uint64_t ran = 0;
    std::uint64_t unsupported_stop = 0;
    // --trace-range LO,HI,N : during the W2 window, print up to N executed
    // instructions with LO <= pc <= HI, plus the DAG1/DAG2 I registers.
    unsigned tr_lo = 0, tr_hi = 0, tr_left = 0;
    if (const char* tr = arg_value(argc, argv, "--trace-range"))
        std::sscanf(tr, "%x,%x,%u", &tr_lo, &tr_hi, &tr_left);
    bool tr_on = false;
    // --peek-rms A,B,..: RMS of float(DM) accumulated per step while set.
    std::vector<std::uint32_t> rms_addrs;
    std::vector<double> rms_sumsq;
    std::vector<std::uint64_t> rms_n;
    bool rms_measure = false;
    if (const char* rk = arg_value(argc, argv, "--peek-rms")) {
        const char* p = rk;
        while (*p) {
            rms_addrs.push_back(
                static_cast<std::uint32_t>(std::strtoul(p, nullptr, 16)));
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
        rms_sumsq.assign(rms_addrs.size(), 0.0);
        rms_n.assign(rms_addrs.size(), 0);
    }
    core.collect_btf_stats = has_flag(argc, argv, "--btf-stats");
    auto run_until = [&](std::uint64_t target) {
        while (ran < target && !unsupported_stop) {
            if (ran && ran % kSampleSteps == 0) core.sport_frame();
            if (rms_measure && !rms_addrs.empty() &&
                (ran & 0x3F) == 0) {
                for (std::size_t k = 0; k < rms_addrs.size(); ++k) {
                    float fv = 0;
                    const std::uint32_t u = core.read_dm(rms_addrs[k]);
                    std::memcpy(&fv, &u, 4);
                    if (fv == fv && std::fabs(fv) < 1e30) {
                        rms_sumsq[k] += static_cast<double>(fv) * fv;
                        ++rms_n[k];
                    }
                }
            }
            if (!(tr_on && tr_left)) {
                std::uint64_t next_ev = target;
                const std::uint64_t next_sport =
                    ((ran / kSampleSteps) + 1) * kSampleSteps;
                if (next_sport < next_ev) next_ev = next_sport;
                if (rms_measure && !rms_addrs.empty()) {
                    const std::uint64_t next_rms = ((ran >> 6) + 1) << 6;
                    if (next_rms < next_ev) next_ev = next_rms;
                }
                const std::uint64_t chunk = next_ev - ran;
                const std::uint64_t got = core.run_cycles(chunk);
                ran += got;
                if (got < chunk && core.last_error != x32::dsp::SharcCore::Result::ok) {
                    std::printf("  core stopped (%s) at pc=%06x after %llu steps\n",
                                core.last_error == x32::dsp::SharcCore::Result::fault ? "fault" : "unsupported",
                                core.pc, static_cast<unsigned long long>(ran));
                    unsupported_stop = ran;
                }
                continue;
            }
            core.check_interrupts(nullptr);
            const std::uint32_t pc0 = core.pc;
            const bool tr = tr_on && tr_left && pc0 >= tr_lo && pc0 <= tr_hi;
            std::string line;
            auto r = core.step(tr ? &line : nullptr);
            if (tr) {
                --tr_left;
                std::printf("T %-90s I0-7:", line.c_str());
                for (int k = 0; k < 8; ++k) std::printf(" %x", core.ireg[k]);
                std::printf(" I8-15:");
                for (int k = 8; k < 16; ++k) std::printf(" %x", core.ireg[k]);
                std::printf(" R:");
                for (int k = 0; k < 16; ++k)
                    std::printf(" %08x", static_cast<std::uint32_t>(core.r[k]));
                std::printf("\n");
            }
            ++ran;
            if (r == x32::dsp::SharcCore::Result::unsupported ||
                r == x32::dsp::SharcCore::Result::fault) {
                std::printf("  core stopped (%s) at pc=%06x after %llu steps\n",
                            r == x32::dsp::SharcCore::Result::fault ? "fault" : "unsupported",
                            core.pc, static_cast<unsigned long long>(ran));
                unsupported_stop = ran;
            }
        }
    };
    // 1. boot at recorded timing
    const std::int64_t t0 = rec[0].first;
    std::uint32_t last_reply = 0;
    for (std::size_t i = 0; i < boot_end && !unsupported_stop; ++i) {
        const std::uint64_t target = static_cast<std::uint64_t>(
            static_cast<double>(rec[i].first - t0) * kCclk / 1e9);
        run_until(target);
        last_reply = core.spi_feed(rec[i].second);
        if (reply_dump) {
            std::fprintf(reply_dump, "%08x %08x\n", rec[i].second, last_reply);
        }
    }
    core.compile_jit();
    std::printf("boot done at %.3f s DSP time, verify reply %08x, P1I %012llx\n",
                ran / kCclk, last_reply, static_cast<unsigned long long>(core.read48(0x90030)));
    auto dump_sports = [&]() {
        for (unsigned n = 0; n < 8; ++n) {
            const std::uint32_t b = x32::dsp::SharcCore::sport_base(n);
            const std::uint32_t spctl = core.dm[b + (n & 1)];
            const std::uint32_t spm = core.dm[(n & 1) ? b + 0x17 : b + 4];
            const std::uint32_t cs = core.dm[b + ((n & 1) ? 9 : 5)];
            std::printf("  SPORT%u: SPCTL=%08x (SPTRAN=%u) SPMCTL=%08x CS0=%08x\n",
                        n, spctl, (spctl >> 25) & 1, spm, cs);
            for (unsigned ch = 0; ch < 2; ++ch) {
                const auto& d = core.sport_dma[n][ch];
                std::printf("    %c: active=%d II=%05x IM=%x C=%u CP=%05x  chain:",
                            'A' + ch, d.active, d.ii, d.im, d.c, d.cp);
                std::uint32_t cp = d.cp & 0x7FFFF;
                for (int hop = 0; hop < 4 && cp; ++hop) {
                    const std::uint32_t a = cp | 0x80000; // TCB: CP,C,IM,II downward
                    std::printf(" [II=%05x IM=%x C=%u CP=%05x]", core.dm[a - 3],
                                core.dm[a - 2], core.dm[a - 1], core.dm[a]);
                    cp = core.dm[a] & 0x7FFFF;
                    if (cp == (d.cp & 0x7FFFF)) break;
                }
                std::printf("\n");
            }
        }
    };
    if (has_flag(argc, argv, "--dump-sports")) {
        run_until(ran + static_cast<std::uint64_t>(0.05 * kCclk));
        dump_sports();
    }
    const bool include_reads = has_flag(argc, argv, "--include-reads");
    struct RtFrame { std::int64_t t; std::vector<std::uint32_t> words; bool write; std::uint32_t addr; std::uint32_t cnt; };
    std::vector<RtFrame> rds_a, rds_b;
    if (include_reads) {
        for (std::size_t i = boot_end; i + 2 < rec.size();) {
            if (rec[i].second != kMagic) { ++i; continue; }
            const std::uint32_t hdr = rec[i + 1].second, cnt = rec[i + 2].second;
            const bool write = hdr & (1u << 30);
            const std::size_t j = i + 3 + (write ? 0 : 1);
            if (j + cnt > rec.size()) break;
            if (!write) {
                RtFrame fr{rec[i].first, {}, false, hdr & 0xFFFFF, cnt};
                for (std::size_t k = i; k < j + cnt; ++k) fr.words.push_back(rec[k].second);
                (static_cast<double>(rec[i].first) < mark_ns ? rds_a : rds_b).push_back(std::move(fr));
            }
            i = j + cnt;
        }
    }
    auto apply = [&](const std::vector<Frame>& frames) {
        for (const auto& fr : frames)
            for (std::uint32_t w : fr.words) {
                run_until(ran + kWireSteps);
                std::uint32_t rep = core.spi_feed(w);
                if (reply_dump) {
                    std::fprintf(reply_dump, "%08x %08x\n", w, rep);
                }
            }
    };
    auto apply_reads = [&](const std::vector<RtFrame>& frames, std::size_t limit) {
        std::size_t n = 0;
        for (const auto& fr : frames) {
            if (n++ >= limit) break;
            for (std::uint32_t w : fr.words) {
                run_until(ran + kWireSteps);
                std::uint32_t rep = core.spi_feed(w);
                if (reply_dump) {
                    std::fprintf(reply_dump, "%08x %08x\n", w, rep);
                }
            }
        }
    };
    // --peek A,B,..: DSP memory words to print at both measurement windows
    std::vector<std::uint32_t> peeks;
    if (const char* pk = arg_value(argc, argv, "--peek")) {
        const char* p = pk;
        while (*p) {
            peeks.push_back(static_cast<std::uint32_t>(std::strtoul(p, nullptr, 16)));
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
    }
    auto show_peeks = [&](const char* tag) {
        for (auto a : peeks) {
            const std::uint32_t v = core.read_dm(a);
            float fv;
            std::memcpy(&fv, &v, 4);
            std::printf("  [%s] DSP DM[%05x] = %08x (%g)\n", tag, a, v, fv);
        }
    };
    auto show_rms = [&](const char* tag) {
        for (std::size_t k = 0; k < rms_addrs.size(); ++k) {
            const double m = rms_n[k] ? std::sqrt(rms_sumsq[k] / rms_n[k])
                                      : 0.0;
            std::printf("  [%s] RMS(%05x) = %.6f (n=%llu)\n", tag,
                        rms_addrs[k], m,
                        static_cast<unsigned long long>(rms_n[k]));
            rms_sumsq[k] = 0.0;
            rms_n[k] = 0;
        }
    };
    // let main() finish init before runtime frames (ARM is far later anyway)
    run_until(ran + static_cast<std::uint64_t>(0.05 * kCclk));
    apply(phase_a);
    run_until(ran + static_cast<std::uint64_t>(settle_s * kCclk));
    if (include_reads) apply_reads(rds_a, 4);
    pr.measure = true;
    rms_measure = true;
    run_until(ran + static_cast<std::uint64_t>(win_s * kCclk));
    pr.measure = false;
    rms_measure = false;
    show_peeks("W1");
    show_rms("W1");
    Probe w1 = pr;
    for (auto& a : pr.sumsq) for (auto& b : a) for (auto& c : b) c = 0;
    for (auto& a : pr.n) for (auto& b : a) for (auto& c : b) c = 0;
    for (auto& a : pr.cap) for (auto& b : a) for (auto& c : b) c.clear();
    apply(phase_b);
    run_until(ran + static_cast<std::uint64_t>(settle_s * kCclk));
    if (include_reads) apply_reads(rds_b.empty() ? rds_a : rds_b, 4);
    tr_on = true;
    pr.measure = true;
    rms_measure = true;
    run_until(ran + static_cast<std::uint64_t>(win_s * kCclk));
    pr.measure = false;
    rms_measure = false;
    show_peeks("W2");
    show_rms("W2");
    if (core.watch_addr != 0xFFFFFFFFu) {
        std::printf("  watch-rd %05x: %llu reads from", core.watch_addr,
                    static_cast<unsigned long long>(core.watch_hits));
        for (const auto& kv : core.watch_pcs)
            std::printf(" %06x(%llu)", kv.first,
                        static_cast<unsigned long long>(kv.second));
        std::printf("\n");
    }
    if (core.watchw_addr != 0xFFFFFFFFu) {
        std::printf("  watch-wr %05x:", core.watchw_addr);
        for (const auto& kv : core.watchw_pcs)
            std::printf(" %06x(%llu)", kv.first,
                        static_cast<unsigned long long>(kv.second));
        std::printf("\n");
    }
    std::printf("DSP time %.3f s, steps %llu, P6I taken %llu, unsupported %llu\n",
                ran / kCclk, static_cast<unsigned long long>(ran),
                static_cast<unsigned long long>(core.interrupts_taken),
                static_cast<unsigned long long>(core.unsupported));
    std::printf("  btf: tst_exec=%llu set=%llu clr=%llu final=%d\n",
                static_cast<unsigned long long>(core.tst_exec),
                static_cast<unsigned long long>(core.btf_set),
                static_cast<unsigned long long>(core.btf_clr),
                (core.astat >> 18) & 1);
    {
        std::vector<std::pair<std::uint32_t,
                              x32::dsp::SharcCore::TstSite>> v(
            core.tst_sites.begin(), core.tst_sites.end());
        std::sort(v.begin(), v.end(),
                  [](const auto& a, const auto& b) {
                      return a.second.pass + a.second.fail >
                             b.second.pass + b.second.fail;
                  });
        std::printf("  tst sites (%zu):\n", v.size());
        for (std::size_t k = 0; k < v.size() && k < 15; ++k)
            std::printf("    pc=%05x sreg=%u data=%08x pass=%llu fail=%llu\n",
                        v[k].first, v[k].second.sreg, v[k].second.data,
                        static_cast<unsigned long long>(v[k].second.pass),
                        static_cast<unsigned long long>(v[k].second.fail));
    }
    // --dump-dm-range ADDR,COUNT,FILE (repeatable, appends "ADDR VALUE\n" hex lines)
    for (int ai = 1; ai < argc; ++ai)
        if (std::string(argv[ai]) == "--dump-dm-range" && ai + 1 < argc) {
            unsigned a = 0, cnt = 0;
            char p[512] = {};
            if (std::sscanf(argv[++ai], "%x,%u,%511s", &a, &cnt, p) != 3) continue;
            if (std::FILE* df = std::fopen(p, "a")) {
                for (unsigned k = 0; k < cnt; ++k)
                    std::fprintf(df, "%05x %08x\n", a + k, core.read_dm(a + k));
                std::fclose(df);
            }
        }
    // --dump-mem ADDR,COUNT (repeatable) : print DSP DM words (hex+float)
    for (int ai = 1; ai < argc; ++ai)
        if (std::string(argv[ai]) == "--dump-mem" && ai + 1 < argc) {
            unsigned a = 0, cnt = 0;
            if (std::sscanf(argv[++ai], "%x,%u", &a, &cnt) != 2) continue;
            std::printf("  mem %05x:\n", a);
            for (unsigned k = 0; k < cnt; ++k) {
                const std::uint32_t v = core.read_dm(a + k);
                float f = 0;
                std::memcpy(&f, &v, 4);
                std::printf("    %05x:%08x %+10.4g\n", a + k, v, f);
            }
        }
    {
        std::printf("\n");
        for (unsigned n = 0; n < 8; ++n)
            for (unsigned ch = 0; ch < 2; ++ch)
                std::printf("  SP%u%c dma: ii=%05x c=%u cp=%05x active=%d\n", n,
                            ch ? 'B' : 'A', core.sport_dma[n][ch].ii,
                            core.sport_dma[n][ch].c, core.sport_dma[n][ch].cp,
                            core.sport_dma[n][ch].active ? 1 : 0);
    }
    // --dump-pm ADDR,COUNT (repeatable) : print 48-bit PM code words.
    for (int ai = 1; ai < argc; ++ai)
        if (std::string(argv[ai]) == "--dump-pm" && ai + 1 < argc) {
            unsigned a = 0, cnt = 0;
            if (std::sscanf(argv[++ai], "%x,%u", &a, &cnt) != 2) continue;
            std::printf("  pm %05x:\n", a);
            for (unsigned k = 0; k < cnt; ++k)
                std::printf("    %05x:%012llx\n", a + k,
                            static_cast<unsigned long long>(
                                core.read48(a + k) & 0xFFFFFFFFFFFFull));
        }
    // --dump-out n,A|B,slot,path : write W1 then W2 samples (float text)
    if (const char* dd = arg_value(argc, argv, "--dump-out")) {
        unsigned n = 0, sl = 0;
        char ch = 'A', p[400] = {};
        if (std::sscanf(dd, "%u,%c,%u,%399s", &n, &ch, &sl, p) == 4) {
            const unsigned c = (ch == 'B' || ch == 'b') ? 1 : 0;
            if (std::FILE* o = std::fopen(p, "w")) {
                for (float v : w1.cap[n][c][sl]) std::fprintf(o, "1 %.9f\n", v);
                for (float v : pr.cap[n][c][sl]) std::fprintf(o, "2 %.9f\n", v);
                std::fclose(o);
            }
        }
    }
    if (pr.multitone) {
        // Goertzel amplitude of input k's tone in an output capture.
        auto tone_db = [](const std::vector<float>& x, double f) {
            if (x.size() < 64) return -999.0;
            const double w = 2.0 * 3.14159265358979 * f / 48000.0;
            const double cw = 2.0 * std::cos(w);
            double s1 = 0, s2 = 0;
            for (float v : x) { const double s0 = v + cw * s1 - s2; s2 = s1; s1 = s0; }
            const double pw = s1 * s1 + s2 * s2 - cw * s1 * s2;
            const double amp = 2.0 * std::sqrt(std::max(pw, 0.0)) / x.size();
            return amp > 0 ? 20.0 * std::log10(amp) : -999.0;
        };
        std::printf("multitone routing (input k = 200*(k+1) Hz at -33.98 dBFS; "
                    "k = (rxSPORT*2+ch)*8+slot):\n");
        for (unsigned n = 0; n < 8; ++n)
            for (unsigned ch = 0; ch < 2; ++ch)
                for (unsigned sl = 0; sl < 16; ++sl) {
                    const auto& a = w1.cap[n][ch][sl];
                    const auto& b = pr.cap[n][ch][sl];
                    if (a.empty() && b.empty()) continue;
                    std::string line;
                    for (unsigned k = 0; k < 64; ++k) {
                        const double f = 200.0 * (k + 1);
                        const double d1 = tone_db(a, f), d2 = tone_db(b, f);
                        if (d1 < -70 && d2 < -70) continue;
                        char t[96];
                        std::snprintf(t, sizeof(t), " in%u:%.1f->%.1f(%+.1f)", k,
                                      d1, d2, d2 - d1);
                        line += t;
                    }
                    if (!line.empty())
                        std::printf("  out SP%u%c slot%u:%s\n", n, ch ? 'B' : 'A',
                                    sl, line.c_str());
                }
    }
    std::printf("TX slots with signal (input: %.0f Hz sine, -12.04 dBFS on all RX slots):\n", freq);
    for (unsigned n = 0; n < 8; ++n)
        for (unsigned ch = 0; ch < 2; ++ch)
            for (unsigned sl = 0; sl < 16; ++sl) {
                const double r1 = w1.n[n][ch][sl] ? std::sqrt(w1.sumsq[n][ch][sl] / w1.n[n][ch][sl]) : 0;
                const double r2 = pr.n[n][ch][sl] ? std::sqrt(pr.sumsq[n][ch][sl] / pr.n[n][ch][sl]) : 0;
                if (r1 < 1e-7 && r2 < 1e-7) continue;
                auto db = [](double x) { return x > 0 ? 20.0 * std::log10(x) : -999.0; };
                std::printf("  SP%u%c slot%-2u  W1 %8.2f dBFS  W2 %8.2f dBFS  delta %+7.2f dB\n",
                            n, ch ? 'B' : 'A', sl, db(r1), db(r2), db(r2) - db(r1));
            }
    if (reply_dump) {
        std::fclose(reply_dump);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || has_flag(argc, argv, "--help") || has_flag(argc, argv, "-h")) {
        usage();
        return argc < 2 ? 2 : 0;
    }
    const std::string cmd = argv[1];
#ifdef _WIN32
    if (cmd == "supervise") return x32::win::supervise(argc, argv);
    if (cmd == "dsp-server" || cmd == "dsp-serve" || cmd == "s16-server") x32::win::realtime_process();
#endif
    if (cmd == "inspect") return cmd_inspect(argc, argv);
    if (cmd == "verify") return cmd_verify(argc, argv);
    if (cmd == "extract") return cmd_extract(argc, argv);
    if (cmd == "tamper") return cmd_tamper(argc, argv);
    if (cmd == "mk-sd") return cmd_mk_sd(argc, argv);
    if (cmd == "mk-elf") return cmd_mk_elf(argc, argv);
    if (cmd == "dsp-inspect") return cmd_dsp_inspect(argc, argv);
    if (cmd == "dsp-disasm") return cmd_dsp_disasm(argc, argv);
    if (cmd == "dsp-image") return cmd_dsp_image(argc, argv);
    if (cmd == "dsp-run") return cmd_dsp_run(argc, argv);
    if (cmd == "dsp-replay") return cmd_dsp_replay(argc, argv);
    if (cmd == "dsp-server" || cmd == "dsp-serve") {
        if (has_flag(argc, argv, "--list-audio")) {
            x32::dsp::list_audio_devices();
            return 0;
        }
        x32::dsp::DspServerOptions opts;
        if (const char* p = arg_value(argc, argv, "--sock")) opts.sock_path = p;
        if (const char* p = arg_value(argc, argv, "--socket")) opts.sock_path = p;
        if (const char* p = arg_value(argc, argv, "--tone-ch")) opts.tone_ch = std::atoi(p);
        if (const char* p = arg_value(argc, argv, "--tone-freq")) opts.tone_freq = std::strtod(p, nullptr);
        if (const char* p = arg_value(argc, argv, "--tone-amp")) opts.tone_amp = std::strtod(p, nullptr);
        if (const char* p = arg_value(argc, argv, "--wav-out")) opts.wav_path = p;
        if (const char* p = arg_value(argc, argv, "--wav-in")) opts.wav_in_path = p;
        if (const char* p = arg_value(argc, argv, "--audio-out")) opts.audio_out = p;
        if (const char* p = arg_value(argc, argv, "--audio-out-dev")) opts.audio_out_dev = p;
        if (const char* p = arg_value(argc, argv, "--audio-in")) opts.audio_in = p;
        if (const char* p = arg_value(argc, argv, "--audio-in-dev")) opts.audio_in_dev = p;
        if (const char* p = arg_value(argc, argv, "--audio-in-ch")) {
            const int ch = std::atoi(p);
            opts.audio_in_ch = ch > 0 ? static_cast<unsigned>(ch) : 1u;
        }
        if (const char* p = arg_value(argc, argv, "--out-tap")) opts.out_tap = p;
        if (const char* p = arg_value(argc, argv, "--pcm-bridge")) opts.pcm_bridge_spec = p;
        if (const char* p = arg_value(argc, argv, "--aes50a")) opts.aes50a_listen = p;
        if (const char* p = arg_value(argc, argv, "--aes50a-listen")) opts.aes50a_listen = p;
        if (const char* p = arg_value(argc, argv, "--aes50b")) opts.aes50b_listen = p;
        if (const char* p = arg_value(argc, argv, "--aes50b-listen")) opts.aes50b_listen = p;
        if (const char* p = arg_value(argc, argv, "--aes50-control-osc")) opts.aes50_control_osc = p;
        if (const char* p = arg_value(argc, argv, "--aes50-control-channels")) {
            const int ch = std::atoi(p);
            opts.aes50_control_channels = ch > 0 ? static_cast<unsigned>(ch) : 16u;
        }
        if (has_flag(argc, argv, "--xusb")) opts.xusb = true;
        if (has_flag(argc, argv, "--no-xusb")) opts.xusb = false;
        if (const char* p = arg_value(argc, argv, "--xusb-name")) {
            opts.xusb_name = p;
            opts.xusb = true;
        }
        if (const char* p = arg_value(argc, argv, "--stats")) opts.stats_path = p;
        opts.verbose = has_flag(argc, argv, "--verbose");
        return x32::dsp::run_dsp_server(opts);
    }
    if (cmd == "s16-server" || cmd == "s16-serve") {
        x32::stagebox::S16ServerOptions opts;
        if (const char* p = arg_value(argc, argv, "--ctl")) opts.ctl_spec = p;
        if (const char* p = arg_value(argc, argv, "--control")) opts.ctl_spec = p;
        if (const char* p = arg_value(argc, argv, "--pcm")) opts.pcm_spec = p;
        if (const char* p = arg_value(argc, argv, "--pcm-bridge")) opts.pcm_spec = p;
        if (const char* p = arg_value(argc, argv, "--stats")) opts.stats_path = p;
        if (const char* p = arg_value(argc, argv, "--aes50a-connect")) opts.aes50a_connect = p;
        if (const char* p = arg_value(argc, argv, "--aes50b-connect")) opts.aes50b_connect = p;
        if (const char* p = arg_value(argc, argv, "--aes50b")) opts.aes50b_listen = p;
        if (const char* p = arg_value(argc, argv, "--aes50b-listen")) opts.aes50b_listen = p;
        if (const char* p = arg_value(argc, argv, "--fpga-bridge")) opts.fpga_bridge_path = p;
        if (const char* p = arg_value(argc, argv, "--headamp-connect")) opts.headamp_connect = p;
        if (const char* p = arg_value(argc, argv, "--mode")) opts.mode = p;
        if (const char* p = arg_value(argc, argv, "--firmware")) opts.firmware_path = p;
        if (const char* p = arg_value(argc, argv, "--tone-ch")) opts.tone_ch = std::atoi(p);
        if (const char* p = arg_value(argc, argv, "--tone-freq")) opts.tone_freq = std::strtod(p, nullptr);
        if (const char* p = arg_value(argc, argv, "--tone-amp")) opts.tone_amp = std::strtod(p, nullptr);
        opts.verbose = has_flag(argc, argv, "--verbose");
        return x32::stagebox::run_s16_server(opts);
    }
    if (cmd == "dsp-bench") {
        if (argc < 3) { usage(); return 2; }
        double secs = 2.0;
        if (const char* p = arg_value(argc, argv, "--seconds")) secs = std::strtod(p, nullptr);
        return x32::dsp::run_dsp_bench(argv[2], secs, has_flag(argc, argv, "--verbose"));
    }
    if (cmd == "run") return cmd_run(argc, argv);
    usage();
    return 2;
}
