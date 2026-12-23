#!/usr/bin/env python3
"""Build tools/tui/tui_preview.c against the real text UI sources, run it, and turn its PPM files into PNGs (scaled up, nearest neighbour).

    python3 tools/tui/preview.py [outdir] [scale]       default: out/tui_preview, 3

Standard library only, and gcc. Writes one PNG per screen and sheet.png with all of them.
"""
import os
import struct
import subprocess
import sys
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CORE = os.path.join(ROOT, "PurrOS", "components", "coreos")


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def png_bytes(w, h, rgb):
    def chunk(tag, body):
        c = struct.pack(">I", len(body)) + tag + body
        return c + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def scale(w, h, rgb, k):
    out = bytearray()
    for y in range(h):
        row = bytearray()
        for x in range(w):
            row += rgb[(y * w + x) * 3:(y * w + x) * 3 + 3] * k
        out += bytes(row) * k
    return w * k, h * k, bytes(out)


def main(argv):
    outdir = os.path.abspath(argv[0]) if argv else os.path.join(ROOT, "out", "tui_preview")
    k = int(argv[1]) if len(argv) > 1 else 3
    os.makedirs(outdir, exist_ok=True)
    exe = os.path.join(outdir, "tui_preview")
    cmd = ["gcc", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-I", os.path.join(CORE, "include"),
           os.path.join(ROOT, "tools", "tui", "tui_preview.c"), os.path.join(CORE, "src", "purr_tui.c"),
           os.path.join(CORE, "src", "purr_tui_font.c"), os.path.join(CORE, "src", "purr_tui_render.c"), os.path.join(CORE, "src", "purr_tui_ui.c"), os.path.join(CORE, "src", "purr_bk.c"), os.path.join(CORE, "src", "purr_finish.c"), "-o", exe]
    subprocess.run(cmd, check=True)
    subprocess.run([exe, outdir], check=True)
    names = sorted(f[:-4] for f in os.listdir(outdir) if f.endswith(".ppm"))
    shots = []
    for n in names:
        w, h, rgb = read_ppm(os.path.join(outdir, n + ".ppm"))
        w, h, rgb = scale(w, h, rgb, k)
        with open(os.path.join(outdir, n + ".png"), "wb") as fh:
            fh.write(png_bytes(w, h, rgb))
        os.remove(os.path.join(outdir, n + ".ppm"))
        shots.append((n, w, h, rgb))
        print("wrote", os.path.join(outdir, n + ".png"))
    # the sheets: the T-Deck screens in a grid (2 across), the Waveshare ones beside them; sheet.png is the first mock-ups, sheet-v2.png the loader/KittenOS split
    for sheet, keep in (("sheet.png", lambda n: "-v2-" not in n and "-bk-" not in n), ("sheet-v2.png", lambda n: "-v2-" in n),
                        ("sheet-bk.png", lambda n: "-bk-" in n)):
        part = [s for s in shots if keep(s[0])]
        tdeck = [s for s in part if s[0].startswith("tdeck")]
        others = [s for s in part if not s[0].startswith("tdeck")]
        if not tdeck:
            continue
        gap = 12 * k // 3
        cols = 2
        cw = max(s[1] for s in tdeck)
        ch = max(s[2] for s in tdeck)
        rows = (len(tdeck) + cols - 1) // cols
        ow = max((s[1] for s in others), default=0)
        W = cols * cw + (cols + 1) * gap + (ow + gap if others else 0)
        oh = sum(s[2] + gap for s in others) + gap
        H = max(rows * ch + (rows + 1) * gap, oh)
        canvas = bytearray(b"\x20\x20\x20" * (W * H))

        def blit(s, x0, y0):
            _, w, h, rgb = s
            for y in range(h):
                canvas[((y0 + y) * W + x0) * 3:((y0 + y) * W + x0 + w) * 3] = rgb[y * w * 3:(y + 1) * w * 3]
        for i, s in enumerate(tdeck):
            blit(s, gap + (i % cols) * (cw + gap), gap + (i // cols) * (ch + gap))
        oy = gap
        for s in others:
            blit(s, cols * cw + (cols + 1) * gap, oy)
            oy += s[2] + gap
        with open(os.path.join(outdir, sheet), "wb") as fh:
            fh.write(png_bytes(W, H, bytes(canvas)))
        print("wrote", os.path.join(outdir, sheet))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
