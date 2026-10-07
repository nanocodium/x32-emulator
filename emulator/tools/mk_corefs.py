#!/usr/bin/env python3
"""Build a DCP corefs image (as mounted by dcpapp 0x8011ca14) from a file tree.

On-disk layout (partition-relative sectors, 512 bytes):
  sector 0:  0x000 label string (NUL-terminated, <= 87 chars)
             0x058 u32 entry count N (1..9999)
             0x05C u32 sector count M (2..capacity)
             0x060 16 bytes zero
             0x070 16-byte MD5 of all dirent sectors, with this slot replaced
                   by MD5("DCP bootloader") during hashing
             0x080 3 directory entries
  sectors 1+: 4 directory entries per sector, zero padded
  data area:  file contents, each starting on a sector boundary, zero padded,
              encrypted with the DCP rolling cipher (XTEA 4 rounds,
              key = MD5(label + name + " - designed by Thomas Zint - "),
              seed = start sector, one key step per 8-byte block)

Directory entry (128 bytes):
  0x00 name (relative path, NUL-terminated)
  0x58 u32 start sector (partition-relative)
  0x5C u32 size in bytes
  0x60 16-byte MD5 of the first 512 bytes of the padded plaintext

Usage:
  mk_corefs.py <tree-root> <out.img> [--offset <byte>] [--label <name>]
"""
import argparse
import hashlib
import os
import struct
import sys

SECTOR = 512
DELTA = 0x9E3779B9
ROUNDS = 4
SUFFIX = b" - designed by Thomas Zint - "
DEV_MAGIC = hashlib.md5(b"DCP bootloader").digest()


def adv(k, seed):
    k[0] = (k[0] + ((seed >> 24) & 0xFF)) & 0xFFFFFFFF
    k[1] = (k[1] + ((seed >> 16) & 0xFF)) & 0xFFFFFFFF
    k[2] = (k[2] + ((seed >> 8) & 0xFF)) & 0xFFFFFFFF
    k[3] = (k[3] + (seed & 0xFF)) & 0xFFFFFFFF


def f(x):
    return ((((x << 4) & 0xFFFFFFFF) ^ (x >> 5)) + x) & 0xFFFFFFFF


def encrypt(buf, key, seed):
    out = bytearray(buf)
    k = list(struct.unpack("<4I", key))
    for off in range(0, len(out) - 7, 8):
        v0, v1 = struct.unpack_from("<2I", out, off)
        s = 0
        for _ in range(ROUNDS):
            v0 = (v0 + (f(v1) ^ ((s + k[s & 3]) & 0xFFFFFFFF))) & 0xFFFFFFFF
            s = (s + DELTA) & 0xFFFFFFFF
            v1 = (v1 + (f(v0) ^ ((s + k[(s >> 11) & 3]) & 0xFFFFFFFF))) & 0xFFFFFFFF
        struct.pack_into("<2I", out, off, v0, v1)
        adv(k, seed)
    return bytes(out)


def file_key(label, name):
    return hashlib.md5(label.encode() + name.encode() + SUFFIX).digest()


def gather_files(root):
    files = []
    for dirpath, _dirnames, filenames in os.walk(root):
        for fn in filenames:
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, root).replace("\\", "/")
            files.append((rel, full))
    files.sort()
    return files


def build(root, label):
    files = gather_files(root)
    if not files:
        raise SystemExit("no files found")
    n = len(files)
    if n > 9999:
        raise SystemExit(f"too many entries: {n}")

    dir_sectors = 1 + max(0, (n - 3 + 3) // 4)
    data_start = dir_sectors

    entries = []
    data = bytearray()
    for rel, full in files:
        blob = open(full, "rb").read()
        start = data_start + len(data) // SECTOR
        padded = (len(blob) + SECTOR - 1) // SECTOR * SECTOR
        plain = blob + b"\x00" * (padded - len(blob))
        digest = hashlib.md5(plain[:SECTOR]).digest()
        enc = encrypt(plain, file_key(label, rel), start)
        data += enc

        ent = bytearray(128)
        name = rel.encode()
        if len(name) >= 0x58:
            raise SystemExit(f"name too long: {rel}")
        ent[0:len(name)] = name
        struct.pack_into("<I", ent, 0x58, start)
        struct.pack_into("<I", ent, 0x5C, len(blob))
        ent[0x60:0x70] = digest
        entries.append(bytes(ent))

    total_sectors = data_start + len(data) // SECTOR
    if total_sectors < 2:
        total_sectors = 2

    sec0 = bytearray(SECTOR)
    lab = label.encode() + b"\x00"
    if len(lab) > 0x58:
        raise SystemExit("label too long")
    sec0[0:len(lab)] = lab
    struct.pack_into("<I", sec0, 0x58, n)
    struct.pack_into("<I", sec0, 0x5C, total_sectors)
    for i, ent in enumerate(entries[:3]):
        sec0[0x80 + i * 128:0x80 + (i + 1) * 128] = ent

    dirents = [bytes(sec0)]
    idx = 3
    while idx < n:
        s = bytearray(SECTOR)
        for i in range(4):
            if idx + i >= n:
                break
            s[i * 128:(i + 1) * 128] = entries[idx + i]
        dirents.append(bytes(s))
        idx += 4
    assert len(dirents) == dir_sectors

    h = hashlib.md5()
    for i, s in enumerate(dirents):
        if i == 0:
            s = bytearray(s)
            s[0x70:0x80] = DEV_MAGIC
            s = bytes(s)
        h.update(s)
    sec0 = bytearray(dirents[0])
    sec0[0x70:0x80] = h.digest()
    dirents[0] = bytes(sec0)

    return b"".join(dirents) + bytes(data), n, total_sectors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("out")
    ap.add_argument("--offset", type=lambda x: int(x, 0), default=0)
    ap.add_argument("--label", default="corefs")
    args = ap.parse_args()

    image, n, total = build(args.root, args.label)
    print(f"entries: {n}, sectors: {total}, bytes: {len(image)}")

    if args.offset:
        with open(args.out, "r+b") as f:
            f.seek(args.offset)
            f.write(image)
    else:
        with open(args.out, "wb") as f:
            f.write(image)
    print(f"written to {args.out} at offset {args.offset:#x}")


if __name__ == "__main__":
    main()
