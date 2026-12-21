#!/usr/bin/env python3
"""Find jump tables with no bounds check whose table sits right after the bctr.

Usage: find_inline_tables.py <plain.xex> <existing DWG3_switch_tables.toml> [DWG3_config.toml] > new_tables.toml

Shape: lis r12,hi; addi r12,r12,lo; rlwinm r0,rI,2,0,29 (addi and rlwinm in either order); lwzx r0,r12,r0; mtctr r0; bctr,
with the table at bctr+4. Neither XenonAnalyse nor find_jump_tables.py takes these (no
cmplwi to bound them): unlisted, the bctr is treated as a tail call and the first case
reached ends in "Indirect call to ..., which is not a recompiled function".
The table runs until the first case label that lies after it (the code that follows the
table); every label must be inside the function (.pdata bounds).
"""
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from find_jump_tables import Image

img = Image(sys.argv[1])
existing = {int(x, 16) for x in re.findall(r'base = 0x([0-9A-F]+)', open(sys.argv[2]).read())}
# Optional third argument: the config, whose `functions` bound code that has no .pdata.
cfg_funcs = []
if len(sys.argv) > 3:
    cfg_funcs = [(int(a, 16), int(b, 16)) for a, b in
                 re.findall(r'\{ address = 0x([0-9A-F]+), size = 0x([0-9A-F]+) \}', open(sys.argv[3]).read())]


def func_of(a):
    f = img.func_of(a)
    if f:
        return f
    for s, n in cfg_funcs:
        if s <= a < s + n:
            return (s, n)
    # Code between two .pdata entries: bound it by the gap.
    prev = [b + n for b, n in img.funcs if b + n <= a]
    nxt = [b for b, n in img.funcs if b > a]
    if prev and nxt:
        return (max(prev), min(nxt) - max(prev))
    return None
found, skipped = [], []
for lo, size in img.code_sections:
    for a in range(lo + 20, lo + size, 4):
        if img.u32(a) != 0x4E800420 or img.u32(a - 4) != 0x7C0903A6 or img.u32(a - 8) != 0x7C0C002E:
            continue
        # lis r12 / addi r12 / rlwinm r0,rI,2,0,29 in either order of the last two
        # (Dynasty Warriors: Gundam 3's compiler puts the rlwinm between the lis and the addi).
        three = [img.u32(a - 20), img.u32(a - 16), img.u32(a - 12)]
        is_rlw = lambda x: (x >> 26) == 21 and ((x >> 16) & 31) == 0 and (x & 0xFFFF) == 0x103A
        lis = three[0]
        if (lis >> 16) != 0x3D80:
            continue
        if (three[1] >> 16) == 0x398C and is_rlw(three[2]):
            addi, w = three[1], three[2]
        elif is_rlw(three[1]) and (three[2] >> 16) == 0x398C:
            w, addi = three[1], three[2]
        else:
            continue
        lo16 = addi & 0xFFFF
        table = (((lis & 0xFFFF) << 16) + (lo16 - 0x10000 if lo16 & 0x8000 else lo16)) & 0xFFFFFFFF
        if existing & {a, a - 16, a - 20, a - 24}:
            continue
        f = func_of(a)
        if not f:
            skipped.append((a, "no .pdata"))
            continue
        fs, fe = f[0], f[0] + f[1]
        if table != a + 4:
            skipped.append((a, f"table at {table:08X} is not inline"))
            continue
        labels, p, limit = [], table, fe
        while p < limit:
            v = img.u32(p)
            if not fs <= v < fe:
                break
            labels.append(v)
            limit = min([limit] + [x for x in labels if x > table])
            p += 4
        if not labels or p != min([fe] + [x for x in labels if x > table]):
            skipped.append((a, "table end doesn't meet the code after it"))
            continue
        found.append((a, (w >> 21) & 31, labels))
for a, r, labels in found:
    print(f"[[switch]]\nbase = 0x{a:08X}\nr = {r}\ndefault = 0x{labels[0]:08X}\nlabels = [")
    for x in labels:
        print(f"    0x{x:08X},")
    print("]\n")
print(f"found {len(found)} inline tables; skipped {len(skipped)}: " +
      ", ".join(f"{a:08X} ({why})" for a, why in skipped), file=sys.stderr)
