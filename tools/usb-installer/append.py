# SPDX-License-Identifier: AGPL-3.0-or-later
# append.py <program.elf> <package.zip> <size> <sha256> <out>: the offline installer's file.
# elfldr reads the program only up to its last section, so the package must start right there.
import hashlib, os, struct, sys

elf_path, zip_path, size, sha256, out = sys.argv[1:]
elf, package = open(elf_path, "rb").read(), open(zip_path, "rb").read()
if len(package) != int(size) or hashlib.sha256(package).hexdigest() != sha256:
    sys.exit(f"{zip_path} is not the published package (size {size}, sha256 {sha256})")
if sha256.encode() not in elf:
    sys.exit(f"{elf_path} was built for another package: make clean first")

SHT_NOBITS = 8
table, = struct.unpack_from("<Q", elf, 40)
count, = struct.unpack_from("<H", elf, 60)
end = table + 64 * count
for i in range(count):
    kind, = struct.unpack_from("<I", elf, table + 64 * i + 4)
    offset, length = struct.unpack_from("<QQ", elf, table + 64 * i + 24)
    if kind != SHT_NOBITS:
        end = max(end, offset + length)
if end != len(elf):
    sys.exit(f"{elf_path} has {len(elf)} bytes, elfldr reads {end}")

with open(out + ".tmp", "wb") as f:
    f.write(elf + package)
os.replace(out + ".tmp", out)
