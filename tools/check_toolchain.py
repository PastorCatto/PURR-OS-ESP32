#!/usr/bin/env python3
"""Checks spec/toolchain.toml against the places that also name a toolchain version: sdk/purrsdk/source.py (IDF_VERSION) and PurrOS/main/idf_component.yml (idf range, lvgl range). Exit 1 on a difference."""
import os, re, sys
try:
    import tomllib
except ImportError:
    tomllib = None
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def rd(p):
    with open(os.path.join(ROOT, p), encoding="utf-8") as f:
        return f.read()


def main():
    if tomllib is None:
        print("needs Python 3.11 for tomllib"); return 2
    t = tomllib.loads(rd("spec/toolchain.toml"))
    bad = []
    m = re.search(r'^IDF_VERSION\s*=\s*"([^"]+)"', rd("sdk/purrsdk/source.py"), re.M)
    if not m or m.group(1) != t["esp_idf"]["version"]:
        bad.append("sdk/purrsdk/source.py IDF_VERSION %s != %s" % (m and m.group(1), t["esp_idf"]["version"]))
    y = rd("PurrOS/main/idf_component.yml")
    m = re.search(r'idf:\s*\n\s*version:\s*"([^"]+)"', y)
    if not m or m.group(1) != t["esp_idf"]["manager_range"]:
        bad.append("idf_component.yml idf range %s != %s" % (m and m.group(1), t["esp_idf"]["manager_range"]))
    m = re.search(r'lvgl/lvgl:\s*\n\s*version:\s*"([^"]+)"', y)
    if not m or m.group(1) != t["lvgl"]["range"]:
        bad.append("idf_component.yml lvgl range %s != %s" % (m and m.group(1), t["lvgl"]["range"]))
    for b in bad:
        print("DIFFERS:", b)
    print("toolchain: %d difference(s)" % len(bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
