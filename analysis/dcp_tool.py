#!/usr/bin/env python3
"""DCP container tool for Behringer/Music Tribe X32/M32 .update firmware images.

Format (all little-endian):
  header 128 bytes:
    0..88   revision string (NUL padded)
    88      u32 number of members
    92      u32 total image size in 512-byte blocks
    96..112 md5(" - designed by Thomas Zint - " || image, bytes 96..112 zeroed)
    112..128 md5(directory padded to 512) with dir[96:112]=0 and
             dir[112:128]=md5("DCP bootloader") at hash time
  entry 128 bytes each:
    0..88   member path (NUL padded)
    88      u32 start block (x 512 = offset)
    92      u32 plaintext size
    96..112 md5(first 512 plaintext bytes, zero padded)
    112..128 md5(whole plaintext)
  payload: encrypted members, each padded to 512 bytes, at block*512

Cipher (per member):
  key = md5(rev_string || member_path || " - designed by Thomas Zint - ") -> k[0..3] LE
  rolling XTEA: 4 rounds, delta 0x9E3779B9, sum starts at 4*delta and walks to 0
  after each 64-bit word pair the key evolves:
     k[i] += byte_i(start_block)   (byte 0 = MSB ... byte 3 = LSB)
  encryption is applied over the 512-byte aligned span (zero padding included)
"""
import argparse
import hashlib
import struct
import sys
import os

MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "
MD5S = b"DCP bootloader"
DELTA = 0x9E3779B9
ROUNDS = 4


def u32(x):
    return x & MASK


def xtea_dec(v0, v1, k, total0):
    total = total0
    for _ in range(ROUNDS):
        v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
        total = u32(total - DELTA)
        v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
    return v0, v1


