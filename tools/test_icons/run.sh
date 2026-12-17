#!/bin/sh
# Host test for purr_ui_icons.c (plan1.md D19, Icons): a fake pack against what the old per-shell tables chose.
cd "$(dirname "$0")" && gcc -Wall -Wextra -Iinc -I../../PurrOS/main -o "${TMPDIR:-/tmp}/test_icons" test_icons.c ../../PurrOS/main/purr_ui_icons.c && "${TMPDIR:-/tmp}/test_icons"
