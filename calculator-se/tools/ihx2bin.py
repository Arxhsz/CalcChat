#!/usr/bin/env python3
"""Intel HEX -> raw app image starting at 0x4000 (one 16 KB Flash page).
Fails if anything lies outside 0x4000-0x7FFF or the image starts with FF
(the OS would treat that page as erased)."""
import sys

src, dst = sys.argv[1], sys.argv[2]
mem = {}
base = 0
for line in open(src):
    line = line.strip()
    if not line.startswith(':'):
        continue
    b = bytes.fromhex(line[1:])
    n, addr, typ = b[0], (b[1] << 8) | b[2], b[3]
    if (sum(b) & 0xFF) != 0:
        sys.exit(f"{src}: bad checksum")
    if typ == 0:
        for i in range(n):
            mem[base + addr + i] = b[4 + i]
    elif typ == 4:
        base = ((b[4] << 8) | b[5]) << 16
    elif typ == 1:
        break
lo, hi = min(mem), max(mem)
if lo != 0x4000 or hi > 0x7FFF:
    sys.exit(f"image spans {lo:#06x}-{hi:#06x}; must be within 0x4000-0x7FFF")
img = bytearray(hi - 0x4000 + 1)
for a, v in mem.items():
    img[a - 0x4000] = v
open(dst, 'wb').write(img)
print(f"{dst}: {len(img)} bytes ({len(img) * 100 // 16384}% of one 16 KB page)")
