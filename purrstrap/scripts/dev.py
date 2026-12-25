"""The developer side of the app repository (plan8.md, Repo/SPEC.md): serve a folder of built apps to a device
on the local network, so an app goes from the build to the device with one command and a tap.

    dev publish --file clock.cat --dir ./repo     put a built app in the repository folder
    dev index   --dir ./repo                      (re)write purr/v1/index.json
    dev list    --dir ./repo                      show what the index would offer
    dev serve   --dir ./repo                      serve it (and answer the device's discovery broadcast)
    dev recovery --dir ./repo --kernel k.cat ...  put recovery images in the folder and write the recovery manifests
    dev find                                      listen for servers on this network (what a device on the same AP sees)

The same server can host the RECOVERY images (kernel, boot package, loader, KittenOS, the module index and legal.txt) under
/recovery/. A device whose bootloader allowed it (the DEV_RECOVERY flag, development mode only) offers this server on an extra
setup page, checks it, and pulls the install from it instead of the internet; the images are still verified against the boot
key before anything is written.

The repository folder holds   purr/v1/apps/<name>/<version>/package.cat   (and an optional meta.json with a
title and description). The index is rebuilt from the folder on every request, so a publish shows up on the
device's next refresh with no restart. The format is the one the device's repository client reads
(PurrOS/components/coreos/include/purr_repo.h); `kind` is "sdk", which the device only contacts on the local
network and only installs from while developer mode is active.

Standard library only.
"""

import collections
import hashlib
import http.server
import importlib.util
import json
import tempfile
import os
import re
import shutil
import socket
import socketserver
import subprocess
import sys
import threading
import time

from lib import image as pimg
from lib.model import Action, Param, Script
from scripts import drvpart

FORMAT = 1
DISCOVERY_PORT = 47800
DEFAULT_PORT = 47801
NAME_RE = re.compile(r"^[A-Za-z0-9_-]{1,31}$")
VERSION_RE = re.compile(r"^[0-9][A-Za-z0-9.+-]{0,14}$")
CHIPS = {pimg.CHIP_ANY: "any", pimg.CHIP_ESP32: "esp32", pimg.CHIP_ESP32S3: "esp32s3"}
MAX_PACKAGE = 512 * 1024
MAX_THEME_PACKAGE = 1024 * 1024                 # PURR_REPO_MAX_SHELL: a theme is a shell module with its own pictures
RECOVERY_DIR = "recovery"
RECOVERY_VM_DIR = "recovery-vm"                  # the same files built for the emulator (the VM flavor's recovery URL points here)
RECOVERY_COMPONENTS = ("kernel", "kittenos", "loader", "bootpkg", "bootloader", "drivers", "ui_w10m", "ui_android", "secdb")      # the files a device fetches by name
SYSTEM_KEY_COMPONENTS = ("ui_w10m", "ui_android")      # signed by the release's system key, not the boot key
DEVELOPER_KEY_COMPONENTS = ("drivers",)                              # a bundle of driver modules: each is signed by the developer key, and checked when it loads
RECOVERY_FILE_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.-]{0,79}$")    # a plain file name: no slash, so no way out of the folder


def _apps_dir(repo):
    return os.path.join(repo, "purr", "v1", "apps")


def _version_key(v):
    parts = re.match(r"v?([0-9]+(?:\.[0-9]+)*)", v)
    nums = tuple(int(x) for x in parts.group(1).split(".")) if parts else (0,)
    return nums + (0,) * (6 - len(nums)), 0 if "-" in v else 1


def _read_app(path):
    """The index fields from a .cat file (an app, or a theme: a shell module, plan7.md), or (None, reason)."""
    with open(path, "rb") as fh:
        data = fh.read()
    if not pimg.is_purr_image(data) or len(data) < pimg.HEADER_SIZE:
        return None, "not a PURR image"
    f = pimg.header_fields(pimg.parse_header(data))
    theme = f["image_type"] == pimg.IMG_MODULE and f["flags"] & 0xFF == pimg.MOD_SHELL
    if f["image_type"] != pimg.IMG_APP and not theme:
        return None, "not an app or a theme (image type %d)" % f["image_type"]
    if not NAME_RE.match(f["name"]):
        return None, "bad app name %r" % f["name"]
    if not VERSION_RE.match(f["version"]):
        return None, "bad version %r" % f["version"]
    limit = MAX_THEME_PACKAGE if theme else MAX_PACKAGE
    if len(data) > limit:
        return None, "larger than the device's %d byte limit" % limit
    signed = f["signature"] != b"\0" * 64
    payload = data[f["payload_offset"]:f["payload_offset"] + f["payload_size"]]
    corrupt = len(payload) != f["payload_size"] or hashlib.sha256(payload).digest() != f["payload_sha256"]
    return {
        "corrupt": corrupt,
        "name": f["name"], "version": f["version"], "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "chip": CHIPS.get(f["chip_id"], "any"),
        "signed": signed, "key_id": f["key_id"] if signed else 0,
        **({"type": "shell", "dest": "shell.cat"} if theme else {}),       # what the Store needs to install it as a theme
    }, ""


def build_index(repo, name, repo_id):
    """The index for a repository folder: the newest version of each app."""
    best = {}
    root = _apps_dir(repo)
    if os.path.isdir(root):
        for app in sorted(os.listdir(root)):
            for ver in sorted(os.listdir(os.path.join(root, app))):
                pkg = os.path.join(root, app, ver, "package.cat")
                if not os.path.isfile(pkg):
                    continue
                entry, why = _read_app(pkg)
                if entry is None or entry["name"] != app or entry["version"] != ver:
                    continue
                meta = {}
                try:
                    with open(os.path.join(root, app, ver, "meta.json"), encoding="utf-8") as fh:
                        meta = json.load(fh)
                except (OSError, ValueError):
                    pass
                entry.pop("corrupt", None)
                entry["title"] = str(meta.get("title") or app)[:31]
                entry["desc"] = str(meta.get("desc") or "")[:79]
                if entry.get("type") == "shell":
                    entry["category"] = "android" if meta.get("category") == "android" else "w10m"      # its skin
                if isinstance(meta.get("requires"), dict) and meta["requires"]:
                    entry["requires"] = meta["requires"]
                entry["url"] = "apps/%s/%s/package.cat" % (app, ver)
                entry["updated"] = int(os.path.getmtime(pkg))
                if app not in best or _version_key(ver) > _version_key(best[app]["version"]):
                    best[app] = entry
    return {"format": FORMAT, "repo": {"id": repo_id, "name": name, "kind": "sdk"},
            "apps": [best[k] for k in sorted(best)]}


def _repo_id(repo):
    seed = "%s|%s" % (socket.gethostname(), os.path.abspath(repo))
    return hashlib.sha256(seed.encode()).hexdigest()[:12]


