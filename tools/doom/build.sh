#!/bin/sh
# Builds the Doom app (Apps/doom: the vendored engine plus PURR's platform layer) as one unsigned app package for every ESP32-S3 device.
#   tools/doom/build.sh [OUT.cat]
# Needs ESP-IDF's xtensa toolchain (. ~/esp/esp-idf-v5.3.5/export.sh). Sign it afterwards with `purrstrap keys sign`.
set -eu
cd "$(dirname "$0")/../.."
OUT=${1:-out/apps/doom/doom.cat}
PY=${PYTHON:-python3}
DEFS="-DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 -DFEATURE_SOUND -IApps/doom/shim -IApps/doom/engine -IApps/doom"
VERSION=$(sed -n 's/^version = "\(.*\)"/\1/p' Apps/doom/manifest.toml)

# PURR's own files are built with every warning first; the engine is built quietly below, as upstream wrote it.
for f in Apps/doom/purr_doom.c Apps/doom/purr_libc.c; do
    xtensa-esp32s3-elf-gcc -O2 -std=gnu11 -ffreestanding -fno-builtin -mlongcalls -mtext-section-literals -fno-tree-loop-distribute-patterns \
        -Wall -Wextra -Werror $DEFS -IPurrOS/components/coreos/include -c "$f" -o /dev/null
done

SOURCES=Apps/doom/purr_doom.c,Apps/doom/purr_libc.c,PurrOS/components/coreos/src/purr_tui_font.c
for f in Apps/doom/engine/*.c; do
    SOURCES=$SOURCES,$f
done

mkdir -p "$(dirname "$OUT")"
PURR_MODULE_CFLAGS="-w $DEFS" "$PY" purrstrap/purrstrap.py modules build --board any --kind app --name doom --version "$VERSION" \
    --entry doom_entry --source "$SOURCES" --manifest Apps/doom/manifest.toml --out "$OUT"
