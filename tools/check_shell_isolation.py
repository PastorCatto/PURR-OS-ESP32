#!/usr/bin/env python3
"""check_shell_isolation.py: who reaches into a shell that is not theirs (plan1.md D19).

Shell families own their files: android = purr_android*, w10m = purr_w10m*, type = purr_tp*, wheel = purr_wh*, ipod = purr_ipod*.
Rules: a shell file may include only its own family's headers plus shared ones; a shared file (everything else in PurrOS/main) may include no shell's
private header. Prints each violation; exit 1 if any (use --report to always exit 0 while the work is under way)."""
import os, re, sys

MAIN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "PurrOS", "main")
FAM = {"android": "purr_android", "w10m": "purr_w10m", "type": "purr_tp", "wheel": "purr_wh", "ipod": "purr_ipod"}
# headers a shell may expose to shared code on purpose (the contract itself), not private ones
SHARED_OK = {"purr_ipod.h", "purr_w10m.h", "purr_android.h", "purr_shell.h", "purr_shell_abi.h", "purr_shell_names.h"}

def family(name):
    for f, p in FAM.items():
        if name.startswith(p):
            return f
    return None

def main():
    bad = []
    inc = re.compile(r'^\s*#\s*include\s+"([^"]+)"')
    for root, _, files in os.walk(MAIN):
        if "shell_modules" in root or "ipodfonts" in root:
            continue
        for fn in sorted(files):
            if not fn.endswith((".c", ".h")):
                continue
            mine = family(fn)
            for n, line in enumerate(open(os.path.join(root, fn), errors="replace"), 1):
                m = inc.match(line)
                if not m:
                    continue
                h = os.path.basename(m.group(1))
                theirs = family(h)
                if theirs is None or h in SHARED_OK or theirs == mine:
                    continue
                bad.append((fn, n, h, "shared code includes a shell's private header" if mine is None else "%s shell includes the %s shell" % (mine, theirs)))
    for fn, n, h, why in bad:
        print("%s:%d: %s (%s)" % (fn, n, h, why))
    print("%d violation(s)" % len(bad))
    return 0 if (not bad or "--report" in sys.argv) else 1

if __name__ == "__main__":
    sys.exit(main())