def _name(name):
    return (name or socket.gethostname().split(".")[0] or "purr-sdk")[:31]


# -- actions ------------------------------------------------------------------
def _requires_from_manifest(path):
    """The index's `requires` object from a manifest.toml's [requires] table (plan6.md); {} if there is none."""
    import tomllib
    with open(path, "rb") as fh:
        t = tomllib.load(fh).get("requires", {})
    r = {}
    if t.get("screen") in ("none", "optional", "required"):
        r["screen"] = t["screen"]
    for k in ("min_w", "min_h", "ram_kb", "psram_kb"):
        if isinstance(t.get(k), int) and 0 < t[k] < 65536:
            r[k] = t[k]
    inp = t.get("input", [])
    inp = [inp] if isinstance(inp, str) else [x for x in inp if x in ("touch", "keys")]
    if inp:
        r["input"] = ",".join(inp)
    return r


def publish(ctx, file, dir, title, desc, force, manifest="", skin=""):
    entry, why = _read_app(file)
    if entry is None:
        ctx.error("%s: %s" % (file, why))
        return 1
    if entry["corrupt"] and not force:
        ctx.error("%s: the payload does not match its hash (a damaged or edited package); "
                  "use --force to publish it anyway, for testing the device's refusal" % file)
        return 1
    if entry["corrupt"]:
        ctx.warn("publishing a CORRUPT package (--force)")
    dest = os.path.join(_apps_dir(dir), entry["name"], entry["version"])
    os.makedirs(dest, exist_ok=True)
    shutil.copyfile(file, os.path.join(dest, "package.cat"))
    meta = {}
    if title:
        meta["title"] = title
    if desc:
        meta["desc"] = desc
    if skin:
        if entry.get("type") != "shell":
            ctx.error("--skin is for themes only")
            return 1
        meta["category"] = skin
    if manifest:
        req = _requires_from_manifest(manifest)
        if req:
            meta["requires"] = req
    if meta:
        with open(os.path.join(dest, "meta.json"), "w", encoding="utf-8") as fh:
            json.dump(meta, fh)
    state = "signed (key %d)" % entry["key_id"] if entry["signed"] else "UNSIGNED"
    ctx.ok("published %s %s, %d bytes, %s" % (entry["name"], entry["version"], entry["size"], state))
    if not entry["signed"]:
        ctx.info("    the device only installs unsigned apps with developer mode on and the switch enabled")
    return index(ctx, dir, "", "")


def index(ctx, dir, name, out):
    idx = build_index(dir, _name(name), _repo_id(dir))
    path = out or os.path.join(dir, "purr", "v1", "index.json")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(idx, fh, indent=1)
    ctx.ok("%s: %d app(s)" % (path, len(idx["apps"])))
    return 0


def _dump(obj):
    return sys.modules["json"].dumps(obj, indent=2, sort_keys=True)


def list_apps(ctx, dir, json=False):
    idx = build_index(dir, _name(""), _repo_id(dir))
    if json:
        print(_dump(idx))
        return 0
    if not idx["apps"]:
        ctx.info("no apps in %s (publish one with: dev publish --file app.cat --dir %s)" % (dir, dir))
        return 0
    for a in idx["apps"]:
        ctx.info("%-16s %-10s %7d bytes  %s" % (a["name"], a["version"], a["size"],
                                               "signed key %d" % a["key_id"] if a["signed"] else "UNSIGNED"))
    return 0


def _recovery_dir(repo):
    return os.path.join(repo, RECOVERY_DIR)


def _safe_recovery_name(name):
    return bool(RECOVERY_FILE_RE.match(name)) and ".." not in name


def _atomic_write(path, data):
    """Writes a file so a reader sees the old one or the new one, never half of either (a temporary name, then a rename)."""
    tmp = "%s.tmp-%d" % (path, os.getpid())
    with open(tmp, "wb") as fh:
        fh.write(data)
    os.replace(tmp, path)


def _atomic_copy(src, dst):
    with open(src, "rb") as fh:
        _atomic_write(dst, fh.read())


KEEP_GENERATIONS = 3                       # immutable copies of each image kept (the newest ones), so a device in the middle of an OTA can finish


def _immutable_name(component, board, sha, ext):
    """The name an image is published under: it holds the hash, so the same name is always the same bytes. A manifest that names it can never be
    contradicted by a later publish (2026-11-06: files replaced in place under fixed names made an OTA that overlapped a publish fail its size and hash check)."""
    return "%s-%s.%s.%s" % (component, board, sha[:10], ext)


def _prune_immutable(rdir, keep):
    """Removes immutable copies beyond the newest KEEP_GENERATIONS of each image; `keep` (names the current manifests use) are never removed."""
    groups = {}
    for fn in os.listdir(rdir):
        m = re.match(r"^([A-Za-z0-9_]+-[A-Za-z0-9_]+)\.[0-9a-f]{10}\.(cat|kitt|bin)$", fn)
        if m:
            groups.setdefault(m.group(1), []).append(fn)
    for names in groups.values():
        names.sort(key=lambda n: os.path.getmtime(os.path.join(rdir, n)), reverse=True)
        for fn in names[KEEP_GENERATIONS:]:
            if fn not in keep:
                os.remove(os.path.join(rdir, fn))


def _sha256_file(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


WITHDRAWN_LIST = "withdrawn.list"          # recovery/withdrawn.list: "reason=<one line>", then "<component>@<version>" per line ("*" is every component)


def read_withdrawn(rdir):
    """(reason, [token, ...]) from recovery/withdrawn.list; ("", []) if there is none."""
    path = os.path.join(rdir, WITHDRAWN_LIST)
    reason, tokens = "", []
    if os.path.exists(path):
        for line in open(path, encoding="utf-8").read().splitlines():
            line = line.strip()
            if line.startswith("reason="):
                reason = line[len("reason="):].strip()
            elif "@" in line and not line.startswith("#"):
                tokens.append(line)
    return reason, tokens


def _write_withdrawn(rdir, reason, tokens):
    path = os.path.join(rdir, WITHDRAWN_LIST)
    if not tokens:
        if os.path.exists(path):
            os.remove(path)
        return
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("reason=%s\n%s\n" % (reason, "\n".join(tokens)))


def _is_withdrawn(tokens, component, version):
    return ("%s@%s" % (component, version) in tokens) or ("*@%s" % version in tokens)


def _withdrawn_lines(rdir):
    """The release-wide lines for a manifest header (purr_manifest.h: withdrawn_versions, withdrawn_reason): [] when nothing is withdrawn."""
    reason, tokens = read_withdrawn(rdir)
    if not tokens:
        return []
    return ["withdrawn_versions=%s" % ",".join(tokens), "withdrawn_reason=%s" % reason]


DRIVERS_FILE_RE = re.compile(r"^drivers-([A-Za-z0-9_]+)\.bin$")     # the drivers component: the raw `drivers` partition image (drvpart.py), not a PURR image


def _tree_bus_abi():
    """The driver bus ABI of the source tree this tool sits in (PURR_DRIVER_BUS_ABI_VERSION): what a driver image built from it needs at most. 0 when there is no tree."""
    path = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "PurrOS", "components", "kernel", "include", "purr_driver_bus.h")
    try:
        m = re.search(r"#define\s+PURR_DRIVER_BUS_ABI_VERSION\s+(\d+)", open(path, encoding="utf-8").read())
    except OSError:
        return 0
    return int(m.group(1)) if m else 0


