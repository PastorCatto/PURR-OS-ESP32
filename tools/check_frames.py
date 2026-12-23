#!/usr/bin/env python3
"""check_frames.py: how much stack each function of a kernel build takes on entry.

    python3 tools/check_frames.py <build dir or purros.elf> [--over 1024] [--top 25] [--name REGEX]

Reads the ELF itself: a windowed Xtensa function starts with `entry a1, N`, and N is its frame. No toolchain is needed and no function is missed (objdump prints the
functions of some builds as raw words, so a list made from its output can be short without saying so).

Why: the UI task has 12 KB of stack and LVGL draws on it recursively. A big buffer in a frame on such a path is not seen by the stack's high-water mark while it is left
untouched, and a write below the stack lands in the next heap block (plan7.md, "the lv_indev_t corruption"; purr_jpeg_info.c). A big frame is not a bug by itself: look at
which task calls the function."""
import argparse
import os
import re
import struct
import sys

SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
STT_FUNC = 2


def elf_functions(blob):
    """[(name, code bytes)] of every function symbol in an ELF32 little-endian image. Raises ValueError on anything else or a truncated file."""
    if len(blob) < 52 or blob[:4] != b"\x7fELF" or blob[4] != 1 or blob[5] != 1:
        raise ValueError("not a 32-bit little-endian ELF")
    shoff, = struct.unpack_from("<I", blob, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", blob, 0x2E)
    if shentsize < 40 or shoff + shentsize * shnum > len(blob):
        raise ValueError("bad section header table")
    sections = [struct.unpack_from("<IIIIIIIIII", blob, shoff + i * shentsize) for i in range(shnum)]
    out = []
    for _n, stype, _f, _a, offset, size, link, _i, _al, entsize in sections:
        if stype != SHT_SYMTAB or entsize < 16 or offset + size > len(blob) or link >= shnum:
            continue
        strtab = blob[sections[link][4]:sections[link][4] + sections[link][5]]
        for pos in range(offset, offset + size - 15, entsize):
            st_name, value, st_size, info, _other, shndx = struct.unpack_from("<IIIBBH", blob, pos)
            if info & 0xF != STT_FUNC or st_size < 3 or shndx >= shnum:
                continue
            _nm, ttype, flags, addr, toff, tsize = sections[shndx][:6]
            if ttype != SHT_PROGBITS or flags & (SHF_ALLOC | SHF_EXECINSTR) != (SHF_ALLOC | SHF_EXECINSTR):
                continue
            if value < addr or value + st_size > addr + tsize or toff + tsize > len(blob):
                continue
            end = strtab.find(b"\x00", st_name)
            name = strtab[st_name:end if end >= 0 else len(strtab)].decode("utf-8", "replace")
            start = toff + (value - addr)
            out.append((name, blob[start:start + st_size]))
    return out


def frame_of(code):
    """Bytes `entry a1, N` takes at the start of a function, or 0 for one that does not begin with it (a leaf written in assembly). A buffer too big for `entry`
    or of a size known only at run time is taken later (movsp) and is not counted."""
    if len(code) < 3 or code[0] != 0x36 or code[1] & 0x0F != 1:
        return 0
    return ((code[2] << 4) | (code[1] >> 4)) * 8


def frames(blob):
    """[(bytes, name)] biggest first."""
    return sorted(((frame_of(code), name) for name, code in elf_functions(blob)), key=lambda f: (-f[0], f[1]))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("target")
    ap.add_argument("--over", type=int, default=0, help="list every function with a frame bigger than this")
    ap.add_argument("--top", type=int, default=25, help="how many of the biggest to list (when --over and --name are not given)")
    ap.add_argument("--name", help="list the functions matching this regular expression")
    a = ap.parse_args(argv)
    elf = os.path.join(a.target, "purros.elf") if os.path.isdir(a.target) else a.target
    try:
        with open(elf, "rb") as f:
            found = frames(f.read())
    except (OSError, ValueError) as e:
        print("cannot read %s: %s" % (elf, e), file=sys.stderr)
        return 2
    if not found:
        print("%s has no functions (stripped?)" % elf, file=sys.stderr)
        return 2
    if a.name:
        picked = [f for f in found if re.search(a.name, f[1])]
    elif a.over:
        picked = [f for f in found if f[0] > a.over]
    else:
        picked = found[: a.top]
    print("%s: %d functions" % (elf, len(found)))
    for size, name in picked:
        print("  %6d  %s" % (size, name))
    return 0


if __name__ == "__main__":
    sys.exit(main())
