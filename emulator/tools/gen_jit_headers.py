#!/usr/bin/env python3
"""Generate embedded C++ header strings for self-contained runtime JIT compilation."""
import hashlib
import pathlib
import sys


def format_c_array(name: str, data: bytes) -> str:
    lines = [f"inline constexpr unsigned char {name}[] = {{"]
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    lines.append("    0x00")
    lines.append("};")
    lines.append(f"inline constexpr std::size_t {name}_len = {len(data)}u;")
    return "\n".join(lines)


def main() -> int:
    if len(sys.argv) != 3:
        sys.stderr.write("Usage: gen_jit_headers.py <emulator_src_dir> <out_header>\n")
        return 2

    src_dir = pathlib.Path(sys.argv[1])
    out_path = pathlib.Path(sys.argv[2])

    files = [
        ("kHdrDspLdr", src_dir / "ldr" / "dsp_ldr.h"),
        ("kHdrSharcCore", src_dir / "dsp" / "sharc_core.h"),
        ("kHdrSharcOpsInl", src_dir / "dsp" / "sharc_ops_inl.h"),
    ]

    h = hashlib.sha256()
    parts = [
        "#pragma once",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace x32::dsp::embedded {",
        "",
    ]
    for sym, path in files:
        raw = path.read_bytes()
        h.update(raw)
        parts.append(format_c_array(sym, raw))
        parts.append("")

    tag_u64 = int.from_bytes(h.digest()[:8], "little")
    parts.append(f"inline constexpr std::uint64_t kEmbeddedHeadersHash = 0x{tag_u64:016x}ull;")
    parts.append("")
    parts.append("} // namespace x32::dsp::embedded")
    parts.append("")

    content = "\n".join(parts)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if not out_path.exists() or out_path.read_text(encoding="utf-8") != content:
        out_path.write_text(content, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