def _version_tuple(v):
    try:
        return tuple(int(x) for x in v.split("."))
    except ValueError:
        return (0,)


def drivers_image_facts(data):
    """(version, count) of a drivers partition image: the highest version among its drivers and how many there are. Raises drvpart.DrvpartError for an image that is
    damaged, empty, or not the partition's size: such an image is never published."""
    rows = drvpart.read(data)
    if len(data) != drvpart.SIZE:
        raise drvpart.DrvpartError("The drivers image is %d bytes; the partition is %d." % (len(data), drvpart.SIZE))
    good = [r for r in rows if r["state"] == "ok"]
    if any(r["state"] == "damaged" for r in rows) or not good:
        raise drvpart.DrvpartError("The drivers image has a damaged slot or no driver.")
    versions = []
    for r in good:
        _name, cat = drvpart.extract(data, r["slot"])
        if not pimg.is_purr_image(cat) or len(cat) < pimg.HEADER_SIZE:
            raise drvpart.DrvpartError("%s in the drivers image is not a PURR module." % r["file"])
        versions.append(pimg.header_fields(pimg.parse_header(cat))["version"] or "0.0.0")
    return max(versions, key=_version_tuple), len(good)


def _hardware_driver_files(rdir):
    """The files drivers.manifest names (make_drivers_index.py): those drivers are installed from that list."""
    try:
        with open(os.path.join(rdir, "drivers.manifest"), encoding="utf-8") as fh:
            return {line.split("=", 1)[1].strip() for line in fh if line.startswith("file=")}
    except OSError:
        return set()


def _system_module_names():
    """The system modules, from the one list of them (tools/release/system_modules.py). They are built as the driver kind too,
    so the image header cannot tell them from hardware drivers, and bme280 is both."""
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    spec = importlib.util.spec_from_file_location("purr_system_modules", os.path.join(root, "tools", "release", "system_modules.py"))
    listing = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(listing)
    return {row[0] for row in listing.MODULES}


def build_recovery_manifests(repo):
    """Writes recovery/recovery.manifest (the components) and recovery/modules.manifest (everything else that is a PURR image,
    less the hardware drivers) from the images in the folder. Files are named <component>-<board>.<ext>; the format is
    purr_manifest.h's. Returns (components, modules) as lists of the entries written."""
    rdir = _recovery_dir(repo)
    comps, mods = [], []
    if not os.path.isdir(rdir):
        return comps, mods
    hardware = _hardware_driver_files(rdir)
    system = _system_module_names() if hardware else set()
    for fn in sorted(os.listdir(rdir)):
        m = re.match(r"^([A-Za-z0-9_]+)-([A-Za-z0-9_]+)\.(cat|kitt)$", fn)
        if not m or not _safe_recovery_name(fn):
            continue
        path = os.path.join(rdir, fn)
        with open(path, "rb") as fh:
            data = fh.read()
        if not pimg.is_purr_image(data) or len(data) < pimg.HEADER_SIZE:
            continue
        f = pimg.header_fields(pimg.parse_header(data))
        if fn in hardware and m.group(1) not in system:
            continue                        # a hardware driver: drivers.manifest lists it
        sha = hashlib.sha256(data).hexdigest()
        immutable = _immutable_name(m.group(1), m.group(2), sha, m.group(3))
        if not os.path.exists(os.path.join(rdir, immutable)):
            _atomic_write(os.path.join(rdir, immutable), data)             # before the manifest that names it
        entry = {"component": m.group(1), "board": m.group(2), "file": immutable, "size": len(data),
                 "sha256": sha, "version": f["version"] or "0.0.0",
                 "chip": CHIPS.get(f["chip_id"], "any"), "payload_size": f["payload_size"],
                 "payload_sha256": f["payload_sha256"].hex()}
        if entry["component"] == "app":                                    # app-<name>.cat: an app the device installs with the release (netinstall type=app)
            entry.update(component=m.group(2), board="any", type="app")
        (comps if entry["component"] in RECOVERY_COMPONENTS else mods).append(entry)
    for fn in sorted(os.listdir(rdir)):
        m = DRIVERS_FILE_RE.match(fn)
        if not m or not _safe_recovery_name(fn):
            continue
        with open(os.path.join(rdir, fn), "rb") as fh:
            data = fh.read()
        try:
            version, _count = drivers_image_facts(data)
        except drvpart.DrvpartError:
            continue                                                      # a bad image is left out of the manifest, not published
        sha = hashlib.sha256(data).hexdigest()
        immutable = _immutable_name("drivers", m.group(1), sha, "bin")
        if not os.path.exists(os.path.join(rdir, immutable)):
            _atomic_write(os.path.join(rdir, immutable), data)
        abi = 0
        try:
            abi = int(open(os.path.join(rdir, "drivers-%s.abi" % m.group(1))).read().strip())
        except (OSError, ValueError):
            pass
        comps.append({"component": "drivers", "board": m.group(1), "file": immutable, "size": len(data), "sha256": sha, "version": version, "chip": "any",
                      "payload_size": 0, "payload_sha256": "", "type": "drivers", "abi_min": abi})
    stamp = time.strftime("%Y-%m-%d")
    _reason, tokens = read_withdrawn(rdir)
    lines = ["release=dev-%s" % time.strftime("%Y%m%d%H%M%S"), "released=%s" % stamp] + _withdrawn_lines(rdir) + [""]
    for e in comps:
        key = "system" if e["component"] in SYSTEM_KEY_COMPONENTS else "developer" if e["component"] in DEVELOPER_KEY_COMPONENTS else "boot"
        if e.get("type") == "drivers":              # a raw image of the drivers partition: no PURR header around it, so no payload fields; its drivers are signed one by one
            lines += ["component=drivers", "type=drivers", "version=%s" % e["version"], "chip=any", "board=%s" % e["board"], "file=%s" % e["file"],
                      "size=%d" % e["size"], "sha256=%s" % e["sha256"], "key=%s" % key] + (["abi_min=%d" % e["abi_min"]] if e["abi_min"] else [])
            if _is_withdrawn(tokens, "drivers", e["version"]):
                lines.append("withdrawn=yes")
            lines.append("")
            continue
        lines += ["component=%s" % e["component"], "version=%s" % e["version"], "chip=%s" % e["chip"],
                  "board=%s" % e["board"], "file=%s" % e["file"], "size=%d" % e["size"], "sha256=%s" % e["sha256"],
                  "key=%s" % key, "payload_size=%d" % e["payload_size"], "payload_sha256=%s" % e["payload_sha256"]]
        if _is_withdrawn(tokens, e["component"], e["version"]):
            lines.append("withdrawn=yes")                    # the entry itself says so too, for a reader that only looks at entries
        lines.append("")
    _atomic_write(os.path.join(rdir, "recovery.manifest"), "\n".join(lines).encode("utf-8"))
    lines = ["release=dev-%s" % time.strftime("%Y%m%d%H%M%S"), "released=%s" % stamp] + _withdrawn_lines(rdir) + [""]
    for e in mods:
        lines += ["component=%s" % e["component"], "type=%s" % e.get("type", "module"), "version=%s" % e["version"], "chip=%s" % e["chip"],
                  "board=%s" % e["board"], "file=%s" % e["file"], "size=%d" % e["size"], "sha256=%s" % e["sha256"],
                  "key=developer", "min_coreos=0.2.0"]
        if _is_withdrawn(tokens, e["component"], e["version"]):
            lines.append("withdrawn=yes")
        lines.append("")
    _atomic_write(os.path.join(rdir, "modules.manifest"), "\n".join(lines).encode("utf-8"))
    _prune_immutable(rdir, {e["file"] for e in comps + mods})
    return comps, mods


