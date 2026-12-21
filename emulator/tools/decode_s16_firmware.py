#!/usr/bin/env python3
"""Extract and decode the S16 MCU application payload from a firmware updater.

The updater payload is obfuscated with a repeating 160-byte XOR key.  The key
phase restarts at the beginning of every 0x800-byte payload block.  This tool
only transforms user-supplied firmware files; it does not contain or install a
firmware image.
"""
import argparse
import hashlib
import io
import pathlib
import struct
import sys
import zipfile

KEY = bytes.fromhex(
    "53188d2b04eb41208b4924f3192496e5"
    "5f315ecb055a9558cee4a8f7297cbee9"
    "6cb718ccb6d335409d4368f54ad54f63"
    "36af10ad06832d2690cf669358957ec5"
    "792f156b55613892a0dea4f2f8a4b2df"
    "6132d94ed503750ca0d529553c8edabf"
    "42b71b0eb69b413c9b4d6354f914e6bf"
    "54ad5486e34a817a90c8e292c97c86c9"
    "6539570cd7328156a556f3396afd0adf"
    "6f3adb6d06f36d348d50e7509afd52b5"
)

# First bytes of the encoded application payload in all observed updaters.
ENCODED_MAGIC = bytes.fromhex(
    "53588d0be5cb41288b4924f3192496e5"
    "5f315ecb055a9558cee4a8f77a4d88c9"
)
PLAIN_VECTOR_MAGIC = bytes.fromhex("00400020e1200008")
SENTINEL = b"No S16 found"
PAYLOAD_LENGTHS = (0x4000, 0x3800)
APPLICATION_OFFSET = 0x2000
VECTOR_SHIM_SIZE = 0x100

KNOWN_HASHES = {
    "6f6559438f99a6ecd70db94f5e186d08688744b43b11c7d3b4aec2d9fe6cdf03": "S16 MCU firmware 2.5",
    "d370dfe77be23ffee9492b2b86e33ef8500c5fa3c64b4c07fc6650d2cd94784f": "S16 MCU firmware 3.0",
    "93b643ac0107c3a2201139081ed533bc837e7620369651224039195451cee51a": "S16 MCU firmware 3.1",
}


def decode_payload(encoded):
    return bytes(b ^ KEY[(i % 0x800) % len(KEY)] for i, b in enumerate(encoded))


def looks_like_updater_exe(blob):
    return blob[:2] == b"MZ"


def infer_payload_length(blob, offset):
    """Infer the payload length from the updater resource boundary.

    In the observed updater executables the versioned payload is followed very
    closely by the ASCII resource string "No S16 found".  FW2.5/3.0 use a
    0x3800-byte application payload; FW3.1 uses 0x4000 bytes.
    """
    candidates = []
    for length in PAYLOAD_LENGTHS:
        end = offset + length
        window = blob[end:end + 0x20]
        rel = window.find(SENTINEL)
        if rel >= 0:
            candidates.append((rel, length))
    if candidates:
        candidates.sort()
        return candidates[0][1]

    # Fallback for repacked executables where the resource boundary moved:
    # choose the size whose decoded tail looks like flash padding rather than
    # decoded executable data.  Correct candidates have a substantial zero run
    # at the end; incorrect ones decode adjacent executable bytes as noise.
    scored = []
    for length in PAYLOAD_LENGTHS:
        raw = blob[offset:offset + length]
        if len(raw) != length:
            continue
        plain = decode_payload(raw)
        tail = plain[-0x100:]
        zero_run = 0
        for b in reversed(plain):
            if b:
                break
            zero_run += 1
        scored.append((zero_run, tail.count(0), length))
    if scored:
        scored.sort(reverse=True)
        return scored[0][2]
    raise ValueError("could not determine updater payload length")


def extract_encoded_payload(blob, source_name):
    """Return (encoded_payload, description)."""
    pos = blob.find(ENCODED_MAGIC)
    if pos == 0:
        length = len(blob)
        if length not in PAYLOAD_LENGTHS:
            raise ValueError(
                "raw encoded payload length is %#x; expected %#x or %#x" %
                (length, PAYLOAD_LENGTHS[0], PAYLOAD_LENGTHS[1]))
        return blob, "raw encoded payload (%#x bytes)" % length
    if pos >= 0:
        length = infer_payload_length(blob, pos)
        end = pos + length
        if end > len(blob):
            raise ValueError("payload extends beyond end of input")
        return blob[pos:end], "updater payload at %#x, length %#x" % (pos, length)
    if blob.startswith(PLAIN_VECTOR_MAGIC) and len(blob) in PAYLOAD_LENGTHS:
        return None, "already-decoded payload (%#x bytes)" % len(blob)
    raise ValueError("no S16 MCU payload found in " + source_name)


