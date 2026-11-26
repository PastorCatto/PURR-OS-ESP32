#!/bin/bash
# A full 8 MB flash image for a Heltec WiFi LoRa 32 V3 mesh node (plan9.md "Heltec chain"), from the signed parts in one folder.
#
#   tools/hw/make_heltec_image.sh [PARTS_DIR] [OUT]
#
# PARTS_DIR (default ~/p-private/heltec-test) holds what the signing step made (nothing here signs: the passphrases are typed per command elsewhere):
#   bootloader.bin  partition-table.bin  purrcfg.bin (the signed trust block)  kernel_slot.bin  drivers.bin
# ADMIN_PUB=<file with the administrator's public key, 128 hex characters> puts it into the app's data folder (/home/node/appdata/meshtastic/admin.pub), where the
# Meshtastic app enrols it at its first start: the way a node with no screen is given its administrator before the pairing screen exists.
# The root file system (LittleFS) gets one account, `node`, with a random password printed once (it is not stored anywhere else), and "login.autologin=node" in /etc/system.conf:
# the node signs itself in at start (developer mode only, which the trust block of this image turns on), loads its drivers and starts the carried Meshtastic app.
# There is no boot package and no recovery loader: the bootloader starts the kernel slot by itself when no package is present (purr_bootpkg_start returns -1).
# Needs gcc (tools/vm/make_root.py). Not flashed yet: the layout is the one of PurrOS/partitions/heltec_v3.csv.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
P=${1:-$HOME/p-private/heltec-test}
OUT=${2:-$P/heltec_v3-flash.bin}
for f in bootloader.bin partition-table.bin purrcfg.bin kernel_slot.bin drivers.bin; do
  [ -f "$P/$f" ] || { echo "missing $P/$f"; exit 1; }
done
W=$(mktemp -d "${TMPDIR:-/tmp}/heltec-img.XXXXXX")
trap 'rm -rf "$W"' EXIT
PW=$(python3 -c 'import secrets;print(secrets.token_hex(6))')
printf 'login.autologin=node\n' > "$W/system.conf"
if [ "${FRESH:-0}" = 1 ]; then
  # a node that is not set up: no account at all, so the first start signs in as "setup" (plan9.md "Node sessions") and waits for its administrator
  args=(--out "$W/root.bin" --blocks $((0x38B000 / 4096)))
else
  args=(--out "$W/root.bin" --blocks $((0x38B000 / 4096)) --user "node:$PW:admin" --file "/etc/system.conf=$W/system.conf")
fi
if [ -n "${ADMIN_PUB:-}" ]; then
  [ "$(tr -d ' \n\r' < "$ADMIN_PUB" | wc -c)" = 128 ] || { echo "ADMIN_PUB must hold 128 hex characters"; exit 1; }
  tr -d ' \n\r' < "$ADMIN_PUB" > "$W/admin.pub"
  [ "${FRESH:-0}" = 1 ] || args+=(--file "/home/node/appdata/meshtastic/admin.pub=$W/admin.pub")
fi
python3 "$ROOT/tools/vm/make_root.py" "${args[@]}" >/dev/null
[ -z "${ROOT_OUT:-}" ] || cp "$W/root.bin" "$ROOT_OUT"          # ROOT_OUT=<file>: also keep the root file system alone (flash it at 0x461000 to reset a node without touching the rest)
python3 - "$OUT" "$P" "$W/root.bin" <<'PYEOF'
import sys
out, p, root = sys.argv[1:4]
img = bytearray(b"\xff" * (8 * 1024 * 1024))
def put(off, path):
    d = open(path, "rb").read()
    assert off + len(d) <= len(img), path
    img[off:off + len(d)] = d
    print("0x%06x %8d  %s" % (off, len(d), path.split("/")[-1]))
put(0x0, p + "/bootloader.bin")
put(0xA000, p + "/partition-table.bin")
put(0xF000, p + "/purrcfg.bin")
put(0x180000, p + "/kernel_slot.bin")
put(0x461000, root)
put(0x7EC000, p + "/drivers.bin")
open(out, "wb").write(img)
PYEOF
echo "wrote $OUT (8 MB). Flash: python -m esptool --chip esp32s3 -b 460800 write_flash 0x0 $OUT"
[ "${FRESH:-0}" = 1 ] && echo "fresh: no accounts, the node starts in setup mode" || echo "account node, password $PW (shown once)"