# The partitions these images are written into (PurrOS/partitions.csv): an image whose payload is bigger cannot be installed, and the loader's only message is "something went
# wrong while installing" (2026-11-05, a KittenOS 11 KB over its 1.5 MB slot). Refused here instead.
# The two per-shell UI packs are files in LittleFS now (flash map v2), not a partition: they get a size cap instead of a slot (the old single `uiassets`
# component, for the raw partition that flash map v2 removed, is gone from this tool).
SLOT_BYTES = {"kernel": 0x220000, "kittenos": 0x1C0000, "loader": 0x1C0000, "bootpkg": 0xE000, "bootloader": 0xA000,
              "ui_w10m": 5 * 1024 * 1024, "ui_android": 5 * 1024 * 1024}
# Boards with a smaller flash have their own slot sizes (the partition table in PurrOS/partitions/<board>.csv); the T-Deck sizes above are the default.
BOARD_SLOT_BYTES = {"waveshare154": {"kernel": 0x180000, "kittenos": 0x160000, "loader": 0x160000},
                    "heltec_v3": {"kernel": 0x180000, "kittenos": 0x160000, "loader": 0x160000}}


def recovery(ctx, dir, board, kernel, kittenos, loader, bootpkg, legal, modules, bootloader="", ui_w10m="", ui_android="", drivers="", drivers_abi=0,
             secdb=""):
    rdir = _recovery_dir(dir)
    os.makedirs(rdir, exist_ok=True)
    if drivers:
        try:
            with open(drivers, "rb") as fh:
                blob = fh.read()
            version, count = drivers_image_facts(blob)
        except (OSError, drvpart.DrvpartError) as e:
            ctx.error("%s: %s" % (drivers, getattr(e, "strerror", None) or e))
            return 1
        _atomic_write(os.path.join(rdir, "drivers-%s.bin" % board), blob)
        abi = int(drivers_abi) or _tree_bus_abi()
        with open(os.path.join(rdir, "drivers-%s.abi" % board), "w") as fh:
            fh.write("%d\n" % abi)
        ctx.ok("drivers -> recovery/drivers-%s.bin (%d driver(s), version %s%s)" % (board, count, version, ", needs driver bus ABI %d" % abi if abi else ""))
    given = {"kernel": (kernel, ".cat"), "kittenos": (kittenos, ".kitt"), "loader": (loader, ".cat"),
             "bootpkg": (bootpkg, ".cat"), "bootloader": (bootloader, ".cat"),
             "ui_w10m": (ui_w10m, ".cat"), "ui_android": (ui_android, ".cat")}
    for comp, (src, ext) in given.items():
        if not src:
            continue
        with open(src, "rb") as fh:
            head = fh.read(pimg.HEADER_SIZE)
        if not pimg.is_purr_image(head):
            ctx.error("%s: not a PURR image" % src)
            return 1
        room = BOARD_SLOT_BYTES.get(board, {}).get(comp, SLOT_BYTES.get(comp))
        size = pimg.header_fields(pimg.parse_header(head))["payload_size"]
        if room is not None and size > room:
            what = "limit for a UI pack is" if comp.startswith("ui_") else "%s partition holds" % comp
            ctx.error("%s: its payload is %d bytes and the %s %d: %d too many (the loader could not install it)" % (src, size, what, room, size - room))
            return 1
        _atomic_copy(src, os.path.join(rdir, "%s-%s%s" % (comp, board, ext)))
        ctx.ok("%s -> recovery/%s-%s%s" % (comp, comp, board, ext))
    for src in [x for x in (modules or "").split(",") if x.strip()]:
        src = src.strip()
        with open(src, "rb") as fh:
            head = fh.read(pimg.HEADER_SIZE)
        if not pimg.is_purr_image(head):
            ctx.error("%s: not a PURR image" % src)
            return 1
        name = pimg.header_fields(pimg.parse_header(head))["name"] or os.path.splitext(os.path.basename(src))[0]
        if name in RECOVERY_COMPONENTS or not re.match(r"^[A-Za-z0-9_]+$", name):
            ctx.error("%s: a module cannot be called %r" % (src, name))
            return 1
        _atomic_copy(src, os.path.join(rdir, "%s-%s.cat" % (name, board)))
        ctx.ok("module %s -> recovery/%s-%s.cat" % (name, name, board))
    if secdb:                                        # the security database: one for every board
        with open(secdb, "rb") as fh:
            head = fh.read(pimg.HEADER_SIZE)
        f = pimg.header_fields(pimg.parse_header(head)) if pimg.is_purr_image(head) and len(head) == pimg.HEADER_SIZE else None
        if f is None or f["image_type"] != pimg.IMG_MODULE or f["flags"] & 0xFF != pimg.MOD_SECDB:
            ctx.error("%s: not a security database image (purrstrap secdb package)" % secdb)
            return 1
        if not f["signature"].strip(b"\0"):
            ctx.error("%s: not signed: devices would refuse it" % secdb)
            return 1
        _atomic_copy(secdb, os.path.join(rdir, "secdb-any.cat"))
        ctx.ok("security database %s -> recovery/secdb-any.cat" % f["version"])
    if legal:
        _atomic_copy(legal, os.path.join(rdir, "legal.txt"))
        ctx.ok("legal text -> recovery/legal.txt")
    comps, mods = build_recovery_manifests(dir)
    ctx.ok("recovery.manifest: %s; modules.manifest: %d module(s)" %
           (", ".join("%s %s" % (e["component"], e["version"]) for e in comps) or "no components", len(mods)))
    return 0


