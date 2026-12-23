#!/usr/bin/env python3
"""Builds the REAL LVGL, the real W10M theme and widgets and the OOBE pages for the host, and renders every page to PNG.
    python3 tools/lvgl_host/render.py        -> out/lvgl_host/*.png and oobe-real.png   (needs gcc; first build takes ~1 min)
"""
import glob, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "boot"))
import preview as pv

LVGL = os.path.join(ROOT, "PurrOS", "managed_components", "lvgl__lvgl")
MAIN = os.path.join(ROOT, "PurrOS", "main")
OUT = os.path.join(ROOT, "out", "lvgl_host")
OBJ = os.path.join(OUT, "obj")
os.makedirs(OBJ, exist_ok=True)

INC = ["-I", HERE, "-I", os.path.join(HERE, "stubs"), "-I", LVGL, "-I", os.path.join(LVGL, "src"), "-I", MAIN,
       "-I", os.path.join(ROOT, "PurrOS", "components", "coreos", "include"),
       "-I", os.path.join(ROOT, "PurrOS", "components", "kernel", "include")]
DEFS = ["-DLV_CONF_INCLUDE_SIMPLE", "-DLEGAL_PATH=\"%s\"" % os.path.join(ROOT, "OTA", "legal.txt")]
DEFS += os.environ.get("HOST_DEFS", "").split()          # e.g. HOST_DEFS=-DCONFIG_PURR_SHELL_ANDROID=1 renders the Froyo skin
if os.environ.get("HOST_OUT"):
    OUT = os.environ["HOST_OUT"]                              # keep a second look (the Froyo one) next to the first
    OBJ = os.path.join(OUT, "obj")
    os.makedirs(OBJ, exist_ok=True)

lv_src = [f for f in glob.glob(os.path.join(LVGL, "src", "**", "*.c"), recursive=True)
          if "/src/drivers/" not in f and "/src/libs/" not in f and "/src/osal/" not in f]
for extra in ("osal/lv_os_none.c", "osal/lv_os.c", "libs/bin_decoder/lv_bin_decoder.c"):
    lv_src.append(os.path.join(LVGL, "src", extra))
# The firmware sources are compiled from copies, so that their quoted includes (commands.h, purr_ui_service.h...) are found
# in stubs/ first and not in main/ next to the original file.
import shutil
SRCCOPY = os.path.join(OUT, "src")
os.makedirs(SRCCOPY, exist_ok=True)
mine = [os.path.join(HERE, "host_render.c"), os.path.join(HERE, "stubs.c"),
        os.path.join(ROOT, "PurrOS", "components", "coreos", "src", "purr_reason.c")]
for n in ("purr_oobe.c", "purr_ui_theme.c", "purr_ui_widgets.c"):
    shutil.copyfile(os.path.join(MAIN, n), os.path.join(SRCCOPY, n))
    mine.append(os.path.join(SRCCOPY, n))
# render a real app through the real app painter: -DHOST_APP_DEVICES (app_devices.inc) or -DHOST_APP_STORE (app_store.inc)
APP_STORE = any("HOST_APP_STORE" in d for d in DEFS)
APP_MODE = APP_STORE or any("HOST_APP_DEVICES" in d for d in DEFS)
if APP_MODE:
    shutil.copyfile(os.path.join(MAIN, "purr_catrt_ui.c"), os.path.join(SRCCOPY, "purr_catrt_ui.c"))
    mine.append(os.path.join(SRCCOPY, "purr_catrt_ui.c"))
    if APP_STORE:
        core = os.path.join(ROOT, "PurrOS", "components", "coreos", "src")
        mine += [os.path.join(ROOT, "Apps", "store", "store.c")] + [os.path.join(core, n) for n in ("purr_repo.c", "purr_perm.c", "purr_util.c")]
    else:
        mine.append(os.path.join(ROOT, "Apps", "devices", "devices.c"))

