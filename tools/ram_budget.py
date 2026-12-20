#!/usr/bin/env python3
"""ram_budget.py: the internal-RAM and flash budget of one build, from its link map (plan1.md D23 item 8, D25, plan6.md "Internal RAM audit").

    python3 tools/ram_budget.py <build dir> [--board NAME] [--top N] [--budget spec/ram_budget.toml] [--write-flash-baseline]

Prints the biggest objects by fast-RAM data+bss and the static D/IRAM use, then the flash use of the image and of each component (library), and exits 1 when an
object is over its limit, the image is over the board's ceilings, or a component grew past its limit in [boards.<board>.flash]. --write-flash-baseline prints a
[boards.<board>.flash] table from this build (the limit of each component is its size plus 3%, rounded up to 1 KB) to paste into the budget file after a deliberate
change. Needs the IDF environment (esp_idf_size)."""
import argparse
import json
import os
import subprocess
import sys
import tomllib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
POOL = "libesp_app_format.a"        # see flash_report()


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
    ap.add_argument("--write-flash-baseline", action="store_true")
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
    bad += flash_report(a, board, bud)
    sys.exit(1 if bad else 0)


def flash_report(a, board, bud):
    """The flash side: the image size against the slot, and every component against its limit. Returns the number of problems."""
    arch = size_json(a.build, ["--archives"])
    comps = sorted(((v.get("flash_total", 0), n) for n, v in arch.items() if v.get("flash_total", 0)), reverse=True)
    tot = size_json(a.build, [])
    image = tot.get("total_size")
    if a.write_flash_baseline:
        print("\n[boards.%s.flash.components]" % board)
        for n, name in comps:
            if n >= 2048:
                print('"%s" = %d' % (name, -(-int(n * 1.03) // 1024) * 1024))
        return 0
    # The linker books every merged string literal (log and assert text) to the first object that has one, which is esp_app_format's: that library is the string pool, its
    # size moves with the optimisation level and is not a component to limit. The image total covers it.
    comps = [(n, name) for n, name in comps if name != POOL]
    fb = bud.get("boards", {}).get(board, {}).get("flash", {})
    comp_lim = fb.get("components", {})
    bad = 0
    print("flash: image %s bytes" % image, end="")
    if fb.get("image_max") and image:
        over = image > fb["image_max"]
        print(" (limit %d, %d free%s)" % (fb["image_max"], fb["image_max"] - image, ", OVER" if over else ""), end="")
        bad += 1 if over else 0
    print("; biggest components:")
    for n, name in comps[:10]:
        lim = comp_lim.get(name)
        over = lim is not None and n > lim
        bad += 1 if over else 0
        print("  %8d  %s%s" % (n, name, "" if lim is None else "  (limit %d%s)" % (lim, ", OVER" if over else "")))
    for n, name in comps[10:]:
        lim = comp_lim.get(name)
        if lim is not None and n > lim:
            print("  %8d  %s  OVER %d" % (n, name, lim))
            bad += 1
    return bad


if __name__ == "__main__":
    main()
