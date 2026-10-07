import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
stored_img = img[96:112]
stored_dir = img[112:128]
seed = b" - designed by Thomas Zint - "
md5s = b"DCP bootloader"
print("stored img md5:", stored_img.hex())
print("stored dir md5:", stored_dir.hex())

# directory blob = header + entries + zero pad to 512 boundary
n, packsize = struct.unpack_from("<II", img, 88)
dir_size = 128 + n * 128
dir_padded = (dir_size + 511) // 512 * 512
directory = bytearray(img[:dir_padded])

# dir digests: at time of computing dir md5:
#  [96:112] = zeros, [112:128] = md5("DCP bootloader")
d1 = bytearray(directory)
d1[96:112] = b"\x00" * 16
d1[112:128] = hashlib.md5(md5s).digest()
calc_dir = hashlib.md5(bytes(d1)).digest()
print("calc  dir md5:", calc_dir.hex(), "OK" if calc_dir == stored_dir else "MISMATCH")

# now with the real dir md5 planted:
d2 = bytearray(directory)
d2[96:112] = b"\x00" * 16
d2[112:128] = calc_dir
# whole image md5 = md5(seed || image[with 96:112 zeroed]) -- using actual file
body = bytearray(img)
body[96:112] = b"\x00" * 16
calc_img = hashlib.md5(seed + bytes(body)).digest()
print("calc  img md5:", calc_img.hex(), "OK" if calc_img == stored_img else "MISMATCH")
# alternate: include dir blob end state?
d3 = bytearray(img)
d3[96:112] = b"\x00" * 16
d3[112:128] = stored_dir
calc_img2 = hashlib.md5(seed + bytes(d3)).digest()
print("calc2 img md5:", calc_img2.hex(), "OK" if calc_img2 == stored_img else "MISMATCH")