# ---- what the server holds and who asked for it (the control layer a companion app reads; plan1.md D26 notes)

def recovery_status(repo):
    """What is published, read from the files (nothing is written): per board the components with their versions, sizes, hashes and signing key id,
    the loose modules, and what is withdrawn."""
    rdir = _recovery_dir(repo)
    boards = {}
    mods = []
    if os.path.isdir(rdir):
        for fn in sorted(os.listdir(rdir)):
            m = re.match(r"^([A-Za-z0-9_]+)-([A-Za-z0-9_]+)\.(cat|kitt)$", fn)
            if m and _safe_recovery_name(fn):
                with open(os.path.join(rdir, fn), "rb") as fh:
                    data = fh.read()
                if not pimg.is_purr_image(data) or len(data) < pimg.HEADER_SIZE:
                    continue
                f = pimg.header_fields(pimg.parse_header(data))
                entry = {"component": m.group(1), "version": f["version"] or "0.0.0", "size": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                         "key_id": f["key_id"], "signed": f["key_id"] != 0}
                if m.group(1) in RECOVERY_COMPONENTS:
                    boards.setdefault(m.group(2), []).append(entry)
                else:
                    mods.append(dict(entry, board=m.group(2)))
                continue
            m = DRIVERS_FILE_RE.match(fn)
            if m and _safe_recovery_name(fn):
                size = os.path.getsize(os.path.join(rdir, fn))
                boards.setdefault(m.group(1), []).append({"component": "drivers", "version": "", "size": size, "sha256": _sha256_file(os.path.join(rdir, fn)),
                                                          "key_id": 0, "signed": False})
    reason, tokens = read_withdrawn(rdir)
    return {"boards": boards, "modules": mods, "withdrawn": {"reason": reason, "tokens": tokens}}


def _record(handler, code):
    """One request into the server's memory: a ring of the latest and a count per device and file."""
    now = int(time.time())
    path = handler.path.split("?", 1)[0]
    ip = handler.client_address[0]
    with _Handler.lock:
        _Handler.total += 1
        _Handler.recent.append({"t": now, "ip": ip, "path": path, "code": code})
        d = _Handler.devices.setdefault(ip, {"first": now, "last": now, "count": 0, "fetched": {}})
        d["last"] = now
        d["count"] += 1
        if code == 200 and path.startswith("/" + RECOVERY_DIR + "/"):
            d["fetched"][path] = d["fetched"].get(path, 0) + 1


def server_status(repo, name, repo_id, port=0, recent=50):
    """The whole picture as one JSON-able dict: what is published and who has asked for what."""
    with _Handler.lock:
        req = {"total": _Handler.total, "devices": json.loads(json.dumps(_Handler.devices)), "recent": list(_Handler.recent)[-recent:]}
    return {"format": FORMAT, "name": name, "id": repo_id, "port": port, "time": int(time.time()), "recovery": recovery_status(repo),
            "apps": len(build_index(repo, name, repo_id)["apps"]), "requests": req}


def status(ctx, dir, url="", json=False):
    """Prints what a folder offers, or (with --url) what a running server reports it has been asked for."""
    if url:
        import urllib.request
        try:
            with urllib.request.urlopen(url.rstrip("/") + "/purr/v1/status.json", timeout=5) as r:
                st = sys.modules["json"].loads(r.read().decode())
        except (OSError, ValueError) as exc:
            ctx.error("%s: %s" % (url, exc))
            return 1
    else:
        st = {"format": FORMAT, "name": _name(""), "id": _repo_id(dir), "recovery": recovery_status(dir), "requests": None}
    if json:
        print(_dump(st))
        return 0
    for board, comps in sorted(st["recovery"]["boards"].items()):
        ctx.info("%s:" % board)
        for c in comps:
            ctx.info("  %-10s %-8s %8d bytes  %s  %s" % (c["component"], c["version"] or "-", c["size"],
                                                        "key %d" % c["key_id"] if c["signed"] else "unsigned", c["sha256"][:12]))
    if not st["recovery"]["boards"]:
        ctx.info("nothing published (dev ota ... puts a build in the folder)")
    for t in st["recovery"]["withdrawn"]["tokens"]:
        ctx.warn("withdrawn: %s (%s)" % (t, st["recovery"]["withdrawn"]["reason"]))
    req = st.get("requests")
    if req:
        ctx.info("%d request(s) from %d device(s)" % (req["total"], len(req["devices"])))
        for ip, d in sorted(req["devices"].items()):
            ctx.info("  %-15s %d request(s), %d file(s) fetched" % (ip, d["count"], len(d["fetched"])))
    return 0


def _module_files(spec):
    """The module images to host with a build, so the command modules and kernel modules travel with the system image: a comma list of files,
    or a folder (every .cat in it, the way the build's module step leaves them)."""
    out = []
    for item in [x.strip() for x in (spec or "").split(",") if x.strip()]:
        if os.path.isdir(item):
            out += sorted(os.path.join(item, n) for n in os.listdir(item) if n.endswith(".cat"))
        else:
            out.append(item)
    return out