def build(src):
    obj = os.path.join(OBJ, src.replace("/", "_") + ".o")
    if os.path.exists(obj) and os.path.getmtime(obj) >= os.path.getmtime(src) and src not in mine:
        return obj, None
    flags = ["-std=gnu11", "-O1", "-w"] if src not in mine else ["-std=gnu11", "-O1", "-Wall", "-Wno-unused-function", "-Wno-incompatible-pointer-types"]
    r = subprocess.run(["gcc"] + flags + DEFS + INC + ["-c", src, "-o", obj], capture_output=True, text=True)
    return obj, (r.stdout + r.stderr) if r.returncode else None

with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
    results = list(ex.map(build, lv_src + mine))
bad = [(o, e) for o, e in results if e]
if bad:
    for o, e in bad[:3]:
        print(o, "\n", e[:3000])
    sys.exit("build failed")
exe = os.path.join(OUT, "host_render")
r = subprocess.run(["gcc", "-o", exe] + [o for o, _ in results] + ["-lm"], capture_output=True, text=True)
if r.returncode:
    sys.exit(r.stderr[:3000])
subprocess.run([exe, os.path.join(OUT, "")], check=True)

def ppm(path):
    data = open(path, "rb").read()
    head, rest = data.split(b"\n255\n", 1)
    w, h = map(int, head.split(b"\n")[1].split())
    return w, h, [[tuple(rest[(y * w + x) * 3:(y * w + x) * 3 + 3]) for x in range(w)] for y in range(h)]

