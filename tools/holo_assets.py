#!/usr/bin/env python3
"""holo_assets.py: pulls the official Android 4.4.4 icons for the 4.4-style shell (plan1.md D20) into UI/holo-assets/.

    python3 tools/holo_assets.py            fetch (needs the network), write the PNGs and UI/holo-assets/MANIFEST.toml
    python3 tools/holo_assets.py --check    re-fetch and compare every file's sha256 with the manifest

Owner decision, 2026-12-17: "pull in official Android icons, like what we did with Froyo". These are the Android Open Source Project's own
pictures, Apache License 2.0 (UI/holo-assets/NOTICE, THIRD_PARTY.md). Tag android-4.4.4_r2. Source: gitiles res archives of the app or SystemUI.
Icons come from the 4.4.4 source (apps, SystemUI, Launcher3, the development tree samples) and, for the terminal only, from the Apache 2.0 Android Terminal Emulator project
(jackpal, tag v1.0.60). Where 4.4.4 has no launcher icon for a vocabulary name, the closest official one is taken (see "what"). Some of these pictures contain the Android
robot (Market bag, terminal): Google's robot is licensed CC BY 3.0, notice in NOTICE. The real Google Play / Market app icon is proprietary and is NOT used.
"""
import base64, hashlib, io, os, sys, tarfile, urllib.request

TAG = "android-4.4.4_r2"
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "UI", "holo-assets")

def base(repo):
    if repo == "SystemUI":
        return "https://android.googlesource.com/platform/frameworks/base/+archive/refs/tags/%s/packages/SystemUI/res.tar.gz" % TAG
    return "https://android.googlesource.com/platform/packages/apps/%s/+archive/refs/tags/%s/res.tar.gz" % (repo, TAG)

