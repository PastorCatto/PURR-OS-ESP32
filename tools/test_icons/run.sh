#!/bin/sh
# Host test for purr_ui_icons.c (plan1.md D19, Icons): a fake pack against what the old per-shell tables chose, and the app's own picture from a package.
# The fixture is made by PurrOS/components/coreos/test/host/gen_appmeta_fixture.py.
cd "$(dirname "$0")" || exit 1
C=../../PurrOS/components/coreos
gcc -Wall -Wextra -Iinc -I../../PurrOS/main -I$C/include -I$C/test/host -I../../PurrOS/components/kernel/include -o "${TMPDIR:-/tmp}/test_icons" \
    test_icons.c ../../PurrOS/main/purr_ui_icons.c $C/src/purr_appmeta.c $C/src/purr_util.c && "${TMPDIR:-/tmp}/test_icons"
