#!/bin/bash
# Builds a whole board from this source tree and writes its 8 MB flash image: the Heltec WiFi LoRa 32 V3 node (plan9.md) or the Waveshare
# ESP32-S3-ePaper-1.54 (plan3.md W2).
#
#   tools/hw/build_board_image.sh heltec_v3
#   tools/hw/build_board_image.sh waveshare154
#
# What it makes, in PARTS_DIR: the pairing driver as the board carries it (inside the kernel), the drivers partition (the Heltec's radio and OLED),
# the kernel, the bootloader, the partition table, the signed trust block, and the flash image (make_heltec_image.sh / make_waveshare_image.sh).
#
# Passphrases: this script never reads, stores or passes one. purrstrap asks for it itself at each signing step: the developer key for the
# drivers (near the start), then the boot key for the kernel and the trust block (after the builds, which take several minutes).
#
# Settings (environment):
#   PARTS_DIR  where the parts and the image go (default ~/p-private/heltec-test or ~/p-private/waveshare-test)
#   KEYS       the folder with boot.key and developer.key (default signing_keys/new)
#   DEV_MODE=1       start with developer mode on (off by default). Waveshare: also an account "owner" with a random password, shown once, signed
#                    in automatically, so the board can pair before the owner decides how a two-button board signs in (plan3.md)
#   DEV_RECOVERY=1   recovery may pull from a dev server (off by default)
#   ADMIN_PUB=<file> Heltec: the administrator's public key, 128 hex characters (make_heltec_image.sh)
#   FRESH=1          Heltec: no accounts, the node starts in setup mode (make_heltec_image.sh)
#   VERSION          the version written into the drivers and the kernel (default 1.3)
set -euo pipefail

BOARD=${1:-}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
KEYS=${KEYS:-$ROOT/signing_keys/new}
VERSION=${VERSION:-1.3}
BOOT_KEY=$KEYS/boot.key
DEV_KEY=$KEYS/developer.key

PX_SMALL="-DPURR_PX_MSG_MAX=512 -DPURR_PX_FRAG_MAX=3 -DPURR_PXL_SESSIONS=1 -DPURR_PXL_STREAMS=1"
case $BOARD in
heltec_v3)
    PARTS=${PARTS_DIR:-$HOME/p-private/heltec-test}
    # the small buffers (the full-size pairing driver does not fit a board without PSRAM), and it says what it is: a Heltec with a command line
    PX_FLAGS="$PX_SMALL -DPURR_PX_MODULE_CLASS=PURR_PX_CLASS_HELTEC -DPURR_PX_MODULE_CAPS=PURR_PX_CAP_SHELL"
    PX_NAME=proximity-node.cat
    DRIVERS="lora-sx126x:Modules/drivers/lora_sx126x_module.c:lora_sx126x_entry ssd1306:Modules/drivers/ssd1306_module.c:ssd1306_entry" ;;
waveshare154)
    PARTS=${PARTS_DIR:-$HOME/p-private/waveshare-test}
    PX_FLAGS="-DPURR_PX_MODULE_CLASS=PURR_PX_CLASS_S3 -DPURR_PX_MODULE_CAPS=PURR_PX_CAP_SHARE"
    PX_NAME=proximity-epd.cat
    DRIVERS="es8311:Modules/drivers/es8311_module.c:es8311_entry" ;;   # sound and microphone; the card slot's driver is in the kernel
*)
    echo "usage: $0 heltec_v3|waveshare154"; exit 2 ;;
esac

for f in "$BOOT_KEY" "$DEV_KEY"; do
    [ -f "$f" ] || { echo "missing key file $f"; exit 1; }
done
if ! command -v idf.py >/dev/null 2>&1; then
    # shellcheck disable=SC1091
    . "${IDF_PATH:-$HOME/esp/esp-idf-v5.3.5}/export.sh" >/dev/null
fi
cd "$ROOT"
mkdir -p "$PARTS" "$ROOT/out/link"
ps_() { python3 "$ROOT/purrstrap/purrstrap.py" "$@"; }

# build_module <source files, comma separated> <entry> <name> <out> [extra compiler flags]
build_module() {
    PURR_MODULE_CFLAGS="${5:-}" ps_ modules build --board $BOARD --source "$1" --entry "$2" --kind driver --name "$3" --version "$VERSION" --out "$4" >/dev/null
    echo "built $3"
}

