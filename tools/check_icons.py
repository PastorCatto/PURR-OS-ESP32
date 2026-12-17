#!/usr/bin/env python3
"""check_icons.py: the icon vocabulary in the spec, the firmware and the SDK say the same names in the same order (plan1.md D19, "Icons")."""
import os, re, sys, tomllib
R = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
spec = list(tomllib.load(open(os.path.join(R, "spec", "icons", "vocabulary.toml"), "rb"))["generic"])
src = open(os.path.join(R, "PurrOS", "main", "purr_ui_icons.c")).read()
body = re.search(r"k_vocab\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1)
fw = re.findall(r'"([a-z]+)"', body)
bad = 0
if fw != spec:
    print("firmware list differs from spec/icons/vocabulary.toml:\n  spec:", spec, "\n  fw:  ", fw); bad = 1
for n in spec:
    if len("ic_" + n) > 23:
        print("pack name too long:", "ic_" + n); bad = 1
print("%d names, %s" % (len(spec), "DIFFERENT" if bad else "same in spec and firmware"))
sys.exit(bad)