# (our name, repo, path in res/, what it is)
PICK = [
 ("app_messages",   "Mms",         "mipmap-xhdpi/ic_launcher_smsmms.png",          "launcher icon, messages (96 px)"),
 ("app_contacts",   "Mms",         "mipmap-xhdpi/ic_launcher_contacts.png",        "launcher icon, contacts (96 px; it lives in the Messaging app's resources)"),
 ("app_photos",     "Gallery2",    "mipmap-xhdpi/ic_launcher_gallery.png",         "launcher icon, gallery (96 px)"),
 ("app_camera",     "Camera2",     "mipmap-xhdpi/ic_launcher_camera.png",          "launcher icon, camera (96 px)"),
 ("app_video",      "Camera2",     "mipmap-hdpi/ic_launcher_video_camera.png",     "launcher icon, camcorder (72 px; no xhdpi in the source)"),
 ("app_settings",   "Settings",    "mipmap-xhdpi/ic_launcher_settings.png",        "launcher icon, settings (96 px)"),
 ("app_calculator", "Calculator",  "mipmap-xhdpi/ic_launcher_calculator.png",      "launcher icon, calculator (96 px)"),
 ("app_clock",      "DeskClock",   "mipmap-xhdpi/ic_launcher_alarmclock.png",      "launcher icon, clock (96 px)"),
 ("app_browser",    "Browser",     "mipmap-xhdpi/ic_launcher_browser.png",         "launcher icon, browser (96 px)"),
 ("nav_back",       "SystemUI",    "drawable-xhdpi/ic_sysbar_back.png",            "navigation key Back (160x96 px = 80x48 dp)"),
 ("nav_home",       "SystemUI",    "drawable-xhdpi/ic_sysbar_home.png",            "navigation key Home"),
 ("nav_recent",     "SystemUI",    "drawable-xhdpi/ic_sysbar_recent.png",          "navigation key Recents"),
 ("nav_back_land", "SystemUI",    "drawable-xhdpi/ic_sysbar_back_land.png",       "navigation key Back, bar at the side"),
 ("nav_home_land", "SystemUI",    "drawable-xhdpi/ic_sysbar_home_land.png",       "navigation key Home, bar at the side"),
 ("nav_recent_land","SystemUI",   "drawable-xhdpi/ic_sysbar_recent_land.png",     "navigation key Recents, bar at the side"),
 ("nav_menu",       "SystemUI",    "drawable-xhdpi/ic_sysbar_menu.png",            "navigation key Menu (overflow)"),
 ("st_signal",      "SystemUI",    "drawable-xhdpi/stat_sys_signal_4_fully.png",   "status bar: signal, full"),
 ("st_wifi",        "SystemUI",    "drawable-xhdpi/stat_sys_wifi_signal_4_fully.png", "status bar: Wi-Fi, full"),
 ("qs_wifi",        "SystemUI",    "drawable-xhdpi/ic_qs_wifi_full_4.png",         "quick settings tile: Wi-Fi"),
 ("qs_bluetooth",   "SystemUI",    "drawable-xhdpi/ic_qs_bluetooth_on.png",        "quick settings tile: Bluetooth"),
 ("qs_airplane",    "SystemUI",    "drawable-xhdpi/ic_qs_airplane_on.png",         "quick settings tile: airplane mode"),
 ("qs_location",    "SystemUI",    "drawable-xhdpi/ic_qs_location_on.png",         "quick settings tile: location"),
 ("qs_rotate",      "SystemUI",    "drawable-xhdpi/ic_qs_auto_rotate.png",         "quick settings tile: rotation"),
 ("qs_brightness",  "SystemUI",    "drawable-xhdpi/ic_qs_brightness_auto_on.png",  "quick settings tile: brightness"),
 ("qs_settings",    "SystemUI",    "drawable-xhdpi/ic_qs_settings.png",            "quick settings tile: settings"),
 ("shade_clear",    "SystemUI",    "drawable-xhdpi/ic_notify_clear_normal.png",    "shade header: clear all"),
 ("shade_settings", "SystemUI",    "drawable-xhdpi/ic_notify_settings_normal.png", "shade header: settings"),
 ("shade_quick",    "SystemUI",    "drawable-xhdpi/ic_notify_quicksettings_normal.png", "shade header: quick settings"),
 ("home_allapps",   "Launcher3",   "drawable-xhdpi/ic_allapps.png",                "home: the all-apps key"),
 ("home_search",    "Launcher3",   "drawable-xhdpi/ic_home_search_normal_holo.png","home: the search magnifier"),
 ("home_dot_on",    "Launcher3",   "drawable-xhdpi/ic_pageindicator_current.png",  "home: page dot, current"),
 ("home_dot_off",   "Launcher3",   "drawable-xhdpi/ic_pageindicator_default.png",  "home: page dot"),
 ("app_notes",      "file:development",                        "samples/NotePad/res/drawable-hdpi/app_notes.png",  "notebook icon of the NotePad sample app (72 px); 4.4.4 has no Notes app in the open source"),
 ("app_music",      "file:packages/apps/Music",                "res/drawable-hdpi/app_music.png",                  "speaker icon of the Music app (72 px; the 4.4.4 Music app has no launcher mipmap, this is its app icon)"),
 ("app_files",      "file:packages/providers/DownloadProvider", "ui/res/mipmap-xhdpi/ic_launcher_download.png",      "the Downloads app icon (96 px): the nearest official launcher icon for a file manager"),
 ("app_store",      "file:packages/apps/Launcher3",            "res/drawable-xhdpi/ic_launcher_market_holo.png",   "the Market bag the 4.4 launcher draws for its 'get more apps' button (64 px); it contains the Android robot (CC BY 3.0)"),
 ("app_tools",      "file:development",                        "apps/Development/res/mipmap-hdpi/ic_launcher_devtools.png", "the Dev Tools gear of the development apps (72 px), as in internal builds"),
 ("app_games",      "file:development",                        "samples/Snake/res/drawable-hdpi/ic_launcher.png",  "the Snake sample game's icon (72 px)"),
 ("app_network",    "file:packages/apps/Settings",             "res/drawable-xhdpi/ic_settings_wifi.png",          "Settings' Wi-Fi power-control picture (96 px)"),
 ("app_devices",    "file:packages/apps/Settings",             "res/drawable-xhdpi/ic_settings_bluetooth.png",     "Settings' Bluetooth power-control picture (96 px)"),
 ("app_generic",   "file:frameworks/base",                    "core/res/res/drawable-hdpi/sym_def_app_icon.png",  "the default application icon of the framework (72 px): the generic picture for an app that names no icon; it is the Android robot (CC BY 3.0)"),
 ("app_terminal",   "github:jackpal/Android-Terminal-Emulator@v1.0.60", "res/drawable-xhdpi/ic_launcher.png",       "launcher icon of Android Terminal Emulator 1.0.60 (Apache 2.0, 2013; 96 px); it contains the Android robot (CC BY 3.0)"),
]
# vocabulary names (spec/icons/vocabulary.toml) with no official 4.4.4 launcher icon: ours are drawn
NONE = ["maps"]

