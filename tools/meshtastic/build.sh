#!/bin/sh
# Builds the Meshtastic app (Apps/meshtastic) with the mesh protocol it carries (Modules/meshtastic) as one unsigned app package.
#   tools/meshtastic/build.sh [OUT.cat]
# Needs ESP-IDF's xtensa toolchain (. ~/esp/esp-idf-v5.3.5/export.sh). Sign it afterwards with `purrstrap keys sign`.
set -eu
cd "$(dirname "$0")/../.."
OUT=${1:-out/apps/meshtastic/meshtastic.cat}
PY=${PYTHON:-python3}
VERSION=$(sed -n 's/^version = "\(.*\)"/\1/p' Apps/meshtastic/manifest.toml)
MT=Modules/meshtastic
PX=Modules/proximity

mkdir -p "$(dirname "$OUT")"
"$PY" purrstrap/purrstrap.py modules build --board any --kind app --name meshtastic --version "$VERSION" --entry meshtastic_entry \
    --source "Apps/meshtastic/meshtastic.c,$MT/purr_mt.c,$MT/purr_mt_node.c,$MT/purr_mt_pkc.c,$MT/purr_mt_admin.c,$PX/purr_px_crypto.c,$PX/uecc/px_uecc.c,$PX/px_libc.c" \
    --manifest Apps/meshtastic/manifest.toml --out "$OUT"
