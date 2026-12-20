#!/usr/bin/env python3
"""ram_budget.py: the internal-RAM budget of one build, from its link map (plan1.md D23 item 8, plan6.md "Internal RAM audit").

    python3 tools/ram_budget.py <build dir> [--board NAME] [--top N] [--budget spec/ram_budget.toml]

Prints the biggest objects by fast-RAM data+bss and the static D/IRAM use, and exits 1 when an object is over its limit or
the whole image is over the board's ceiling. Needs the IDF environment (esp_idf_size)."""
import argparse
import json
import os
import subprocess
import sys
import tomllib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def size_json(build, extra):
    mp = os.path.join(build, "purros.map")
    if not os.path.exists(mp):
        sys.exit("no purros.map in %s" % build)
    out = subprocess.run([sys.executable, "-m", "esp_idf_size", "--format", "json"] + extra + [mp], capture_output=True, text=True)
    if out.returncode != 0:
        sys.exit("esp_idf_size failed: %s" % out.stderr.strip()[:300])
    return json.loads(out.stdout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build")
    ap.add_argument("--board")
    ap.add_argument("--top", type=int, default=12)
    ap.add_argument("--budget", default=os.path.join(ROOT, "spec", "ram_budget.toml"))
    a = ap.parse_args()
    board = a.board or os.path.basename(os.path.normpath(a.build)).replace("f_", "")
    with open(a.budget, "rb") as f:
        bud = tomllib.load(f)
    files = size_json(a.build, ["--files"])
    rows = []
    for name, v in files.items():
        n = v.get(".dram0.bss", 0) + v.get(".dram0.data", 0)
        if n:
            rows.append((n, name))
    rows.sort(reverse=True)
    total_json = size_json(a.build, [])
    stat = None
    for key in ("used_stat_dram_iram", "used_stat_d_iram"):
        if key in total_json:
            stat = total_json[key]
    if stat is None:
        txt = subprocess.run([sys.executable, "-m", "esp_idf_size", os.path.join(a.build, "purros.map")], capture_output=True, text=True).stdout
        for line in txt.splitlines():
            if line.startswith("Used stat D/IRAM"):
                stat = int(line.split(":")[1].split()[0])
    dflt = bud.get("default_per_object", 10240)
    limits = dict(bud.get("objects", {}))
    limits.update(bud.get("boards", {}).get(board, {}).get("objects", {}))
    bad = 0
    print("%s: static fast RAM by object (data+bss), biggest %d" % (board, a.top))
    for n, name in rows[: a.top]:
        lim = limits.get(name, dflt)
        flag = "  OVER %d" % lim if n > lim else ""
        bad += 1 if flag else 0
        print("  %7d  %s%s" % (n, name, flag))
    for n, name in rows[a.top:]:
        if n > limits.get(name, dflt):
            print("  %7d  %s  OVER %d" % (n, name, limits.get(name, dflt)))
            bad += 1
    ceil = bud.get("boards", {}).get(board, {}).get("static_dram_iram_max")
    if stat is not None:
        line = "static D/IRAM %d bytes" % stat
        if ceil:
            line += " (ceiling %d%s)" % (ceil, ", OVER" if stat > ceil else "")
            bad += 1 if stat > ceil else 0
        print(line)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
