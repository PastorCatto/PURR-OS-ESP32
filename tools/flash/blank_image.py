#!/usr/bin/env python3
"""blank_image: assemble the whole-flash "fresh device" image of a board from signed parts.

A blank (or wiped) board flashed with this one file at offset 0 boots straight into PURR OS: the bootloader, the partition
table, the signed trust block (purrcfg), the boot package, KittenOS, the kernel, the recovery loader and, when given, the
drivers partition. Everything else (nvs, netrec, root) is left 0xFF, so the first start formats the file system and runs the
setup wizard.

Every part is placed by its NAME in the partition table, and every part must fit its partition, so the same code builds
every board (the flash size is the end of the last partition: 16 MB on the T-Deck Plus, 8 MB on the Waveshare 1.54).

Used by tools/release/make_release.py (--blank-image). By hand:

    python3 tools/flash/blank_image.py --board tdeck_plus --bootloader bootloader.bin --partition-table partition-table.bin \\
        --purrcfg purrcfg.bin --bootpkg bootpkg_tdeck_plus.cat --kernel kernel_tdeck_plus.cat --kittenos kittenos_tdeck_plus.kitt \\
        --loader loader_tdeck_plus.cat [--drivers drivers_tdeck_plus.bin] --out fresh_tdeck_plus.bin

(kernel, kittenos and loader are the signed containers; they are cut into whole-partition images with their signature trailers
by `purrstrap coreos slot-image`, the same cut purr_flash.py makes.) Nothing here signs anything and nothing is flashed.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PURRSTRAP = os.path.join(ROOT, "purrstrap", "purrstrap.py")

BOOTLOADER_OFFSET = 0x0
TABLE_OFFSET = 0xA000
TABLE_SIZE = 0x1000
# partition name -> (required, what it is)
PARTS = {
    "purrcfg": True,
    "bootpkg": True,
    "kittenos": True,
    "kernel": True,
    "loader": True,
    "drivers": False,
}


class BlankImageError(Exception):
    pass


def parse_table(tab):
    """The ESP-IDF partition table: 32-byte entries (magic AA50, type, subtype, offset, size, name[16], flags)."""
    rows = {}
    for i in range(0, len(tab) - 31, 32):
        if tab[i:i + 2] != b"\xaa\x50":
            break
        _t, _s, off, size = struct.unpack_from("<BBII", tab, i + 2)
        rows[tab[i + 12:i + 28].split(b"\0")[0].decode()] = (off, size)
    if not rows:
        raise BlankImageError("the partition table holds no partitions (is it the partition-table.bin of a build?)")
    return rows


def cut_slot(container, slot, board):
    """A signed container -> a whole-partition image with its signature trailer (purrstrap coreos slot-image)."""
    out = tempfile.mktemp(prefix="purrslot-", suffix=".bin")
    try:
        r = subprocess.run([sys.executable, PURRSTRAP, "coreos", "slot-image", "--file", container, "--board", board,
                            "--slot", slot, "--out", out], capture_output=True, text=True)
        if r.returncode != 0:
            raise BlankImageError("cutting the %s slot failed:\n%s%s" % (slot, r.stdout, r.stderr))
        return open(out, "rb").read()
    finally:
        if os.path.exists(out):
            os.remove(out)


def assemble(table, bootloader, purrcfg, bootpkg, kernel_slot, kittenos_slot, loader_slot, drivers=None):
    """Return the whole-flash image (bytes). Every argument but `table` is the raw bytes of the part."""
    rows = parse_table(table)
    missing = [n for n, req in PARTS.items() if req and n not in rows]
    if missing:
        raise BlankImageError("the partition table has no %s" % ", ".join(missing))
    # the table must be the one this tree uses: no picture partition any more (flash map v2 and later)
    if "ui_assets" in rows:
        raise BlankImageError("the partition table still has the old ui_assets partition: build the partitions of this tree")
    size = max(off + sz for off, sz in rows.values())
    if size not in (8 << 20, 16 << 20):
        raise BlankImageError("the partition table ends at 0x%x: expected the end of an 8 MB or 16 MB flash" % size)
    img = bytearray(b"\xff" * size)

    def put(off, data, limit, what):
        if len(data) > limit:
            raise BlankImageError("%s is %d bytes, its place holds %d" % (what, len(data), limit))
        img[off:off + len(data)] = data

    if bootloader[:1] != b"\xe9":
        raise BlankImageError("the bootloader file does not start with an ESP image header (0xE9): give the raw bootloader.bin, not a container")
    put(BOOTLOADER_OFFSET, bootloader, TABLE_OFFSET - BOOTLOADER_OFFSET, "the bootloader")
    if len(table) > TABLE_SIZE:
        raise BlankImageError("the partition table file is %d bytes, more than 0x%x" % (len(table), TABLE_SIZE))
    put(TABLE_OFFSET, table, TABLE_SIZE, "the partition table")
    for name, data in (("purrcfg", purrcfg), ("bootpkg", bootpkg), ("kernel", kernel_slot),
                       ("kittenos", kittenos_slot), ("loader", loader_slot)):
        off, sz = rows[name]
        put(off, data, sz, name)
    if drivers is not None:
        if "drivers" not in rows:
            raise BlankImageError("drivers were given but the partition table has no drivers partition")
        off, sz = rows["drivers"]
        put(off, drivers, sz, "drivers")
    return bytes(img), rows


def main():
    ap = argparse.ArgumentParser(description="Assemble the whole-flash fresh-device image of a board from signed parts.")
    ap.add_argument("--board", required=True)
    ap.add_argument("--bootloader", required=True, help="the raw bootloader.bin")
    ap.add_argument("--partition-table", required=True)
    ap.add_argument("--purrcfg", required=True, help="the signed trust block image (purrstrap keys trust-block)")
    ap.add_argument("--bootpkg", required=True, help="the signed boot package (bootpkg_<board>.cat), written as it is")
    ap.add_argument("--kernel", required=True, help="the signed kernel container")
    ap.add_argument("--kittenos", required=True, help="the signed KittenOS container")
    ap.add_argument("--loader", required=True, help="the signed recovery loader container")
    ap.add_argument("--drivers", help="the drivers partition image (tools/release/make_drivers_partition.py)")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    rd = lambda p: open(os.path.expanduser(p), "rb").read()  # noqa: E731
    try:
        img, rows = assemble(rd(a.partition_table), rd(a.bootloader), rd(a.purrcfg), rd(a.bootpkg),
                             cut_slot(a.kernel, "kernel", a.board), cut_slot(a.kittenos, "kittenos", a.board),
                             cut_slot(a.loader, "loader", a.board), rd(a.drivers) if a.drivers else None)
    except BlankImageError as e:
        sys.exit("blank_image: %s" % e)
    with open(a.out, "wb") as fh:
        fh.write(img)
    print("wrote %s: %d bytes (%d MB flash)" % (a.out, len(img), len(img) >> 20))


if __name__ == "__main__":
    main()
