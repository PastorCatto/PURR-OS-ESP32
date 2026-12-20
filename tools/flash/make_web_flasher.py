#!/usr/bin/env python3
"""make_web_flasher: turn one board's signed release folder into a folder a browser can flash from.

    python3 tools/flash/make_web_flasher.py ~/PURR-OS-1.2-signed/tdeck_plus --out ~/PURR-OS-1.2-web/tdeck_plus

The result holds:
    manifest.json   the ESP Web Tools manifest (builds -> chipFamily + parts, each part a file and its flash offset)
    *.bin           the slot images, already cut with their signature trailers (the same bytes purr_flash.py writes)
    index.html      a page with the ESP Web Tools install button
    OFFSETS.txt     file/offset table, for any other web flasher that asks for them by hand (Espressif's ESP Tool, esptool-js)
    SHA256SUMS.txt  size and sha256 of every file here

Same rules as purr_flash.py: only the boot package, KittenOS, kernel and loader slots are written; the manifest has no erase
step (no "new_install_prompt_erase"), so purrcfg, nvs, root and drivers stay as the device has them. The files are checked
against the release's recovery.manifest first. Nothing is uploaded: to try it, serve the folder on this computer:

    cd <out> && python3 -m http.server 8000      then open http://localhost:8000 in Chrome or Edge (Web Serial is needed)

The page loads the install button script from unpkg.com (esp-web-tools, pinned below). To keep a page fully self-contained,
host that script next to index.html and change SCRIPT_URL.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import purr_flash as pf  # noqa: E402

SCRIPT_URL = "https://unpkg.com/esp-web-tools@10.5.2/dist/web/install-button.js?module"
CHIP_FAMILY = {"esp32s3": "ESP32-S3"}

PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>PURR OS {release} for {board}</title>
<script type="module" src="{script}"></script>
<style>
  body {{ font-family: system-ui, sans-serif; max-width: 40rem; margin: 3rem auto; padding: 0 1rem; line-height: 1.5; }}
  code {{ background: #eee; padding: 0 .25rem; border-radius: 3px; }}
  table {{ border-collapse: collapse; }} td, th {{ padding: .2rem .8rem; text-align: left; }}
</style>
</head>
<body>
<h1>PURR OS {release}</h1>
<p>Board: <b>{board}</b>. Plug it in over USB, press the button, pick its port.</p>
<esp-web-install-button manifest="manifest.json"></esp-web-install-button>
<h2>What it writes</h2>
<table>
<tr><th>Slot</th><th>Offset</th><th>Size</th></tr>
{rows}
</table>
<p>It does not erase the chip and does not touch the bootloader, the partition table, the device's settings and trust block,
or its files and apps. Use Chrome or Edge (the browser needs Web Serial). If the board will not connect, hold BOOT while plugging it in.</p>
<p>Signed with the PURR OS boot key. A device in a hardened mode checks the signature itself and refuses anything else.</p>
</body>
</html>
"""


def main():
    ap = argparse.ArgumentParser(description="Make a browser-flashable folder from a signed board release.")
    ap.add_argument("folder", help="a board's folder in a signed release (the one holding JumpingJaguar1)")
    ap.add_argument("--out", required=True, help="the folder to make (it is created; it must be empty or new)")
    ap.add_argument("--only", help="comma list of: " + ",".join(pf.ORDER))
    a = ap.parse_args()

    out = os.path.abspath(os.path.expanduser(a.out))
    if os.path.exists(out) and os.listdir(out):
        pf.die("%s is not empty. Give a new or empty folder." % out)
    os.makedirs(out, exist_ok=True)

    work = tempfile.mkdtemp(prefix="purrweb-")
    try:
        release, board, chip, jobs = pf.prepare(a.folder, a.only, work)
        if chip not in CHIP_FAMILY:
            pf.die("no ESP Web Tools chip family known for %s" % chip)
        parts, rows, offs, sums = [], [], [], []
        for slot, off, img, size, _ver in jobs:
            name = "%s_%s.bin" % (slot, board)
            dst = os.path.join(out, name)
            shutil.copyfile(img, dst)
            parts.append({"path": name, "offset": off})
            rows.append("<tr><td>%s</td><td><code>0x%X</code></td><td>%d bytes</td></tr>" % (slot, off, size))
            offs.append("0x%06x  %-24s %9d bytes" % (off, name, size))
            sums.append("%s  %9d  %s" % (hashlib.sha256(open(dst, "rb").read()).hexdigest(), size, name))

        manifest = {
            "name": "PURR OS %s (%s)" % (release.split("+")[0], board),
            "version": release.split("+")[0],
            "builds": [{"chipFamily": CHIP_FAMILY[chip], "parts": parts}],
        }
        with open(os.path.join(out, "manifest.json"), "w") as f:
            json.dump(manifest, f, indent=2)
            f.write("\n")
        with open(os.path.join(out, "index.html"), "w") as f:
            f.write(PAGE.format(release=release.split("+")[0], board=board, script=SCRIPT_URL, rows="\n".join(rows)))
        with open(os.path.join(out, "OFFSETS.txt"), "w") as f:
            f.write("PURR OS %s, board %s, chip %s\n" % (release, board, chip))
            f.write("Flash each file at its offset (hex). No erase. Do not write anything else.\n\n")
            f.write("\n".join(offs) + "\n")
        with open(os.path.join(out, "SHA256SUMS.txt"), "w") as f:
            f.write("\n".join(sums) + "\n")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print("\nwrote %s (manifest.json, index.html, OFFSETS.txt, SHA256SUMS.txt, %d slot files)" % (out, len(parts)))
    print("try it here:  cd %s && python3 -m http.server 8000   then open http://localhost:8000 in Chrome or Edge" % out)


if __name__ == "__main__":
    main()