PX=Modules/drivers/proximity_module.c
for f in purr_prox purr_px_pair purr_px_crypto purr_px_link purr_px_setup uecc/px_uecc px_libc; do PX="$PX,Modules/proximity/$f.c"; done

echo "== 1/5 drivers"
build_module "$PX" proximity_entry proximity "$PARTS/$PX_NAME" "$PX_FLAGS"
SIGN="$PARTS/$PX_NAME"
PACK=""
for d in $DRIVERS; do
    IFS=: read -r name src entry <<<"$d"
    build_module "$src" "$entry" "$name" "$PARTS/$name.cat"
    SIGN="$SIGN $PARTS/$name.cat"
    PACK="${PACK:+$PACK,}$PARTS/$name.cat"
done
echo "== 2/5 signing with the developer key"
for c in $SIGN; do
    ps_ keys sign --key "$DEV_KEY" --key-id 4 --image "$c"
done
if [ -n "$PACK" ]; then
    ps_ drvpart pack --out "$PARTS/drivers.bin" --files "$PACK"
fi
# the kernel build carries the signed pairing driver (PurrOS/main/CMakeLists.txt)
cp "$PARTS/$PX_NAME" "$ROOT/out/link/$PX_NAME"

echo "== 3/5 kernel and bootloader (several minutes)"
ps_ coreos build --board $BOARD --profile full
KBIN=$ROOT/PurrOS/build/$BOARD-full/purros.bin
grep -q "PURR_EMBED_PROXIMITY" "$(dirname "$KBIN")/compile_commands.json" || { echo "the kernel was built without the pairing driver; stopping"; exit 1; }
( cd "$ROOT/bootloader" && idf.py -B build_$BOARD -D IDF_TARGET=esp32s3 -D SDKCONFIG=build_$BOARD/sdkconfig \
      -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board.$BOARD" build >/dev/null )
cp "$ROOT/bootloader/build_$BOARD/bootloader/bootloader.bin" "$PARTS/bootloader.bin"
cp "$ROOT/bootloader/build_$BOARD/partition_table/partition-table.bin" "$PARTS/partition-table.bin"
ps_ coreos package-component --component kernel --file "$KBIN" --version "$VERSION" --board $BOARD --out "$PARTS/kernel.cat"

echo "== 4/5 signing the kernel and the trust block with the boot key"
ps_ keys sign --key "$BOOT_KEY" --key-id 3 --image "$PARTS/kernel.cat"
ps_ coreos slot-image --file "$PARTS/kernel.cat" --board $BOARD --slot kernel --out "$PARTS/kernel_slot.bin"
tb=(--key "$BOOT_KEY" --mode enforce --revoke 1,2)      # keys 1 and 2 are retired (plan3.md): a board built now holds nothing they signed
[ "${DEV_MODE:-0}" != 1 ] || tb+=(--dev-mode)
[ "${DEV_RECOVERY:-0}" != 1 ] || tb+=(--dev-recovery)
ps_ keys trust-block "${tb[@]}" --out "$PARTS/purrcfg.bin"

echo "== 5/5 flash image"
if [ $BOARD = heltec_v3 ]; then
    "$ROOT/tools/hw/make_heltec_image.sh" "$PARTS" "$PARTS/heltec_v3-flash.bin"
elif [ "${DEV_MODE:-0}" = 1 ]; then
    W=$(mktemp -d "${TMPDIR:-/tmp}/ws-img.XXXXXX")
    trap 'rm -rf "$W"' EXIT
    PW=$(python3 -c 'import secrets;print(secrets.token_hex(6))')
    printf 'login.autologin=owner\n' > "$W/system.conf"
    python3 "$ROOT/tools/vm/make_root.py" --out "$W/root.bin" --blocks $((0x38B000 / 4096)) --user "owner:$PW:admin" --file "/etc/system.conf=$W/system.conf" >/dev/null
    ROOT_IN="$W/root.bin" "$ROOT/tools/hw/make_waveshare_image.sh" "$PARTS" "$PARTS/waveshare154-flash.bin"
    echo "developer mode: account owner, password $PW (shown once), signed in automatically"
else
    "$ROOT/tools/hw/make_waveshare_image.sh" "$PARTS" "$PARTS/waveshare154-flash.bin"
fi