def read_input(path):
    data = path.read_bytes()
    if zipfile.is_zipfile(io.BytesIO(data)):
        with zipfile.ZipFile(io.BytesIO(data)) as zf:
            names = []
            for name in zf.namelist():
                base = pathlib.PurePosixPath(name).name
                if not base.lower().endswith(".exe"):
                    continue
                if base.startswith("._") or name.startswith("__MACOSX/"):
                    continue
                names.append(name)
            errors = []
            for name in names:
                blob = zf.read(name)
                try:
                    return extract_encoded_payload(blob, name + " inside " + str(path))
                except ValueError as exc:
                    errors.append("%s: %s" % (name, exc))
            raise ValueError("no usable updater executable in zip" +
                             (" (" + "; ".join(errors) + ")" if errors else ""))
    return extract_encoded_payload(data, str(path))


def validate_plaintext(plain):
    problems = []
    if len(plain) < 8:
        problems.append("payload is too small for a Cortex-M vector table")
        return problems
    sp, reset = struct.unpack_from("<II", plain, 0)
    if sp != 0x20004000:
        problems.append("unexpected initial SP %#010x (expected 0x20004000)" % sp)
    if reset != 0x080020E1:
        problems.append("unexpected reset vector %#010x (expected 0x080020e1)" % reset)
    if b"S16 " not in plain[:0x80]:
        problems.append("missing S16 identification string in vector-table area")
    return problems


def write_flash_image(plain, output, flash_size):
    if flash_size < APPLICATION_OFFSET + len(plain):
        raise ValueError("flash size %#x too small for application at %#x" %
                         (flash_size, APPLICATION_OFFSET))
    image = bytearray(b"\xff" * flash_size)
    image[APPLICATION_OFFSET:APPLICATION_OFFSET + len(plain)] = plain
    # The real factory boot occupation at 0x0000..0x1fff is not present in the
    # updater payload.  The QEMU S16 machine therefore uses this vector-table
    # shim only as a reset entry point; execution immediately jumps into the
    # genuine application image at flash offset 0x2000.
    image[:VECTOR_SHIM_SIZE] = plain[:VECTOR_SHIM_SIZE]
    output.write_bytes(bytes(image))
    return hashlib.sha256(bytes(image)).hexdigest()


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input", type=pathlib.Path,
                    help="firmware zip, updater exe, or raw encoded payload")
    ap.add_argument("-o", "--output", type=pathlib.Path,
                    help="write decoded MCU application payload here")
    ap.add_argument("--flash-image", type=pathlib.Path,
                    help="write a QEMU-bootable flash image here")
    ap.add_argument("--flash-size", type=lambda s: int(s, 0), default=0x20000,
                    help="flash image size in bytes (default: 0x20000)")
    ap.add_argument("--force", action="store_true",
                    help="write output even if vector-table validation warns")
    args = ap.parse_args(argv)

    try:
        encoded, origin = read_input(args.input)
        plain = args.input.read_bytes() if encoded is None else decode_payload(encoded)
    except (OSError, ValueError, zipfile.BadZipFile) as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 2

    problems = validate_plaintext(plain)
    sha = hashlib.sha256(plain).hexdigest()
    label = KNOWN_HASHES.get(sha, "unrecognized payload revision")
    print("source: %s" % origin)
    print("payload bytes: %#x" % len(plain))
    print("payload sha256: %s" % sha)
    print("identity: %s" % label)
    sp, reset = struct.unpack_from("<II", plain, 0)
    print("vector table: sp=%#010x reset=%#010x" % (sp, reset))
    if problems:
        for problem in problems:
            print("warning: " + problem, file=sys.stderr)
        if not args.force:
            print("not writing output; use --force if this input is intentional", file=sys.stderr)
            return 1

    if args.output:
        args.output.write_bytes(plain)
        print("wrote decoded payload: %s" % args.output)
    if args.flash_image:
        flash_sha = write_flash_image(plain, args.flash_image, args.flash_size)
        print("wrote QEMU flash image: %s" % args.flash_image)
        print("flash sha256: %s" % flash_sha)
    if not args.output and not args.flash_image:
        print("no output requested; use -o and/or --flash-image")
    return 0


if __name__ == "__main__":
    sys.exit(main())