_cache = {}
def res(repo):
    if repo not in _cache:
        raw = urllib.request.urlopen(urllib.request.Request(base(repo), headers={"User-Agent": "holo-assets"}), timeout=180).read()
        t = tarfile.open(fileobj=io.BytesIO(raw), mode="r:gz")
        _cache[repo] = t
    return _cache[repo]

def get(repo, path):
    if repo.startswith("file:"):    # one file from a gitiles tree (base64 text)
        u = "https://android.googlesource.com/platform/%s/+/refs/tags/%s/%s?format=TEXT" % (repo[5:], TAG, path)
        return base64.b64decode(urllib.request.urlopen(urllib.request.Request(u, headers={"User-Agent": "holo-assets"}), timeout=60).read())
    if repo.startswith("github:"):
        proj, tag = repo[7:].split("@")
        u = "https://raw.githubusercontent.com/%s/%s/%s" % (proj, tag, path)
        return urllib.request.urlopen(urllib.request.Request(u, headers={"User-Agent": "holo-assets"}), timeout=60).read()
    return res(repo).extractfile(path).read()

def main():
    check = "--check" in sys.argv
    os.makedirs(OUT, exist_ok=True)
    lines = ['# Generated by tools/holo_assets.py. Android Open Source Project, Apache License 2.0 (NOTICE). Tag %s.' % TAG, ""]
    bad = 0
    for name, repo, path, what in PICK:
        data = get(repo, path); sha = hashlib.sha256(data).hexdigest()
        f = os.path.join(OUT, name + ".png")
        if check:
            ok = os.path.exists(f) and hashlib.sha256(open(f, "rb").read()).hexdigest() == sha
            if not ok: bad += 1; print("DIFFERENT", name)
        else:
            open(f, "wb").write(data)
        lines += ["[[icon]]", 'name = "%s"' % name, 'source = "%s"' % (("frameworks/base packages/SystemUI/res/" if repo == "SystemUI" else ("%s " % repo[5:] if repo.startswith("file:") else "%s " % repo if repo.startswith("github:") else "packages/apps/%s res/" % repo)) + path), 'sha256 = "%s"' % sha, 'what = "%s"' % what, ""]
    lines += ["# vocabulary names with no official icon in the 4.4.4 source (ours are drawn, see plan1.md D20)", "none = [%s]" % ", ".join('"%s"' % n for n in NONE), ""]
    if check:
        print("%d icons checked, %d different" % (len(PICK), bad)); return 1 if bad else 0
    open(os.path.join(OUT, "MANIFEST.toml"), "w").write("\n".join(lines))
    print("wrote %d icons to UI/holo-assets/" % len(PICK)); return 0

if __name__ == "__main__":
    sys.exit(main())
