#!/usr/bin/env python3
"""Reads the built-in command table (PurrOS/main/commands.c, s_cmds) and reports, per command, where its handler is and whether the handler checks for an administrator.

    python3 tools/check_commands.py            print the table; exit 1 when a command that says "(admin)" in its help has no admin check in its handler
    python3 tools/check_commands.py --json     the same as JSON (for the companion app's console and for the D15 registry work)

A first, text-level version of the D15 check (plan1.md): the registry will declare each command's role and this script becomes a table check.
"""
import json
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
MAIN = os.path.join(ROOT, "PurrOS", "main")
ADMIN = re.compile(r"require_admin|purr_login_is_root|is_admin|purr_catrt_perm_gate|PURR_ROLE_|need_admin|admin_ok")


def body(text, name):
    m = re.search(r"^(?:static\s+)?int\s+%s\s*\([^)]*\)\s*\n?\{" % re.escape(name), text, re.M)
    if not m:
        return None
    i, d = m.end() - 1, 0
    while i < len(text):
        d += text[i] == "{"
        d -= text[i] == "}"
        if d == 0:
            return text[m.start():i + 1]
        i += 1
    return None


def main():
    texts = {f: open(os.path.join(MAIN, f), encoding="utf-8", errors="replace").read() for f in os.listdir(MAIN) if f.endswith(".c")}
    src = texts["commands.c"]
    table = src[src.index("static const purr_cmd_t s_cmds[]"):]
    table = table[:table.index("};")]
    rows, cond = [], []
    for line in table.splitlines():
        t = line.strip()
        if t.startswith("#if"):
            cond.append(t[3:].strip())
        elif t.startswith("#endif"):
            cond.pop() if cond else None
        m = re.match(r'\{"([^"]+)",\s*"((?:[^"\\]|\\.)*)",\s*(\w+)\}', t)
        if not m:
            m2 = re.match(r'\{"([^"]+)",\s*"((?:[^"\\]|\\.)*)",\s*$', t)
            continue
        rows.append({"name": m.group(1), "help": m.group(2), "handler": m.group(3), "when": " && ".join(cond)})
    for r in rows:
        r["file"], r["checks_admin"] = None, None
        for f, t in texts.items():
            b = body(t, r["handler"])
            if b:
                r["file"], r["checks_admin"] = f, bool(ADMIN.search(b))
                break
    bad = [r for r in rows if "(admin" in r["help"] and r["checks_admin"] is False]
    m = re.search(r's_admin_cmds\[\]\s*=\s*\{([^}]*)\}', src)
    listed = re.findall(r'"([^"]+)"', m.group(1)) if m else []
    by = {r["name"]: r for r in rows}
    for n in listed:                                  # a name in the admin list must be a real command whose handler also checks inside
        if n not in by or by[n]["checks_admin"] is not True:
            bad.append({"name": n, "handler": by[n]["handler"] if n in by else "-", "help": "(admin list)"})
    if "--json" in sys.argv:
        print(json.dumps(rows, indent=1))
    else:
        for r in rows:
            print("%-16s %-22s %-24s admin-check:%-5s %s" % (r["name"], r["handler"], r["file"] or "?", {True: "yes", False: "no", None: "?"}[r["checks_admin"]], r["when"]))
        for r in bad:
            print("PROBLEM: %s says (admin) but %s has no admin check" % (r["name"], r["handler"]))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
