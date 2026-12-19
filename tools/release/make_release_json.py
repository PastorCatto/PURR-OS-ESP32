#!/usr/bin/env python3
"""Writes release.json: one index of a release folder that a program without the firmware's manifest parser (the companion app, the SDK) can read (plan1.md D6, D7, spec/release/README.md).

    python3 tools/release/make_release_json.py <release-dir> [--out FILE] [--idf 5.3.5] [--lvgl 9.2.2] [--kit 2.0] [--min-app 0.1.0] [--check]

The release dir holds one or more tag folders (JumpingJaguar1, JumpingJaguar2, ...), each with manifests (recovery.manifest, modules.manifest, drivers.manifest, ...) in the stanza format
of OTA/SPEC.md. The index lists every component with its board, file, size and sha256, and for each board the flash layout (from PurrOS/partitions/<board>.csv), so a flasher knows where
every image goes. Each file named in a manifest must be present with the size and sha256 the manifest gives; --check only verifies that, and writes nothing.
Standard library only.
"""
import argparse
import csv
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
SCHEMA_VERSION = 1
MANIFESTS = ("recovery.manifest", "modules.manifest", "drivers.manifest")
BOARD_DATA = {"tdeck": 16, "tdeck_plus": 16, "waveshare154": 8, "heltec_v3": 8, "playtime": 16}      # flash size in MB (the board files in sdk/boards/ are the source: boardgen)


def parse_stanzas(text):
    """[{key: value}] from key=value lines; a blank line ends a stanza, # starts a comment."""
    out, cur = [], {}
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("#"):
            continue
        if not line:
            if cur:
                out.append(cur)
                cur = {}
            continue
        if "=" in line:
            k, _, v = line.partition("=")
            cur[k.strip()] = v.strip()
    if cur:
        out.append(cur)
    return out


def partitions(board):
    path = os.path.join(ROOT, "PurrOS", "partitions", board + ".csv")
    if not os.path.isfile(path):
        return None
    rows = []
    with open(path, encoding="utf-8") as fh:
        for r in csv.reader(l for l in fh if l.strip() and not l.lstrip().startswith("#")):
            r = [c.strip() for c in r]
            if len(r) >= 5:
                rows.append({"name": r[0], "type": r[1], "subtype": r[2], "offset": int(r[3], 0), "size": int(r[4], 0)})
    return rows


TEST_DEBUG_MARKER = b"PURR-TEST-DEBUG-BUILD-NEVER-SHIP"   # PurrOS/main/purr_testdbg.c: a TEST build with debug access over USB must never be in a release


def has_test_marker(path):
    with open(path, "rb") as fh:
        return TEST_DEBUG_MARKER in fh.read()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def build(rel_dir, idf=None, lvgl=None, kit=None, min_app=None):
    problems, comps, tags, release, released = [], [], [], None, None
    for tag in sorted(d for d in os.listdir(rel_dir) if os.path.isdir(os.path.join(rel_dir, d))):
        for mname in MANIFESTS:
            mp = os.path.join(rel_dir, tag, mname)
            if not os.path.isfile(mp):
                continue
            tags.append({"tag": tag, "manifest": mname})
            with open(mp, encoding="utf-8") as fh:
                stanzas = parse_stanzas(fh.read())
            for st in stanzas:
                if "component" not in st:
                    release = release or st.get("release")
                    released = released or st.get("released")
                    continue
                fp = os.path.join(rel_dir, tag, st.get("file", ""))
                c = {"component": st["component"], "version": st.get("version"), "board": st.get("board", "any"), "chip": st.get("chip", "any"), "file": st.get("file"),
                     "tag": tag, "manifest": mname, "size": int(st["size"]) if st.get("size", "").isdigit() else None, "sha256": st.get("sha256"), "key": st.get("key")}
                for opt in ("type", "payload_size", "payload_sha256", "min_bootloader", "min_coreos", "catcall", "buses"):
                    if opt in st:
                        c[opt] = st[opt]
                if not os.path.isfile(fp):
                    problems.append("%s/%s names %s, which is not in the folder" % (tag, mname, st.get("file")))
                else:
                    if c["size"] is not None and os.path.getsize(fp) != c["size"]:
                        problems.append("%s: size %d, the manifest says %d" % (fp, os.path.getsize(fp), c["size"]))
                    if has_test_marker(fp):
                        problems.append("%s: is a TEST BUILD (debug access over USB): it must never be released" % fp)
                    if c["sha256"] and sha256_file(fp) != c["sha256"]:
                        problems.append("%s: sha256 differs from the manifest" % fp)
                comps.append(c)
    boards = {}
    for c in comps:
        b = c["board"]
        if b == "any":
            continue
        e = boards.setdefault(b, {"chip": c["chip"], "flash_mb": BOARD_DATA.get(b), "partitions": partitions(b)})
    idx = {"schema_version": SCHEMA_VERSION, "release": release, "released": released, "min_app_version": min_app,
           "toolchain": {k: v for k, v in (("esp_idf", idf), ("lvgl", lvgl), ("kit", kit)) if v}, "tags": tags, "boards": boards, "components": comps}
    return idx, problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("dir")
    ap.add_argument("--out")
    ap.add_argument("--idf")
    ap.add_argument("--lvgl")
    ap.add_argument("--kit")
    ap.add_argument("--min-app")
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args(argv)
    idx, problems = build(a.dir, a.idf, a.lvgl, a.kit, a.min_app)
    for p in problems:
        print("PROBLEM:", p, file=sys.stderr)
    if a.check:
        print("%d components, %d problem(s)" % (len(idx["components"]), len(problems)))
        return 1 if problems else 0
    if problems:
        return 1
    out = a.out or os.path.join(a.dir, "release.json")
    with open(out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(idx, fh, indent=1, sort_keys=True)
        fh.write("\n")
    print("wrote %s (%d components, %d boards)" % (out, len(idx["components"]), len(idx["boards"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
