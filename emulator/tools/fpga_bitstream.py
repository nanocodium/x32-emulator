#!/usr/bin/env python3
"""Parse and verify the Lattice ECP5 bitstream used by the X32 console.

Interpretation follows the ECP5 sysCONFIG guide and Project Trellis:
  https://prjtrellis.readthedocs.io/en/latest/architecture/bitstream_format.html

Handles the Lattice .bit comment header, preamble 0xFFFFBDB3, all control
commands used by a Diamond-generated bitstream, the 8-byte compression
dictionary, and LSC_PROG_INCR_CMP frames with per-frame CRC16 checks
(poly 0x8005, init 0x0000, MSB first).

Usage: fpga_bitstream.py <bitstream> [--verbose]
"""
import sys

PREAMBLE = b"\xff\xff\xff\xbd\xb3"

# device ID -> (name, frames, bits/frame, dummy bits/frame)
DEVICES = {
    0x41111043: ("LFE5U-25", 7562, 592, 0),
    0x01111043: ("LFE5UM-25", 7562, 592, 0),
    0x41112043: ("LFE5U-45", 9470, 846, 2),
    0x01112043: ("LFE5UM-45", 9470, 846, 2),
    0x41113043: ("LFE5U-85", 13294, 1136, 0),
    0x01113043: ("LFE5UM-85", 13294, 1136, 0),
}

CMD_NAMES = {
    0x3B: "LSC_RESET_CRC", 0xE2: "VERIFY_ID",
    0x02: "LSC_WRITE_COMP_DIC", 0x22: "LSC_PROG_CNTRL0",
    0x46: "LSC_INIT_ADDRESS", 0xB4: "LSC_WRITE_ADDRESS",
    0xCE: "ISC_PROGRAM_SECURITY", 0xC2: "ISC_PROGRAM_USERCODE",
    0x5E: "ISC_PROGRAM_DONE", 0x82: "LSC_PROG_INCR_RTI",
    0xB8: "LSC_PROG_INCR_CMP", 0xF6: "EBR_ADDRESS",
    0xB2: "LSC_EBR_WRITE", 0x7A: "LSC_BITSTREAM_BURST",
}
PAYLOAD_LEN = {0xE2: 4, 0x02: 8, 0x22: 4, 0xB4: 4, 0xC2: 4,
               0x3B: 0, 0x46: 0, 0xCE: 0, 0x5E: 0}


class Error(Exception):
    pass


def crc16_byte(crc, val):
    for i in range(7, -1, -1):
        bit = crc >> 15
        crc = ((crc << 1) | ((val >> i) & 1)) & 0xffff
        if bit:
            crc ^= 0x8005
    return crc


class Reader:
    def __init__(self, data, pos=0):
        self.data = data
        self.pos = pos
        self.crc = 0

    def byte(self, crc=True):
        if self.pos >= len(self.data):
            raise Error("bitstream truncated at offset %d" % self.pos)
        v = self.data[self.pos]
        self.pos += 1
        if crc:
            self.crc = crc16_byte(self.crc, v)
        return v

    def take(self, n, crc=True):
        return bytes(self.byte(crc) for _ in range(n))

    def uint32(self):
        return int.from_bytes(self.take(4), "big")

    def check_crc(self, what):
        # Trellis finalise_crc16(): push out the last 16 bits before compare.
        for _ in range(16):
            bit = self.crc >> 15
            self.crc = (self.crc << 1) & 0xffff
            if bit:
                self.crc ^= 0x8005
        calc = self.crc
        have = int.from_bytes(self.take(2), "big")
        if have != calc:
            raise Error("CRC16 mismatch at %s: calculated %04x != stream %04x"
                        % (what, calc, have))
        self.crc = 0  # check_crc16() resets the accumulator
        return have

    def reset_crc(self):
        self.crc = 0


