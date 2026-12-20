#!/usr/bin/env python3
"""check_ui_abi.py: the UI ABI lint (plan1.md D21 step 1, D25). Compares the export table a loadable shell links against
(PurrOS/main/purr_shell_exports.def, position = the number a shell is linked against) with the last release's baseline in spec/ui_abi/<release>.toml.

    python3 tools/check_ui_abi.py [--baseline spec/ui_abi/1.2.toml] [--write-baseline FILE]

Rules (the same ones the .def header states):
  - adding names at the END of the table is compatible (a minor step: the report says "2.<n>", n = names added since the baseline);
  - removing, renaming, retyping or moving a name is a break: allowed only when PURR_SHELL_ABI_VERSION is higher than the baseline's major;
  - PURR_SHELL_ABI_VERSION may not go down, and PURR_SHELL_ABI_MIN may not go up without the major going up.
Exit 1 on a break without a bump. Standard library only (tomllib needs Python 3.11)."""
import argparse
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEF = os.path.join(ROOT, "PurrOS", "main", "purr_shell_exports.def")
HDR = os.path.join(ROOT, "PurrOS", "main", "purr_shell_abi.h")


def parse_def(text):
    """The ordered export list as strings: 'fn:name' or 'data:type:name'."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    out = []
    for line in text.splitlines():
        m = re.match(r"\s*SHELL_FN\(\s*([A-Za-z0-9_]+)\s*\)", line)
        if m:
            out.append("fn:" + m.group(1))
            continue
        m = re.match(r"\s*SHELL_DATA\(\s*([A-Za-z0-9_ *]+?)\s*,\s*([A-Za-z0-9_]+)\s*\)", line)
        if m:
            out.append("data:%s:%s" % (m.group(1).strip(), m.group(2)))
    return out


def header_versions(text):
    v = re.search(r"#define\s+PURR_SHELL_ABI_VERSION\s+(\d+)", text)
    lo = re.search(r"#define\s+PURR_SHELL_ABI_MIN\s+(\d+)", text)
    if not v or not lo:
        raise SystemExit("purr_shell_abi.h: PURR_SHELL_ABI_VERSION / PURR_SHELL_ABI_MIN not found")
    return int(v.group(1)), int(lo.group(1))


def compare(base, cur, base_major, base_min, major, minimum):
    """(problems, notes, added) from a baseline and the current tree."""
    problems, notes = [], []
    if major < base_major:
        problems.append("PURR_SHELL_ABI_VERSION went down: %d, the baseline has %d" % (major, base_major))
    bumped = major > base_major
    if minimum > base_min and not bumped:
        problems.append("PURR_SHELL_ABI_MIN went up (%d to %d) without a new major" % (base_min, minimum))
    common = min(len(base), len(cur))
    broke = [i for i in range(common) if base[i] != cur[i]]
    removed = len(cur) < len(base)
    if broke or removed:
        first = broke[0] if broke else common
        what = "position %d: baseline %s, now %s" % (first, base[first], cur[first] if first < len(cur) else "(gone)")
        if bumped:
            notes.append("break allowed by the major bump to %d (%s)" % (major, what))
        else:
            problems.append("the export table changed under the baseline without a new PURR_SHELL_ABI_VERSION: " + what)
    added = max(0, len(cur) - len(base)) if not (broke or removed) else 0
    return problems, notes, added


def main():
    try:
        import tomllib
    except ImportError:
        print("needs Python 3.11 for tomllib")
        return 2
    ap = argparse.ArgumentParser()
    ap.add_argument("--baseline", default=os.path.join(ROOT, "spec", "ui_abi", "1.2.toml"))
    ap.add_argument("--write-baseline")
    ap.add_argument("--def-file", default=DEF)
    ap.add_argument("--header", default=HDR)
    a = ap.parse_args()
    cur = parse_def(open(a.def_file, encoding="utf-8").read())
    major, minimum = header_versions(open(a.header, encoding="utf-8").read())
    if a.write_baseline:
        with open(a.write_baseline, "w", encoding="utf-8") as f:
            f.write("# UI ABI baseline (plan1.md D21 step 1): the export table of one release, checked by tools/check_ui_abi.py.\n")
            f.write("# Names only ever grow at the end inside a major version. Written by `check_ui_abi.py --write-baseline`.\n")
            f.write("schema_version = 1\nmajor = %d\nmin = %d\ncount = %d\nexports = [\n" % (major, minimum, len(cur)))
            for e in cur:
                f.write('  "%s",\n' % e)
            f.write("]\n")
        print("wrote %s (%d exports, major %d, min %d)" % (a.write_baseline, len(cur), major, minimum))
        return 0
    with open(a.baseline, "rb") as f:
        b = tomllib.load(f)
    if b.get("schema_version") != 1:
        print("baseline schema_version %s not understood" % b.get("schema_version"))
        return 2
    problems, notes, added = compare(b["exports"], cur, b["major"], b["min"], major, minimum)
    print("UI ABI %d.%d (min %d): %d exports, baseline %d" % (major, added, minimum, len(cur), len(b["exports"])))
    for n in notes:
        print("  note:", n)
    for p in problems:
        print("  PROBLEM:", p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
