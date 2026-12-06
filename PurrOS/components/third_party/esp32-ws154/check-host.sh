#!/bin/sh
set -eu
cd "$(dirname "$0")"
pass=0
fail=0
failed=""
for test in tests/test_*.py tools/check_safety.py; do
    if output=$(python3 "$test" 2>&1); then
        echo "PASS $(basename "$test")"
        pass=$((pass + 1))
    else
        echo "FAIL $(basename "$test")"
        echo "$output" | tail -20
        fail=$((fail + 1))
        failed="$failed $(basename "$test")"
    fi
done
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ] || { echo "Failed:$failed"; exit 1; }