def xtea_enc(v0, v1, k):
    total = 0
    for _ in range(ROUNDS):
        v0 = u32(v0 + ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
        total = u32(total + DELTA)
        v1 = u32(v1 + ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
    return v0, v1


def advance(k, step):
    k[0] = u32(k[0] + ((step >> 24) & 0xFF))
    k[1] = u32(k[1] + ((step >> 16) & 0xFF))
    k[2] = u32(k[2] + ((step >> 8) & 0xFF))
    k[3] = u32(k[3] + (step & 0xFF))


def crypt_span(buf, key16, block, decrypt=True):
    """buf length must be a multiple of 8 (512-byte span)."""
    key = list(struct.unpack("<IIII", key16))
    out = bytearray(buf)
    wc = len(buf) // 4
    for i in range(0, wc, 2):
        y, z = struct.unpack_from("<II", out, i * 4)
        if decrypt:
            y, z = xtea_dec(y, z, key, u32(DELTA * ROUNDS))
        else:
            y, z = xtea_enc(y, z, key)
        struct.pack_into("<II", out, i * 4, y, z)
        advance(key, block)
    return bytes(out)


def key_for(rev, name):
    return hashlib.md5(rev + name + SEED).digest()


class Dcp:
    def __init__(self, blob):
        self.blob = bytearray(blob)
        self.rev = bytes(self.blob[0:88]).split(b"\x00")[0]
        self.nfiles, self.packsize = struct.unpack_from("<II", self.blob, 88)
        self.members = []
        for i in range(self.nfiles):
            off = 128 + i * 128
            name = bytes(self.blob[off:off + 88]).split(b"\x00")[0].decode("ascii", "replace")
            block, size = struct.unpack_from("<II", self.blob, off + 88)
            md5a, md5b = bytes(self.blob[off + 96:off + 112]), bytes(self.blob[off + 112:off + 128])
            self.members.append({"index": i, "entry_off": off, "name": name, "block": block, "size": size, "md5a": md5a, "md5b": md5b})

    def decrypt_member(self, m):
        span = (m["size"] + 511) & ~511
        ct = bytes(self.blob[m["block"] * 512: m["block"] * 512 + span])
        return crypt_span(ct, key_for(self.rev, m["name"].encode()), m["block"], decrypt=True)[:m["size"]]

    def extract(self, outdir, quiet=False):
        ok = 0
        for m in self.members:
            pt = self.decrypt_member(m)
            good = hashlib.md5(pt).digest() == m["md5b"] and hashlib.md5(pt[:512].ljust(512, b"\x00")).digest() == m["md5a"]
            ok += good
            if not quiet:
                print(f"[{m['index']:3d}] {'OK ' if good else 'BAD'} blk={m['block']:6d} size={m['size']:9d} {m['name']}")
            if outdir:
                dst = os.path.join(outdir, m["name"].replace("/", os.sep))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, "wb") as f:
                    f.write(pt)
        print(f"verified {ok}/{len(self.members)}")
        return ok

    def set_member(self, name, plaintext):
        """Replace a member's plaintext; size must equal the original."""
        for m in self.members:
            if m["name"] == name:
                if len(plaintext) != m["size"]:
                    raise ValueError(f"size change not supported ({len(plaintext)} != {m['size']})")
                span = (len(plaintext) + 511) & ~511
                padded = plaintext + b"\x00" * (span - len(plaintext))
                ct = crypt_span(padded, key_for(self.rev, name.encode()), m["block"], decrypt=False)
                self.blob[m["block"] * 512: m["block"] * 512 + span] = ct
                m["md5a"] = hashlib.md5(plaintext[:512].ljust(512, b"\x00")).digest()
                m["md5b"] = hashlib.md5(plaintext).digest()
                struct.pack_into("<16s", self.blob, m["entry_off"] + 96, m["md5a"])
                struct.pack_into("<16s", self.blob, m["entry_off"] + 112, m["md5b"])
                return m
        raise KeyError(name)

    def reseal(self):
        """Recompute the two header digests."""
        n = self.nfiles
        dir_size = 128 + n * 128
        dir_padded = (dir_size + 511) // 512 * 512
        d = bytearray(self.blob[:dir_padded])
        d[96:112] = b"\x00" * 16
        d[112:128] = hashlib.md5(MD5S).digest()
        dir_md5 = hashlib.md5(bytes(d)).digest()
        self.blob[112:128] = dir_md5
        b = bytearray(self.blob)
        b[96:112] = b"\x00" * 16
        self.blob[96:112] = hashlib.md5(SEED + bytes(b)).digest()

    def save(self, path):
        with open(path, "wb") as f:
            f.write(self.blob)


def main():
    ap = argparse.ArgumentParser(description="DCP .update tool")
    sub = ap.add_subparsers(dest="cmd", required=True)
    e = sub.add_parser("extract")
    e.add_argument("image")
    e.add_argument("outdir")
    v = sub.add_parser("verify")
    v.add_argument("image")
    d = sub.add_parser("dump")
    d.add_argument("image")
    t = sub.add_parser("tamper")
    t.add_argument("image")
    t.add_argument("member")
    t.add_argument("old")
    t.add_argument("new")
    t.add_argument("out")
    args = ap.parse_args()

    if args.cmd == "extract":
        Dcp(open(args.image, "rb").read()).extract(args.outdir)
    elif args.cmd == "verify":
        Dcp(open(args.image, "rb").read()).extract(None, quiet=True)
    elif args.cmd == "dump":
        dc = Dcp(open(args.image, "rb").read())
        print(f"rev={dc.rev!r} nfiles={dc.nfiles} packsize={dc.packsize}")
        for m in dc.members:
            print(f"{m['index']:3d} blk={m['block']:6d} size={m['size']:9d} md5a={m['md5a'].hex()} md5b={m['md5b'].hex()} {m['name']}")
    elif args.cmd == "tamper":
        dc = Dcp(open(args.image, "rb").read())
        pt = dc.decrypt_member(next(m for m in dc.members if m["name"] == args.member))
        if pt.count(args.old.encode()) == 0:
            print("old string not found"); sys.exit(1)
        pt2 = pt.replace(args.old.encode(), args.new.encode())
        dc.set_member(args.member, pt2)
        dc.reseal()
        dc.save(args.out)
        # verify what we wrote
        print(f"wrote {args.out}")
        Dcp(open(args.out, "rb").read()).extract(None, quiet=True)


if __name__ == "__main__":
    main()
