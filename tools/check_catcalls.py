#!/usr/bin/env python3
"""Compares spec/catcalls.toml with the code: every name catcall_get() hands out is in the table, every table row is in the code, and each listed permission is used by the file that
implements the catcall. Prints the catcalls that have no permission (the hardening questions of plan1.md D12) and exits 1 on a mismatch.

    python3 tools/check_catcalls.py
"""
import os
import re
import sys
import tomllib

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
MAIN = os.path.join(ROOT, "PurrOS", "main")


def main():
    with open(os.path.join(ROOT, "spec", "catcalls.toml"), "rb") as fh:
        rows = tomllib.load(fh)["catcall"]
    code = open(os.path.join(MAIN, "purr_catrt.c"), encoding="utf-8").read()
    start = code.index("static const void *catcall_get(const char *name, uint32_t min_version)\n{")
    names = set(re.findall(r'strcmp\(name, "(\w+)"\)', code[start:code.index("/* ---", start)]))
    table = {r["name"]: r for r in rows}
    bad = []
    for n in sorted(names - set(table)):
        bad.append("catcall %r is handed out by catcall_get but is not in spec/catcalls.toml" % n)
    for n in sorted(set(table) - names):
        bad.append("spec/catcalls.toml lists %r, which catcall_get does not hand out" % n)
    for r in rows:
        if r["permissions"]:
            text = "".join(open(os.path.join(MAIN, f), encoding="utf-8", errors="replace").read() for f in r["files"])
            for p in r["permissions"]:
                if p not in text:
                    bad.append("%s: %s is not used by %s" % (r["name"], p, ", ".join(r["files"])))
        elif "open_because" not in r:
            bad.append("%s has no permission and no open_because" % r["name"])
    print("%-10s %-48s %s" % ("catcall", "permissions", "guard"))
    for r in rows:
        g = r["permissions"] or ["(none) " + r.get("open_because", "")[:60]]
        print("%-10s %-48s %s%s" % (r["name"], ", ".join(r["permissions"]) or "-", "kind=" + r["kind"] + " " if "kind" in r else "", "admin only" if r.get("admin_only") else ("" if r["permissions"] else g[0])))
    for b in bad:
        print("PROBLEM:", b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
