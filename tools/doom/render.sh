#!/bin/sh
# Plays the Doom app on the PC: its real code (engine, platform layer, own C library) on a fake PURR (tools/doom/host.c), with screenshots and the sound.
#   tools/doom/render.sh doom1.wad [OUTDIR]
set -eu
cd "$(dirname "$0")/../.."
WAD=$1
OUT=${2:-out/doom-host}
B=$OUT/build
rm -rf "$B"
mkdir -p "$B"
DEFS="-DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 -DFEATURE_SOUND -IApps/doom/shim -IApps/doom/engine -IApps/doom"
CF="-O2 -g -std=gnu11 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-tree-loop-distribute-patterns"
for f in Apps/doom/purr_doom.c Apps/doom/purr_libc.c PurrOS/components/coreos/src/purr_tui_font.c Apps/doom/engine/*.c; do
    gcc $CF -w $DEFS -IPurrOS/components/coreos/include -c "$f" -o "$B/$(basename "$f" .c).o"
done
ld -r -o "$B/all.rel" "$B"/*.o
objcopy --prefix-symbols=app_ "$B/all.rel" "$B/app.rel"
gcc -O2 -g -Wall -Wextra -no-pie -IPurrOS/components/coreos/include tools/doom/host.c "$B/app.rel" -o "$B/host"

head -c 100000 "$WAD" > "$B/bad.wad"
status=0
"$B/host" play "$WAD" "$OUT" || status=1
"$B/host" lowmem "$WAD" "$OUT" || status=1
"$B/host" nowad "$WAD" "$OUT" || status=1
"$B/host" badwad "$B/bad.wad" "$OUT" || status=1
exit $status
