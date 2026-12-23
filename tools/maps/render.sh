#!/bin/sh
# Runs the Maps app on the PC: its real code on a fake PURR (tools/maps/host.c) with real tiles, screenshots and damaged-tile checks.
#   tools/maps/render.sh TILE_DIR [OUTDIR]        TILE_DIR: tiles made by tools/maps/maps.py build (with start.txt)
set -eu
cd "$(dirname "$0")/../.."
TILES=$1
OUT=${2:-out/maps-host}
B=$OUT/build
rm -rf "$B" "$OUT"/card "$OUT"/card2 "$OUT"/fresh "$OUT"/*.png
mkdir -p "$B" "$OUT/card" "$OUT/fresh"
cp "$TILES"/*.pmt "$TILES"/start.txt "$OUT/card/"
cp "$TILES"/start.txt "$OUT/fresh/"
printf 'http://10.0.0.5:47802\n' > "$OUT/fresh/server.txt"
CF="-O1 -g -std=gnu11 -fsanitize=address,undefined -fno-sanitize-recover=all -IPurrOS/components/coreos/include -IApps/maps"
for f in Apps/maps/maps.c Apps/maps/map_draw.c PurrOS/components/coreos/src/purr_tui_font.c; do
    gcc $CF -Wall -Wextra -Dmemcpy=app_memcpy -Dmemset=app_memset -fno-builtin -c "$f" -o "$B/$(basename "$f" .c).o"
done
gcc $CF -Wall -Wextra -Wno-unused-parameter tools/maps/host.c "$B"/maps.o "$B"/map_draw.o "$B"/purr_tui_font.o -o "$B/host"

status=0
"$B/host" city "$OUT/card" "$TILES" "$OUT" || status=1
"$B/host" wifi "$OUT/fresh" "$TILES" "$OUT" || status=1
"$B/host" nocard - "$TILES" "$OUT" || status=1
mkdir -p "$OUT/card2" && cp "$TILES"/*.pmt "$TILES"/start.txt "$OUT/card2/"
"$B/host" gps "$OUT/card2" "$TILES" "$OUT" || status=1
exit $status