if APP_MODE:                                                  # one picture per page and a sheet of them
    frames = sorted(glob.glob(os.path.join(OUT, "app-*.ppm")), key=os.path.getmtime)
    cells = []
    for f in frames:
        w, h, px = ppm(f)
        sc = [[p for p in row for _ in range(2)] for row in px for _ in range(2)]
        pv.png(f[:-4] + ".png", sc, w * 2, h * 2)
        cells.append((os.path.basename(f)[4:-4], w, h, px))
    cw, ch, gap, lab = cells[0][1], cells[0][2], 8, 14
    mw, mh = 4 * cw + 5 * gap, ((len(cells) + 3) // 4) * (ch + lab + gap) + gap
    mont = [[(60, 60, 60)] * mw for _ in range(mh)]
    for n, (cap, w, h, px) in enumerate(cells):
        ox, oy = gap + (n % 4) * (cw + gap), gap + (n // 4) * (ch + lab + gap) + lab
        for y, row in enumerate(px):
            mont[oy + y][ox:ox + cw] = row
        for i, chh in enumerate(cap):
            for r8 in range(8):
                for c8 in range(8):
                    if pv.FONT[ord(chh) - 32][r8] & (0x80 >> c8):
                        mont[oy - lab + 3 + r8][ox + i * 8 + c8] = (240, 240, 240)
    sheet = os.environ.get("HOST_SHEET", "app-devices.png")
    pv.png(os.path.join(OUT, sheet), mont, mw, mh)
    print("wrote", os.path.join(OUT, sheet))
    sys.exit(0)

names = [("loader-dev-0", "D1  RECOVERY, dev server allowed: looking"), ("loader-dev-1", "D2  verified, ready to use it"), ("loader-first", "0  RECOVERY: first run, nothing installed"), ("loader-0", "1  RECOVERY: what went wrong (from the bootloader)"), ("loader-1", "2  RECOVERY: Wi-Fi"),
         ("loader-2", "3  RECOVERY: the legal stuff & cool people (a text file)"), ("loader-3", "4  RECOVERY: restoring"),
         ("first-0", "5  FIRST BOOT: pick a colour"), ("first-1", "6  FIRST BOOT: account"),
         ("first-2", "7  FIRST BOOT: date and time"), ("first-3", "8  FIRST BOOT: done")]
names = [(slug, cap) for slug, cap in names if os.path.exists(os.path.join(OUT, slug + ".ppm"))]          # the Holo run has no first-N frames (its first run is the holo-N ones below)
SC, gap, cap_h = 2, 10, 22
shots = []
for slug, cap in names:
    w, h, px = ppm(os.path.join(OUT, slug + ".ppm"))
    scaled = [[p for p in row for _ in range(SC)] for row in px for _ in range(SC)]
    pv.png(os.path.join(OUT, slug + ".png"), scaled, w * SC, h * SC)
    shots.append((cap, scaled, w * SC, h * SC))
cw, ch = shots[0][2], shots[0][3]
rows = (len(shots) + 1) // 2
mw, mh = 2 * cw + 3 * gap, rows * (ch + cap_h) + (rows + 1) * gap
mont = [[(24, 24, 24)] * mw for _ in range(mh)]
for n, (cap, sc, _, _) in enumerate(shots):
    ox, oy = gap + (n % 2) * (cw + gap), gap + (n // 2) * (ch + cap_h + gap) + cap_h
    for y, row in enumerate(sc):
        mont[oy + y][ox:ox + cw] = row
    for i, chh in enumerate(cap):
        g = pv.FONT[ord(chh) - 32]
        for r in range(8):
            for c in range(8):
                if g[r] & (0x80 >> c):
                    mont[oy - cap_h + 8 + r][ox + i * 8 + c] = (230, 230, 230)
pv.png(os.path.join(OUT, "oobe-real.png"), mont, mw, mh)
print("wrote", os.path.join(OUT, "oobe-real.png"))
for f in sorted(glob.glob(os.path.join(OUT, "froyo-*.ppm"))):        # the Froyo skin's first run (HOST_DEFS=-DCONFIG_PURR_SHELL_ANDROID=1), one picture each
    w, h, px = ppm(f)
    scaled = [[p for p in row for _ in range(SC)] for row in px for _ in range(SC)]
    pv.png(f[:-4] + ".png", scaled, w * SC, h * SC)


holo = [("holo-0", "1 of 6  Welcome"), ("holo-1", "2 of 6  Wi-Fi"), ("holo-2", "3 of 6  Licence (the connection test)"), ("holo-3", "4 of 6  Account (the install runs behind)"), ("holo-4", "5 of 6  Look and time"), ("holo-5", "6 of 6  Done")]
holo = [(s_, c_) for s_, c_ in holo if os.path.exists(os.path.join(OUT, s_ + ".ppm"))]
mock = [("mock-settings-a", "Settings (4.4.4 order): top"), ("mock-settings-b", "Settings: scrolled"), ("mock-settings-c", "Settings: scrolled"), ("mock-settings-d", "Settings: the end"), ("mock-personal", "Personalization"), ("mock-appearance", "Appearance"), ("mock-shells", "Shells and themes"), ("mock-updates", "Updates (the channel)"), ("mock-msg-list", "Messages: conversations"), ("mock-msg-thread", "Messages: a thread")]
mock = [(s_, c_) for s_, c_ in mock if os.path.exists(os.path.join(OUT, s_ + ".ppm"))]
for holo, sheet in ((holo, "oobe-holo.png"), (mock, "mock-holo.png")):
    if holo:                                                              # the built-in Holo shell's first run: HOST_DEFS=-DCONFIG_PURR_SHELL_HOLO=1
        shots = []
        for slug, cap in holo:
            w, h, px = ppm(os.path.join(OUT, slug + ".ppm"))
            scaled = [[p for p in row for _ in range(SC)] for row in px for _ in range(SC)]
            pv.png(os.path.join(OUT, slug + ".png"), scaled, w * SC, h * SC)
            shots.append((cap, scaled, w * SC, h * SC))
        cw, ch = shots[0][2], shots[0][3]
        rows = (len(shots) + 1) // 2
        mw, mh = 2 * cw + 3 * gap, rows * (ch + cap_h) + (rows + 1) * gap
        mont = [[(24, 24, 24)] * mw for _ in range(mh)]
        for n, (cap, sc, _, _) in enumerate(shots):
            ox, oy = gap + (n % 2) * (cw + gap), gap + (n // 2) * (ch + cap_h + gap) + cap_h
            for y, row in enumerate(sc):
                mont[oy + y][ox:ox + cw] = row
            for i, chh in enumerate(cap):
                g = pv.FONT[ord(chh) - 32]
                for r_ in range(8):
                    for c in range(8):
                        if g[r_] & (0x80 >> c):
                            mont[oy - cap_h + 8 + r_][ox + i * 8 + c] = (230, 230, 230)
        pv.png(os.path.join(OUT, sheet), mont, mw, mh)
        print("wrote", os.path.join(OUT, sheet))