def ota(ctx, dir, board, version, key, key_id, kernel_bin="", loader_bin="", kittenos_bin="", bootpkg="", drivers="", drivers_abi=0, legal="", unsigned=False, channel="", modules="", bootloader_bin=""):
    """A build into the folder in one step: wraps the raw binaries the build produced (kernel purros.bin, loader purros.bin, KittenOS purros.bin) as
    PURR images at `version`, signs each with the key (one password prompt, or PURRSTRAP_KEY_PASSWORD), and hosts them with the manifests. A boot
    package and a drivers partition image are already signed by their own tools and go in as they are. Run `dev serve` to hand it to a device."""
    from scripts import coreos, keys as keysmod
    if channel:
        if channel not in CHANNELS:
            ctx.error("channel is one of: %s" % ", ".join(CHANNELS))
            return 1
        dir = channel_dir(channel)             # OTA/channels/<channel> in the repository
    if not VERSION_RE.match(version):
        ctx.error("version %r is not like 1.3.0" % version)
        return 1
    todo = [(c, f) for c, f in (("kernel", kernel_bin), ("loader", loader_bin), ("kittenos", kittenos_bin), ("bootloader", bootloader_bin)) if f]
    if not todo and not bootpkg and not drivers:
        ctx.error("nothing to publish: give --kernel-bin, --loader-bin, --kittenos-bin, --bootpkg or --drivers")
        return 1
    chip = coreos.CHIP_IDS[coreos.BOARDS[board]]
    work = tempfile.mkdtemp(prefix="purr-ota-")
    signed = {}
    old_pw = os.environ.get("PURRSTRAP_KEY_PASSWORD")
    try:
        if todo and not unsigned:
            pw = keysmod.get_password(ctx, "Password for %s: " % key)
            if pw is None:
                return 1
            os.environ["PURRSTRAP_KEY_PASSWORD"] = pw
        for comp, src in todo:
            raw = os.path.join(work, comp + ".unsigned")
            if comp == "kittenos":
                if not os.path.isfile(src):
                    ctx.error("%s: no such file" % src)
                    return 1
                with open(src, "rb") as fh:
                    payload = fh.read()
                with open(raw, "wb") as fh:
                    fh.write(pimg.make_image("kittenos", version, pimg.IMG_RECOVERY, 0, payload, chip))
                ext = ".kitt"
            else:
                rc = coreos.package_component(ctx, comp, src, version, board, raw)
                if rc != 0:
                    return rc
                ext = ".cat"
            out = os.path.join(work, comp + ext)
            if unsigned:
                shutil.copyfile(raw, out)
            else:
                rc = keysmod.sign(ctx, key, key_id, raw, out)
                if rc != 0:
                    return rc
            signed[comp] = out
    finally:
        if old_pw is None:
            os.environ.pop("PURRSTRAP_KEY_PASSWORD", None)
        else:
            os.environ["PURRSTRAP_KEY_PASSWORD"] = old_pw
    mods = ",".join(_module_files(modules))
    rc = recovery(ctx, dir, board, signed.get("kernel", ""), signed.get("kittenos", ""), signed.get("loader", ""), bootpkg, legal, mods,
                  bootloader=signed.get("bootloader", ""), drivers=drivers, drivers_abi=drivers_abi)
    shutil.rmtree(work, ignore_errors=True)
    if rc == 0 and channel:
        _write_build_info(dir, channel, version, board, sorted(signed) + (["bootpkg"] if bootpkg else []) + (["drivers"] if drivers else []))
        ctx.info("    channel %s: %s (git %s)" % (channel, dir, git_id() or "unknown"))
    if rc == 0:
        ctx.info("    next: purrstrap dev serve --dir %s   (the VM reaches it at http://10.0.2.2:%d, a T-Deck on this network finds it by itself)" % (dir, DEFAULT_PORT))
    return rc


VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+$")

# The OTA files kept in the repository: OTA/channels/stable and OTA/channels/beta, each a folder `dev serve --dir` hosts as it is (recovery/ inside,
# the boards told apart by file name). The beta channel is offered by a device only while developer mode is on (PurrOS/main/purr_recovery_src.c).
CHANNELS = ("stable", "beta", "edge")


def repo_root():
    return os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def channel_dir(channel):
    return os.path.join(repo_root(), "OTA", "channels", channel)


def git_id():
    """The short commit id of the source tree, with -dirty when it has uncommitted changes; "" when it is not a git checkout."""
    import subprocess
    try:
        rev = subprocess.run(["git", "-C", repo_root(), "rev-parse", "--short=8", "HEAD"], capture_output=True, text=True, timeout=20)
        if rev.returncode != 0:
            return ""
        dirty = subprocess.run(["git", "-C", repo_root(), "status", "--porcelain", "--untracked-files=no"], capture_output=True, text=True, timeout=30)
        return rev.stdout.strip() + ("-dirty" if dirty.stdout.strip() else "")
    except (OSError, subprocess.SubprocessError):
        return ""


def _write_build_info(dir, channel, version, board, components):
    """What a channel folder holds and which commit built it, next to (not inside) recovery/: a person or the status page reads it, a device does not."""
    import json
    info = {"channel": channel, "version": version, "board": board, "git": git_id(), "components": components,
            "built": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    path = os.path.join(dir, "build-info-%s.json" % board)
    _atomic_write(path, (json.dumps(info, indent=2) + "\n").encode())


def _tokens_for(version, components):
    names = [c.strip() for c in (components or "*").split(",") if c.strip()] or ["*"]
    return ["%s@%s" % (n, version) for n in names]


def withdraw(ctx, dir, version, components="*", reason=""):
    """Marks a version as withdrawn (bad) in the recovery manifests: devices stop offering and installing it, and one already running it is told."""
    if not VERSION_RE.match(version or ""):
        ctx.error("the version is like 1.0.20")
        return 1
    reason = " ".join((reason or "").split())[:60]
    if not reason:
        ctx.error("say why in a few words (--reason): the person sees it")
        return 1
    rdir = _recovery_dir(dir)
    if not os.path.isdir(rdir):
        ctx.error("%s has no recovery folder" % dir)
        return 1
    old_reason, tokens = read_withdrawn(rdir)
    names = [c.strip() for c in (components or "*").split(",") if c.strip()]
    if any(not re.match(r"^(\*|[A-Za-z0-9_]+)$", n) for n in names):
        ctx.error("components: a comma list of names, or * for all")
        return 1
    for t in _tokens_for(version, components):
        if t not in tokens:
            tokens.append(t)
    if len(",".join(tokens)) > 150:
        ctx.error("too many withdrawn versions in one list (the device keeps 160 characters): unwithdraw the old ones first")
        return 1
    _write_withdrawn(rdir, reason, tokens)
    comps, mods = build_recovery_manifests(dir)
    still = ["%s %s" % (e["component"], e["version"]) for e in comps + mods if _is_withdrawn(tokens, e["component"], e["version"])]
    ctx.ok("withdrawn: %s (%s)" % (", ".join(tokens), reason))
    if still:
        ctx.warn("the server still hosts %s, now marked withdrawn: devices are offered nothing for them until a good version is published with `dev recovery`" % ", ".join(still))
    return 0


def unwithdraw(ctx, dir, version, components="*"):
    """Takes a version off the withdrawn list again."""
    rdir = _recovery_dir(dir)
    reason, tokens = read_withdrawn(rdir)
    drop = set(_tokens_for(version, components))
    keep = [t for t in tokens if t not in drop]
    if len(keep) == len(tokens):
        ctx.error("nothing withdrawn matches %s" % ", ".join(sorted(drop)))
        return 1
    _write_withdrawn(rdir, reason, keep)
    build_recovery_manifests(dir)
    ctx.ok("no longer withdrawn: %s" % ", ".join(sorted(drop)))
    return 0


class _Handler(http.server.BaseHTTPRequestHandler):
    server_version = "purr-sdk"
    repo = "."
    name = "purr-sdk"
    repo_id = ""
    quiet = False
    port = 0
    lock = threading.Lock()
    total = 0
    recent = collections.deque(maxlen=500)
    devices = {}

    def log_message(self, fmt, *args):
        if not self.quiet:
            sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

    def _send(self, code, body=b"", ctype="text/plain"):
        self._code = code
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)


    def do_GET(self):
        self._code = 0
        try:
            self._route()
        finally:
            _record(self, self._code)

    def _route(self):
        path = self.path.split("?", 1)[0]
        if path == "/purr/v1/status.json":
            body = json.dumps(server_status(self.repo, self.name, self.repo_id, self.port)).encode()
            return self._send(200, body, "application/json")
        if path == "/purr/v1/index.json":
            body = json.dumps(build_index(self.repo, self.name, self.repo_id)).encode()
            return self._send(200, body, "application/json")
        for sub in (RECOVERY_DIR, RECOVERY_VM_DIR):
            if not path.startswith("/" + sub + "/"):
                continue
            name = path[len(sub) + 2:]
            if _safe_recovery_name(name):
                try:
                    with open(os.path.join(self.repo, sub, name), "rb") as fh:
                        ctype = "text/plain" if name.endswith((".manifest", ".txt")) else "application/octet-stream"
                        return self._send(200, fh.read(), ctype)
                except OSError:
                    pass
            return self._send(404, b"not found\n")
        m = re.match(r"^/purr/v1/apps/([A-Za-z0-9_-]{1,31})/([0-9][A-Za-z0-9.+-]{0,14})/package\.cat$", path)
        if m:
            pkg = os.path.join(_apps_dir(self.repo), m.group(1), m.group(2), "package.cat")
            try:
                with open(pkg, "rb") as fh:
                    return self._send(200, fh.read(), "application/octet-stream")
            except OSError:
                pass
        self._send(404, b"not found\n")


