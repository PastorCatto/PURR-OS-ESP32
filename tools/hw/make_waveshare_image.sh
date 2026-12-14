#!/bin/bash
# A full 8 MB flash image for the Waveshare ESP32-S3-ePaper-1.54, from the signed parts in one folder (plan3.md W2; layout: PurrOS/partitions/waveshare154.csv, flash map v3).
#
#   tools/hw/make_waveshare_image.sh [PARTS_DIR] [OUT]
#
# PARTS_DIR (default ~/p-private/waveshare-test) holds what the signing step made (nothing here signs: the passphrases are typed per command elsewhere):
#   bootloader.bin  partition-table.bin  purrcfg.bin (the signed trust block)  kernel_slot.bin     -- required
#   kittenos_slot.bin  loader_slot.bin  bootpkg.bin  drivers.bin                                    -- optional (left blank when missing: the recovery slots can be installed later)
# The root file system (LittleFS) is blank (formatted by the system at its first start) unless ROOT_IN=<file> names one. The first flash of a board is a cable flash
# of this whole image: the layout moved with flash map v3 (a full erase of root). Not flashed by this script: it only writes the file.
set -e
P=${1:-$HOME/p-private/waveshare-test}
OUT=${2:-$P/waveshare154-flash.bin}
for f in bootloader.bin partition-table.bin purrcfg.bin kernel_slot.bin; do
  [ -f "$P/$f" ] || { echo "missing $P/$f"; exit 1; }
done
python3 - "$OUT" "$P" "${ROOT_IN:-}" <<'PYEOF'
import os, sys
out, p, root = sys.argv[1:4]
img = bytearray(b"\xff" * (8 * 1024 * 1024))
def put(off, name, required=True, limit=None):
    path = name if os.path.isabs(name) else os.path.join(p, name)
    if not os.path.isfile(path):
        if required:
            sys.exit("missing " + path)
        print("0x%06x   (blank)    %s" % (off, name))
        return
    d = open(path, "rb").read()
    assert off + len(d) <= len(img), name
    if limit is not None and len(d) > limit:
        sys.exit("%s is %d bytes, its slot holds %d" % (name, len(d), limit))
    img[off:off + len(d)] = d
    print("0x%06x %8d  %s" % (off, len(d), os.path.basename(path)))
put(0x0,      "bootloader.bin",       limit=0xA000)
put(0xA000,   "partition-table.bin",  limit=0x1000)
put(0xF000,   "purrcfg.bin",          limit=0x2000)
put(0x12000,  "bootpkg.bin",          required=False, limit=0xE000)
put(0x20000,  "kittenos_slot.bin",    required=False, limit=0x160000)
put(0x180000, "kernel_slot.bin",      limit=0x180000)
put(0x300000, "loader_slot.bin",      required=False, limit=0x160000)
if root:
    put(0x461000, root, limit=0x38B000)
put(0x7EC000, "drivers.bin",          required=False, limit=0x14000)
open(out, "wb").write(img)
PYEOF
echo "wrote $OUT (8 MB). Flash: python -m esptool --chip esp32s3 -b 460800 write_flash 0x0 $OUT"
