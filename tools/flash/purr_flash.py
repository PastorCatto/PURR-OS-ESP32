#!/usr/bin/env python3
"""purr_flash: put a signed PURR OS release onto a board over USB, the easy way.

    python3 tools/flash/purr_flash.py ~/PURR-OS-1.2-signed/tdeck_plus

Give it the folder of one board in a signed release (the one with JumpingJaguar1 in it, or JumpingJaguar1 itself).
It finds the board's USB port, checks every file against recovery.manifest (size and sha256), shows what it will write,
asks once, writes, and restarts the board.

What it writes: the boot package, KittenOS, the kernel and the loader (the four signed slots). That is all.
What it never touches: the bootloader, the partition table, purrcfg (the device's trust block and settings),
nvs, root (the user's files, apps and settings) and drivers. It never erases anything outside the slots it writes,
so a device keeps its owner, its apps and its trust state. A blank device needs the whole-image route
(tools/hw/make_hw_image.sh), not this tool.

Options:
    --only kernel,loader   write only those slots (kernel, kittenos, loader, bootpkg)
    --port /dev/ttyACM0    use this port (default: the one Espressif USB port found)
    --yes                  do not ask
    --dry-run              do everything except writing to the board
    --no-reset             leave the board in the chip's download mode after writing

Needs esptool and pyserial: run `. ~/esp/esp-idf-v5.3.5/export.sh` first, or `pip install esptool`.
"""
import argparse
import atexit
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PURRSTRAP = os.path.join(ROOT, "purrstrap", "purrstrap.py")

# board -> slot -> (offset, size, file name pattern, how it is cut). From PurrOS/partitions/*.csv (flash map v3).
# "slot" = a signed container cut with `purrstrap coreos slot-image` (adds the signature trailer);
# "raw"  = the signed container written as it is (the boot package).
BOARDS = {
    "tdeck_plus": {
        "chip": "esp32s3",
        "bootpkg":  (0x12000,  0xE000,    "bootpkg_{b}.cat",  "raw"),
        "kittenos": (0x20000,  0x1C0000,  "kittenos_{b}.kitt", "slot"),
        "kernel":   (0x1E0000, 0x220000,  "kernel_{b}.cat",   "slot"),
        "loader":   (0x400000, 0x1C0000,  "loader_{b}.cat",   "slot"),
    },
    "waveshare154": {
        "chip": "esp32s3",
        "bootpkg":  (0x12000,  0xE000,    "bootpkg_{b}.cat",  "raw"),
        "kittenos": (0x20000,  0x160000,  "kittenos_{b}.kitt", "slot"),
        "kernel":   (0x180000, 0x180000,  "kernel_{b}.cat",   "slot"),
        "loader":   (0x300000, 0x160000,  "loader_{b}.cat",   "slot"),
    },
}
ORDER = ["bootpkg", "kittenos", "kernel", "loader"]


def die(msg):
    print("purr_flash: " + msg)
    sys.exit(1)


def find_release_dir(path):
    path = os.path.abspath(os.path.expanduser(path))
    for cand in (path, os.path.join(path, "JumpingJaguar1")):
        if os.path.isfile(os.path.join(cand, "recovery.manifest")):
            return cand
    die("no recovery.manifest in %s or %s/JumpingJaguar1: give the folder of one board in a signed release" % (path, path))


def read_manifest(path):
    rel, comps, cur = "", [], None
    for line in open(os.path.join(path, "recovery.manifest")):
        line = line.strip()
        if not line:
            cur = None
            continue
        k, _, v = line.partition("=")
        if k == "release":
            rel = v
        elif k == "component":
            cur = {"component": v}
            comps.append(cur)
        elif cur is not None:
            cur[k] = v
    return rel, comps


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def find_port(want):
    if want:
        return want
    try:
        from serial.tools import list_ports
    except ImportError:
        die("pyserial is missing: run `. ~/esp/esp-idf-v5.3.5/export.sh` first, or `pip install esptool`")
    ports = [p.device for p in list_ports.comports() if p.vid == 0x303A]
    if not ports:
        die("no board found (no Espressif USB port). Plug it in; if it is already plugged in, try another cable or port.")
    if len(ports) > 1:
        die("more than one board: %s. Pick one with --port." % ", ".join(ports))
    return ports[0]


def esptool(args):
    return [sys.executable, "-m", "esptool"] + args