class _Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def _announce(name, port, repo_id, stop):
    """Answers the device's broadcast: PURR-REPO?  ->  PURR-REPO! <name> <port> <id>"""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    if hasattr(socket, "SO_REUSEPORT"):                       # macOS shares a UDP port only with this: `dev find` on the same machine
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    try:
        sock.bind(("", DISCOVERY_PORT))
    except OSError:
        return
    sock.settimeout(0.5)
    reply = ("PURR-REPO! %s %d %s" % (name.replace(" ", "_"), port, repo_id)).encode()
    while not stop.is_set():
        try:
            data, addr = sock.recvfrom(64)
        except socket.timeout:
            continue
        except OSError:
            break
        if data.strip() == b"PURR-REPO?":
            sock.sendto(reply, addr)
    sock.close()


def _broadcast_addresses():
    """Where to announce: the limited broadcast, plus each interface's own broadcast address (a laptop with Wi-Fi and a cable, a
    VPN, a VM bridge, would otherwise send the limited broadcast out of one of them only). Standard library only, so the
    interface list comes from the system tool, and a /24 is assumed for an address that cannot be asked about."""
    found = ["255.255.255.255"]
    try:
        text = subprocess.run(["ifconfig"], capture_output=True, text=True, timeout=3).stdout
        for m in re.finditer(r"broadcast\s+(\d+\.\d+\.\d+\.\d+)", text):                # macOS and BSD
            found.append(m.group(1))
        for m in re.finditer(r"inet\s+\d+\.\d+\.\d+\.\d+.*?Bcast:(\d+\.\d+\.\d+\.\d+)", text):    # older Linux
            found.append(m.group(1))
    except (OSError, subprocess.SubprocessError):
        pass
    if len(found) == 1:
        try:
            for ip in socket.gethostbyname_ex(socket.gethostname())[2]:
                if not ip.startswith("127."):
                    found.append(ip.rsplit(".", 1)[0] + ".255")
        except OSError:
            pass
    seen, out = set(), []
    for a in found:
        if a not in seen:
            seen.add(a)
            out.append(a)
    return out


def _announce_loop(name, port, repo_id, stop, interval, targets=None, discovery_port=DISCOVERY_PORT):
    """Tells the whole network the server is here, every `interval` seconds: PURR-REPO! <name> <port> <id>, the same line it
    answers a probe with. A device listening on the discovery port (or another computer running `dev find`) hears it without
    asking, and without being on the same subnet broadcast path as the probe it would have sent."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    msg = ("PURR-REPO! %s %d %s" % (name.replace(" ", "_"), port, repo_id)).encode()
    while not stop.is_set():
        for addr in (targets if targets is not None else _broadcast_addresses()):
            try:
                sock.sendto(msg, (addr, discovery_port))
            except OSError:
                pass                                           # an interface that is down: the others still go out
        stop.wait(interval)
    sock.close()


def find(ctx, wait, port):
    """Listens like a device does and prints the servers announcing themselves (and answering a probe)."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    if hasattr(socket, "SO_REUSEPORT"):
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    try:
        sock.bind(("", port))
    except OSError as exc:
        ctx.error("cannot listen on UDP %d: %s" % (port, exc))
        return 1
    sock.settimeout(0.5)
    for addr in _broadcast_addresses():                           # ask, too, in case nothing is announcing
        try:
            sock.sendto(b"PURR-REPO?", (addr, port))
        except OSError:
            pass
    seen = {}
    end = time.time() + wait
    while time.time() < end:
        try:
            data, addr = sock.recvfrom(128)
        except socket.timeout:
            continue
        m = re.match(r"^PURR-REPO! (\S+) (\d+) (\S+)\s*$", data.decode("ascii", "replace"))
        if m and addr[0] not in seen:
            seen[addr[0]] = m.groups()
            ctx.ok("%s  \"%s\"  http://%s:%s  id %s" % (addr[0], m.group(1), addr[0], m.group(2), m.group(3)))
    sock.close()
    if not seen:
        ctx.info("no PURR servers heard in %d s (is `dev serve` running, and are you on the same network?)" % wait)
    return 0 if seen else 1


def serve(ctx, dir, port, name, bind, quiet, announce=3):
    if not os.path.isdir(dir):
        os.makedirs(dir, exist_ok=True)
    name = _name(name)
    rid = _repo_id(dir)
    _Handler.repo, _Handler.name, _Handler.repo_id, _Handler.quiet = os.path.abspath(dir), name, rid, quiet
    _Handler.port = port
    try:
        srv = _Server((bind, port), _Handler)
    except OSError as exc:
        ctx.error("cannot listen on %s:%d: %s" % (bind, port, exc))
        return 1
    stop = threading.Event()
    threading.Thread(target=_announce, args=(name, port, rid, stop), daemon=True).start()
    if announce > 0:
        threading.Thread(target=_announce_loop, args=(name, port, rid, stop, announce), daemon=True).start()
    idx = build_index(dir, name, rid)
    ctx.ok("serving %s as \"%s\" (id %s) on port %d, %d app(s)" % (os.path.abspath(dir), name, rid, port,
                                                                 len(idx["apps"])))
    ctx.info("    a device in the VM reaches this at http://10.0.2.2:%d" % port)
    ctx.info("    local network only: the device refuses a public address. Ctrl-C to stop.")
    if announce > 0:
        ctx.info("    announcing every %d s to %s: devices on this network see it without asking "
                 "(check from another machine with: dev find)" % (announce, ", ".join(_broadcast_addresses())))
    if bind == "0.0.0.0":
        ctx.warn("listening on every interface; anyone on this network can read what is in the folder")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    stop.set()
    srv.server_close()
    return 0


