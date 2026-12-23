#!/bin/sh
# Builds the Maps app (Apps/maps) as one unsigned app package for every ESP32-S3 device with a colour screen.
#   tools/maps/build.sh [OUT.cat]
# Needs ESP-IDF's xtensa toolchain (. ~/esp/esp-idf-v5.3.5/export.sh). Sign it afterwards with `purrstrap keys sign`.
set -eu
cd "$(dirname "$0")/../.."
OUT=${1:-out/apps/maps/maps.cat}
PY=${PYTHON:-python3}
VERSION=$(sed -n 's/^version = "\(.*\)"/\1/p' Apps/maps/manifest.toml)

for f in Apps/maps/maps.c Apps/maps/map_draw.c; do
    xtensa-esp32s3-elf-gcc -O2 -std=gnu11 -ffreestanding -fno-builtin -mlongcalls -mtext-section-literals -fno-tree-loop-distribute-patterns \
        -Wall -Wextra -Werror -IApps/maps -IPurrOS/components/coreos/include -c "$f" -o /dev/null
done

mkdir -p "$(dirname "$OUT")"
PURR_MODULE_CFLAGS="-fno-tree-loop-distribute-patterns -IApps/maps" "$PY" purrstrap/purrstrap.py modules build --board any --kind app --name maps \
    --version "$VERSION" --entry maps_entry --source Apps/maps/maps.c,Apps/maps/map_draw.c,PurrOS/components/coreos/src/purr_tui_font.c \
    --manifest Apps/maps/manifest.toml --out "$OUT"