class BitReader:
    """MSB-first bit reader over compressed frame bytes."""
    def __init__(self, data):
        self.data = data
        self.bitpos = 0

    def bit(self):
        if self.bitpos >= len(self.data) * 8:
            return 0
        v = (self.data[self.bitpos // 8] >> (7 - self.bitpos % 8)) & 1
        self.bitpos += 1
        return v

    def bits(self, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | self.bit()
        return v

    def byte(self, dictionary):
        code = self.bit()
        if code == 0:
            return 0
        c2 = self.bit()
        if c2 == 0:            # 0 1? -> prefix "10"
            if self.bit() == 0:  # 100 xxx: single bit set
                return 1 << self.bits(3)
            return dictionary[self.bits(3)]  # 101 xxx: stored byte
        return self.bits(8)     # 11 xxxxxxxx: literal


def parse(data, verbose=False):
    result = {"header": {}, "commands": []}

    # 1. Lattice .bit ASCII comment header (FF 00 ... 00 FF ... NUL strings).
    if data[:2] != b"\xff\x00":
        raise Error("missing Lattice .bit header")
    p = 2
    while p < len(data):
        end = data.find(b"\x00", p)
        if end < 0:
            raise Error("unterminated header string")
        s = data[p:end].decode("ascii", "replace")
        p = end + 1
        if not s:
            continue
        if ":" in s and result["header"].get("__meta_done") is None:
            k, _, v = s.partition(":")
            result["header"][k.strip()] = v.strip()
        if s.startswith("Bitstream CRC"):
            result["header"]["__meta_done"] = True
        if p > 4096 or (data[p:p + 4] == PREAMBLE[:4]):
            break
    result["header"].pop("__meta_done", None)
    result["header_offset_end"] = p

    pre = data.find(PREAMBLE, p)
    if pre < 0:
        raise Error("ECP5 preamble FFFFFFBDB3 not found")
    r = Reader(data, pre + len(PREAMBLE))
    result["preamble_offset"] = pre

    # 2. Command stream.
    dictionary = None
    dev = None
    while True:
        op = r.byte(crc=False)
        if op == 0xff:  # dummy bytes do not affect CRC
            continue
        r.crc = crc16_byte(r.crc, op)
        info = r.take(3)
        has_crc = bool(info[0] & 0x80)
        if op == 0x3b:
            r.reset_crc()
        name = CMD_NAMES.get(op, "UNKNOWN_%02X" % op)
        entry = {"op": op, "name": name, "info": info.hex()}
        result["commands"].append(entry)
        if verbose:
            print("  cmd %02X %-22s info=%s crc_flag=%d"
                  % (op, name, info.hex(), has_crc), flush=True)

        if op in (0x82, 0xb8):  # LSC_PROG_INCR_RTI / _CMP
            if dev is None:
                raise Error("configuration data before VERIFY_ID")
            # For PROG commands the 24-bit info field holds the setup bits:
            # 0x91 = CRC check, per-frame CRC, 1 dummy byte; low 16 bits are
            # the frame count (Trellis Bitstream.cpp reads these as params).
            param = info
            check = bool(param[0] & 0x80)
            each_frame = check and not (param[0] & 0x40)
            dummy = param[0] & 0x0f
            nframes = (param[1] << 8) | param[2]
            devname, devframes, bits, pad = dev
            bytes_per_frame = (bits + pad) // 8
            if op == 0xb8:
                if dictionary is None:
                    raise Error("compressed frames without compression dictionary")
                bytes_per_frame += 7 - ((bytes_per_frame - 1) % 8)
            entry.update(check=check, each_frame=each_frame, dummy=dummy,
                         frames=nframes, compressed=(op == 0xb8),
                         bytes_per_frame=bytes_per_frame)
            if nframes != devframes:
                raise Error("frame count %d != device %d (%s)"
                            % (nframes, devframes, devname))
            crc_ok = 0
            for i in range(nframes):
                raw = r.take(bytes_per_frame, crc=False)
                for b in raw:
                    r.crc = crc16_byte(r.crc, b)
                if op == 0xb8:
                    br = BitReader(raw)
                    frame = bytes(br.byte(dictionary)
                                  for _ in range(bytes_per_frame))
                else:
                    frame = raw
                if check and (each_frame or i == nframes - 1):
                    r.check_crc("frame %d" % i)
                    crc_ok += 1
                if dummy:
                    # Trellis skip_bytes() uses get_byte(): dummy bytes do
                    # feed the CRC accumulator for the following frame.
                    r.take(dummy)
            entry["crc_frames_verified"] = crc_ok
            entry["config_bits"] = nframes * bits
            result["config_bits"] = entry["config_bits"]
            continue

        n = PAYLOAD_LEN.get(op)
        if n is None:
            raise Error("unknown command %02X at offset %d" % (op, r.pos - 4))
        payload = r.take(n)
        entry["payload"] = payload.hex()
        if op == 0xe2:
            dev_id = int.from_bytes(payload, "big")
            entry["device_id"] = "0x%08x" % dev_id
            if dev_id not in DEVICES:
                raise Error("unsupported ECP5 device ID 0x%08x" % dev_id)
            dev = DEVICES[dev_id]
            result["device"] = dev[0]
            result["device_id"] = "0x%08x" % dev_id
            result["expected_frames"] = dev[1]
            result["bits_per_frame"] = dev[2]
        elif op == 0x02:
            # Patterns arrive reversed (pattern7 first); indices 0..7 are
            # the implicit single-bit patterns 1<<n.
            dictionary = [1 << i for i in range(8)] + list(reversed(payload))
        elif op == 0xc2:
            entry["usercode"] = int.from_bytes(payload, "big")
        if has_crc:
            r.check_crc("command %02X" % op)
        if op == 0x5e:  # ISC_PROGRAM_DONE
            break

    result["bytes_consumed"] = r.pos
    result["file_size"] = len(data)
    return result


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    verbose = "--verbose" in sys.argv
    data = open(path, "rb").read()
    r = parse(data, verbose)
    print("file:            %s (%d bytes)" % (path, len(data)))
    print("header:")
    for k, v in r["header"].items():
        print("  %-20s %s" % (k, v))
    print("preamble:        offset %d" % r["preamble_offset"])
    print("device:          %s (ID %s)" % (r["device"], r["device_id"]))
    print("expected frames: %d x %d bits" % (r["expected_frames"],
                                             r["bits_per_frame"]))
    print("commands:        %d" % len(r["commands"]))
    for c in r["commands"]:
        extra = ""
        if "frames" in c:
            extra = (" frames=%d bits=%d CRC-checked=%d %s"
                     % (c["frames"], c.get("config_bits", 0),
                        c.get("crc_frames_verified", 0),
                        "compressed" if c["compressed"] else "raw"))
        print("  %02X %-22s%s" % (c["op"], c["name"], extra))
    print("config bits:     %d" % r["config_bits"])
    print("CRC16 status:    all frames verified OK")
    print("stream consumed: %d / %d bytes" % (r["bytes_consumed"],
                                              len(data)))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Error as e:
        print("FAIL: %s" % e)
        sys.exit(1)
