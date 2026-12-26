#!/usr/bin/env python3
"""holo_pack.py: makes the picture pack of the 4.4-style shell (UI/holo-pack/, packed into the kernel by main/CMakeLists.txt with `purrstrap uiassets build`).

The official 4.4.4 pictures of UI/holo-assets are 72 to 167 px, drawn for 2x screens. The shell draws at 0.75 px per dp (the T-Deck Plus at 1x), so every picture is
reduced here to the size it is shown at, once, and kept as PNG (the packer has no Pillow): an app icon is 48 dp = 36 px, a navigation key glyph is cropped to its pixels,
and so on. The scales above 1x draw these pictures larger (LVGL image zoom). The pack names are the shell's own vocabulary: ic_<generic icon name> (spec/icons/vocabulary.toml),
nav_*, st_*, qs_*, shade_*, home_*.

    python3 tools/holo_pack.py          # writes UI/holo-pack/*.png
    python3 tools/holo_pack.py --hd     # writes UI/holo-pack-hd/*.png: the same at 1.5 px per dp (PURR Studio's screen)
    python3 tools/holo_pack.py --check  # 0 when the files match what the script makes

This is a build-time step for the maintainers; it needs Pillow. Nothing here is signed or secret.
"""
import os
import sys

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "UI", "holo-assets")
OUT = os.path.join(ROOT, "UI", "holo-pack")

APP = 36                                    # 48 dp at 0.75 px/dp
# generic name -> source picture (UI/holo-assets). Left out of the pack, so the lookup falls back to ic_app: maps (no official picture) and camera, video, browser and terminal (no app of
# this name exists yet; the kernel slot has no room for four pictures nobody opens: 15 KB). Add them here when the app does.
ICONS = {
    "app": "app_generic", "settings": "app_settings", "files": "app_files", "messages": "app_messages", "contacts": "app_contacts",
    "photos": "app_photos", "music": "app_music",
    "store": "app_store", "devices": "app_devices", "network": "app_network", "notes": "app_notes", "clock": "app_clock",
    "calculator": "app_calculator", "games": "app_games", "tools": "app_tools",
}
# pack name -> (source, width px or None, height px or None, crop to the pixels that are drawn)
OTHERS = {
    "home_allapps": ("home_allapps", 30, 30, True),
    "home_search": ("home_search", 18, 18, False),
    "st_signal": ("st_signal", 15, 14, False),
    "st_wifi": ("st_wifi", 15, 14, False),
    "nav_back": ("nav_back", 60, 36, True), "nav_home": ("nav_home", 60, 36, True), "nav_recent": ("nav_recent", 60, 36, True),
    "nav_back_land": ("nav_back_land", 36, 60, True), "nav_home_land": ("nav_home_land", 36, 60, True), "nav_recent_land": ("nav_recent_land", 36, 60, True),
    "qs_wifi": ("qs_wifi", 24, 24, False), "qs_bluetooth": ("qs_bluetooth", 24, 24, False), "qs_airplane": ("qs_airplane", 24, 24, False),
    "qs_location": ("qs_location", 24, 24, False), "qs_rotate": ("qs_rotate", 24, 24, False), "qs_brightness": ("qs_brightness", 24, 24, False),
    "qs_settings": ("qs_settings", 24, 24, False),
    "shade_clear": ("shade_clear", 20, 20, False), "shade_settings": ("shade_settings", 20, 20, False), "shade_quick": ("shade_quick", 20, 20, False),
}


def make(src, w, h, crop):
    im = Image.open(os.path.join(SRC, src + ".png")).convert("RGBA")
    im = im.resize((w, h), Image.LANCZOS)
    if crop:
        box = im.getchannel("A").point(lambda a: 255 if a > 24 else 0).getbbox()
        if box:
            im = im.crop(box)
    return im


def all_images(f=1.0):
    for g, s in ICONS.items():
        yield "ic_" + g, make(s, round(APP * f), round(APP * f), False)
    for n, (s, w, h, c) in OTHERS.items():
        yield n, make(s, round(w * f), round(h * f), c)


def main():
    check = "--check" in sys.argv
    hd = "--hd" in sys.argv
    out = OUT + "-hd" if hd else OUT
    os.makedirs(out, exist_ok=True)
    bad = total = 0
    for name, im in all_images(1.5 / 0.75 if hd else 1.0):
        path = os.path.join(out, name + ".png")
        total += im.width * im.height * 3
        if check:
            if not os.path.exists(path) or Image.open(path).convert("RGBA").tobytes() != im.tobytes():
                bad += 1
                print("DIFFERENT", name)
        else:
            im.save(path, optimize=True)
    print("%s: %d pictures, %d bytes in the pack%s" % ("checked" if check else "wrote", len(list(all_images())), total, (", %d different" % bad) if check else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