def prepare(folder, only, work):
    """Check a signed board folder against its manifest and cut the slot images into `work`.
    Returns (release, board, chip, jobs); jobs = [(slot, offset, image path, size, version)]. Dies on any mismatch."""
    rel_dir = find_release_dir(folder)
    release, comps = read_manifest(rel_dir)
    boards = {c.get("board") for c in comps if c.get("board")}
    if len(boards) != 1:
        die("the manifest names %s boards (%s); this tool flashes one board's folder" % (len(boards), ", ".join(sorted(boards)) or "none"))
    board = boards.pop()
    if board not in BOARDS:
        die("board %s is not supported by this tool (it knows: %s)" % (board, ", ".join(BOARDS)))
    spec = BOARDS[board]

    wanted = ORDER
    if only:
        wanted = [s.strip() for s in only.split(",") if s.strip()]
        bad = [s for s in wanted if s not in ORDER]
        if bad:
            die("unknown slot %s (choose from %s)" % (", ".join(bad), ", ".join(ORDER)))
        wanted = [s for s in ORDER if s in wanted]

    # 1. Every file must be there and match the manifest (size and sha256). A bootpkg has its own manifest line or none.
    by_file = {c.get("file"): c for c in comps}
    plan = []
    for slot in wanted:
        off, limit, pat, mode = spec[slot]
        fname = pat.format(b=board)
        fpath = os.path.join(rel_dir, fname)
        if not os.path.isfile(fpath):
            if only:
                die("%s is not in %s" % (fname, rel_dir))
            print("  skip %-8s (no %s in this release)" % (slot, fname))
            continue
        ent = by_file.get(fname)
        if ent is not None:
            if os.path.getsize(fpath) != int(ent["size"]) or sha256_of(fpath) != ent["sha256"]:
                die("%s does not match recovery.manifest (size or sha256): the file is damaged or was changed. Nothing was written." % fname)
            ver = ent.get("version", "?")
        else:
            ver = "?"
        plan.append((slot, off, limit, mode, fpath, ver))
    if not plan:
        die("nothing to write")

    print("PURR OS %s for %s" % (release, board))
    jobs = []
    for slot, off, limit, mode, fpath, ver in plan:
        if mode == "slot":
            out = os.path.join(work, slot + "_slot.bin")
            r = subprocess.run([sys.executable, PURRSTRAP, "coreos", "slot-image", "--file", fpath, "--board", board,
                                "--slot", slot, "--out", out], capture_output=True, text=True)
            if r.returncode != 0:
                die("cutting the %s slot failed:\n%s%s" % (slot, r.stdout, r.stderr))
            img = out
        else:
            img = fpath
        size = os.path.getsize(img)
        if size > limit:
            die("%s is %d bytes, its slot holds %d. Nothing was written." % (slot, size, limit))
        jobs.append((slot, off, img, size, ver))
        print("  %-8s v%-5s 0x%06x  %8d bytes  %s" % (slot, ver, off, size, os.path.basename(fpath)))
    print("Not touched: bootloader, partition table, purrcfg, nvs, root, drivers.")
    return release, board, spec["chip"], jobs


def main():
    ap = argparse.ArgumentParser(description="Flash a signed PURR OS release onto a board over USB.")
    ap.add_argument("folder", help="a board's folder in a signed release (the one holding JumpingJaguar1)")
    ap.add_argument("--only", help="comma list of: " + ",".join(ORDER))
    ap.add_argument("--port")
    ap.add_argument("--yes", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--no-reset", action="store_true")
    a = ap.parse_args()

    work = tempfile.mkdtemp(prefix="purrflash-")
    atexit.register(shutil.rmtree, work, True)
    release, board, chip, jobs = prepare(a.folder, a.only, work)
    port = a.port or "(no board needed for a dry run)" if a.dry_run else find_port(a.port)
    if not a.dry_run and not os.access(port, os.R_OK | os.W_OK):
        die("no permission on %s. Add yourself to the dialout group, or run: sudo chmod 666 %s" % (port, port))
    if a.dry_run:
        print("dry run: nothing written.")
        return
    if not a.yes:
        if input("Write these to the board now? [y/N] ").strip().lower() not in ("y", "yes"):
            die("cancelled. Nothing was written.")

    # 2. One esptool call: it checks the chip is an ESP32-S3, writes every slot, verifies the write, then restarts the board.
    cmd = esptool(["--chip", chip, "-p", port, "-b", "460800",
                   "--after", "no_reset" if a.no_reset else "hard_reset",
                   "write_flash", "--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "detect"])
    for _slot, off, img, _size, _ver in jobs:
        cmd += ["0x%x" % off, img]
    r = subprocess.run(cmd)
    if r.returncode != 0:
        die("esptool failed (exit %d). The board may hold a half-written slot: run the tool again. "
            "If it will not start, hold BOOT while plugging it in and run it again." % r.returncode)
    print("Done. %s." % ("The board is in download mode (no_reset)" if a.no_reset else
                          "The board restarted. The first start after a new kernel can take a minute"))


if __name__ == "__main__":
    main()
