#!/bin/bash
# Builds the fuzzers in this folder with clang (libFuzzer, AddressSanitizer, UBSan) and runs each one.
#
#   tools/fuzz/run.sh [seconds per target] [target ...]        (default: 60, every target)
#
# Needs clang and its compiler runtime (Debian: clang-19, libclang-rt-19-dev) and micro-ecc (from ESP-IDF, or PURR_UECC_DIR).
# A crash stops that target and leaves the input in out/fuzz/; run the binary with that file to see it again.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
out=${FUZZ_OUT:-$root/out/fuzz}
secs=${1:-60}
[ $# -gt 0 ] && shift
targets=${*:-mesh link proto}
cc=${CLANG:-$(command -v clang || command -v clang-19)}
uecc=${PURR_UECC_DIR:-${IDF_PATH:-$HOME/esp/esp-idf-v5.3.5}/components/bootloader/subproject/components/micro-ecc/micro-ecc}
mkdir -p "$out"
px=$root/Modules/proximity
vd=$root/Modules/vdisplay
mt=$root/Modules/meshtastic
core=$root/PurrOS/components/coreos
inc=(-I "$px" -I "$vd" -I "$mt" -I "$core/include" -I "$root/PurrOS/components/kernel/include" -I "$uecc")
flags=(-std=c11 -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)

sources() {
    case $1 in
    mesh)  echo "$mt/purr_mt.c $mt/purr_mt_node.c $mt/purr_mt_pkc.c $mt/purr_mt_admin.c $px/purr_px_crypto.c" ;;
    link)  echo "$px/purr_px_link.c $px/purr_px_pair.c $px/purr_px_crypto.c $px/purr_prox.c $px/purr_px_setup.c" ;;
    proto) echo "$core/src/purr_share.c $px/purr_px_setup.c $px/purr_rsetup.c $vd/purr_rdisp.c $vd/purr_rdterm.c $vd/purr_rdview.c $vd/purr_rdclient.c" ;;
    esac
}

fail=0
for t in $targets; do
    src=$(sources "$t")
    [ -n "$src" ] || { echo "$t: no such target"; fail=1; continue; }
    extra=()
    if [ "$t" = link ] || [ "$t" = mesh ]; then
        "$cc" -g -O1 -w -I "$uecc" -c "$uecc/uECC.c" -o "$out/uECC_$t.o" || exit 1
        extra=("$out/uECC_$t.o")
    fi
    "$cc" "${flags[@]}" "${inc[@]}" "$root/tools/fuzz/fuzz_$t.c" $src "${extra[@]}" -o "$out/fuzz_$t" 2>&1 | head -30
    [ -x "$out/fuzz_$t" ] || { echo "$t: does not build"; fail=1; continue; }
    mkdir -p "$out/corpus_$t"
    "$out/fuzz_$t" -max_total_time="$secs" -timeout=10 -rss_limit_mb=2048 -max_len=4096 -len_control=10 -artifact_prefix="$out/$t-" -print_final_stats=1 "$out/corpus_$t" > "$out/$t.log" 2>&1
    rc=$?
    echo "$t: rc=$rc, $(grep -aE 'number_of_executed_units|^#[0-9]+.*DONE' "$out/$t.log" | tail -1 | tr -s ' ') $(grep -am1 -E 'ERROR: |runtime error:|SUMMARY:' "$out/$t.log" | cut -c1-160)"
    [ $rc -eq 0 ] || fail=1
done
exit $fail