SCRIPT = Script(
    name="dev",
    title="Developer repository",
    description="Serve a folder of built apps to a device on the local network, like a small app store "
                "for testing. The device's Developer Portal installs from it.",
    actions=(
        Action("recovery", "Host recovery images", recovery,
               help="copy recovery images into the repository folder and write recovery.manifest / modules.manifest",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("board", "str", default="tdeck_plus", help="the board these images are for"),
                       Param("kernel", "path", default="", help="the kernel image (.cat)"),
                       Param("kittenos", "path", default="", help="the KittenOS image (.kitt)"),
                       Param("loader", "path", default="", help="the recovery loader image (.cat)"),
                       Param("bootpkg", "path", default="", help="the boot package image (.cat)"),
                       Param("bootloader", "path", default="", help="the signed bootloader image (.cat), installed by KittenOS with a backup"),
                       Param("ui_w10m", "path", default="", help="the signed Windows 10 Mobile shell's pack (.cat from `uiassets package --name ui_w10m`), installed by stage 2 as /ui/w10m/pack.bin; at most 5 MB"),
                       Param("ui_android", "path", default="", help="the signed Android shell's pack (.cat from `uiassets package --name ui_android`), installed by stage 2 as /ui/android/pack.bin; at most 5 MB"),
                       Param("drivers", "path", default="", help="the drivers partition image (drivers-<board>.bin from `drvpart pack` or the image maker): the drivers a board cannot start without, installed before KittenOS and after the kernel"),
                       Param("drivers_abi", "int", default=0, help="the driver bus ABI those drivers need (default: the one of this source tree)"),
                       Param("legal", "path", default="", help="the legal and credits text file"),
                       Param("secdb", "path", default="", help="the signed security database (.cat from `secdb package`), for every board"),
                       Param("modules", "str", default="", help="module images to host, comma separated"))),
        Action("withdraw", "Withdraw a version", withdraw,
               help="mark a recovery version as bad: devices stop offering and installing it, and one running it is told",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("version", "str", required=True, help="the version to withdraw, like 1.0.20"),
                       Param("components", "str", default="*", help="which components, comma separated (default all)"),
                       Param("reason", "str", required=True, help="a few words the person sees"))),
        Action("unwithdraw", "Take back a withdrawal", unwithdraw,
               help="remove a version from the withdrawn list",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("version", "str", required=True, help="the version, like 1.0.20"),
                       Param("components", "str", default="*", help="which components, comma separated (default all)"))),
        Action("publish", "Publish an app or a theme", publish,
               help="copy a built .cat into the repository folder and refresh the index",
               params=(Param("file", "path", required=True, help="the built app or theme (.cat)"),
                       Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("title", "str", default="", help="a display title (default: the app name)"),
                       Param("desc", "str", default="", help="a one-line description"),
                       Param("skin", "choice", default="", choices=("", "android", "w10m"),
                             help="for a theme: android or w10m, the widget style it goes with (default w10m)"),
                       Param("manifest", "path", default="",
                             help="the app's manifest.toml: its [requires] table goes into the index, so a device that cannot run the app says so"),
                       Param("force", "bool", default=False,
                             help="publish even if the payload hash is wrong (to test the device's refusal)"))),
        Action("index", "Write the index", index,
               help="(re)write purr/v1/index.json from the folder",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("name", "str", default="", help="the repository's display name"),
                       Param("out", "path", default="", help="write the index here instead"))),
        Action("list", "List", list_apps, help="show what the repository offers",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("json", "bool", default=False, help="print the index as JSON"))),
        Action("ota", "Publish a build", ota,
               help="wrap, sign and host a build's kernel, loader and KittenOS in one step (the VM and a real T-Deck update from it the same way)",
               params=(Param("version", "str", required=True, help="the version the images are packaged as, like 1.3.0"),
                       Param("key", "path", required=True, help="the boot key to sign with (the password is asked once, or PURRSTRAP_KEY_PASSWORD)"),
                       Param("key_id", "int", required=True, help="the id that key is exported under"),
                       Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("board", "str", default="tdeck_plus", help="the board these images are for"),
                       Param("kernel_bin", "path", default="", help="the kernel build's purros.bin"),
                       Param("loader_bin", "path", default="", help="the recovery loader build's purros.bin"),
                       Param("kittenos_bin", "path", default="", help="the KittenOS build's purros.bin"),
                       Param("bootpkg", "path", default="", help="a signed boot package image (.cat)"),
                       Param("drivers", "path", default="", help="a drivers partition image (drivers-<board>.bin)"),
                       Param("drivers_abi", "int", default=0, help="the driver bus ABI those drivers need (default: this source tree's)"),
                       Param("legal", "path", default="", help="the legal and credits text file"),
                       Param("unsigned", "bool", default=False, help="host the images unsigned (a device in enforce mode refuses them)"),
                       Param("channel", "str", default="", help="stable, beta or edge: publish into the repository's OTA/channels/<channel> folder (the dir is then ignored)"),
                       Param("modules", "str", default="", help="module images (command modules, kernel modules) to host with the build: files, or a folder of .cat files"),
                       Param("bootloader_bin", "path", default="", help="the bootloader build's bootloader.bin (signed with the boot key and hosted as the bootloader component)"))),
        Action("status", "Status", status,
               help="what the folder offers, or (with --url) what a running server has been asked for; --json for a program to read",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("url", "str", default="", help="a running server, like http://127.0.0.1:47801"),
                       Param("json", "bool", default=False, help="print JSON"))),
        Action("serve", "Serve", serve,
               help="serve the folder and answer the device's discovery broadcast",
               params=(Param("dir", "path", default="rel/devrepo", help="the repository folder"),
                       Param("port", "int", default=DEFAULT_PORT, help="TCP port"),
                       Param("name", "str", default="", help="the name the device shows (default: this computer's)"),
                       Param("bind", "str", default="0.0.0.0", help="address to listen on"),
                       Param("quiet", "bool", default=False, help="do not log each request"),
                       Param("announce", "int", default=3,
                             help="seconds between network-wide announcements, 0 for none (devices then need to probe)"))),
        Action("find", "Find servers", find,
               help="listen for dev servers on this network, as a device would (try it from another computer)",
               params=(Param("wait", "int", default=6, help="how many seconds to listen"),
                       Param("port", "int", default=DISCOVERY_PORT, help="the discovery UDP port"))),
    ),
)
