"""The security database (PurrOS/components/coreos/include/purr_secdb.h): check the text, find an app's hash, and wrap it as the signed
update the devices download. The rules here are the device's rules: what passes here is what the device reads."""
import hashlib
import os
import re

from lib import image as pimg
from lib.model import Action, Param, Script

BUILTIN = "PurrOS/main/secdb/default.secdb"
MAX_BYTES = 8192
MAX_LINE = 200
NAME_RE = re.compile(r"^[A-Za-z0-9_-]{1,31}$")
VERSION_RE = re.compile(r"^\d{1,3}(\.\d{1,3}){0,2}([-+].*)?$")
LIMITS = {"flood": (50, 2000), "denied": (2, 20)}


class SecdbError(ValueError):
    pass


def parse(text):
    """{"serial", "issued", "blocks": [(app or "", version, sha256 hex or "", reason)], "limits": {}}, or SecdbError."""
    data = text.encode("utf-8") if isinstance(text, str) else text
    if not data or len(data) > MAX_BYTES:
        raise SecdbError("empty, or more than %d bytes" % MAX_BYTES)
    if any(not (b in (9, 10, 13) or 32 <= b < 127) for b in data):
        raise SecdbError("only plain ASCII text")
    db = {"serial": None, "issued": None, "blocks": [], "limits": {}}
    magic = False
    for n, raw in enumerate(data.decode("ascii").split("\n"), 1):
        line = raw.rstrip("\r \t").lstrip(" \t")
        if len(line) > MAX_LINE:
            raise SecdbError("line %d: longer than %d characters" % (n, MAX_LINE))
        if not line or line.startswith("#"):
            continue
        words = line.split()
        key = words[0]
        if not magic:
            if words[:2] != ["purrsecdb", "1"]:
                raise SecdbError("line %d: the first line must be \"purrsecdb 1\"" % n)
            magic = True
        elif key == "serial":
            if db["serial"] is not None or len(words) < 2 or not words[1].isdigit() or not 1 <= int(words[1]) <= 0xFFFFFFFF:
                raise SecdbError("line %d: bad serial" % n)
            db["serial"] = int(words[1])
        elif key == "issued":
            m = re.match(r"^(\d{4})-(\d{2})-(\d{2})$", words[1]) if len(words) > 1 else None
            if db["issued"] is not None or not m or not 1 <= int(m.group(2)) <= 12 or not 1 <= int(m.group(3)) <= 31:
                raise SecdbError("line %d: bad date (YYYY-MM-DD)" % n)
            db["issued"] = words[1]
        elif key in ("block", "blockhash"):
            need = 3 if key == "block" else 2
            parts = line.split(None, need)
            if len(parts) <= need:
                raise SecdbError("line %d: a block needs %s and a reason" % (n, "a name, a version" if key == "block" else "a hash"))
            if key == "block":
                app, version, sha = parts[1], parts[2], ""
                if not NAME_RE.match(app) or len(version) > 11 or (version != "*" and not VERSION_RE.match(version)):
                    raise SecdbError("line %d: bad app name or version" % n)
            else:
                app, version, sha = "", "", parts[1].lower()
                if not re.match(r"^[0-9a-f]{64}$", sha):
                    raise SecdbError("line %d: a blockhash takes 64 hex digits" % n)
            db["blocks"].append((app, version, sha, parts[need]))
        elif key == "limit":
            if len(words) < 3:
                raise SecdbError("line %d: limit <name> <number>" % n)
            if words[1] in LIMITS:
                lo, hi = LIMITS[words[1]]
                if not words[2].isdigit() or not lo <= int(words[2]) <= hi:
                    raise SecdbError("line %d: limit %s is %d to %d" % (n, words[1], lo, hi))
                db["limits"][words[1]] = int(words[2])
    if not magic or db["serial"] is None or db["issued"] is None:
        raise SecdbError("needs the first line, a serial and a date")
    return db


def image_version(issued):
    """The image header's version, from the date: 2026-12-24 is 26.12.24."""
    y, m, d = issued.split("-")
    return "%d.%d.%d" % (int(y) % 100, int(m), int(d))


def _read(ctx, file):
    path = file or os.path.join(ctx.repo_root, BUILTIN)
    try:
        with open(path, "rb") as fh:
            data = fh.read()
        return path, data, parse(data)
    except OSError as e:
        ctx.error("%s: %s" % (path, e.strerror))
    except SecdbError as e:
        ctx.error("%s: %s" % (path, e))
    return path, None, None


def check(ctx, file=""):
    path, _, db = _read(ctx, file)
    if db is None:
        return 1
    ctx.ok("%s: serial %d of %s, %d block(s)%s" % (path, db["serial"], db["issued"], len(db["blocks"]),
                                                   ", " + ", ".join("%s %d" % kv for kv in sorted(db["limits"].items())) if db["limits"] else ""))
    for app, version, sha, reason in db["blocks"]:
        ctx.info("  %s: %s" % ("%s %s" % (app, version) if app else sha[:16] + "...", reason))
    return 0


def hash_of(ctx, image):
    with open(image, "rb") as fh:
        data = fh.read()
    if not pimg.is_purr_image(data) or len(data) < pimg.HEADER_SIZE:
        ctx.error("%s: not a PURR image" % image)
        return 1
    f = pimg.header_fields(pimg.parse_header(data))
    payload = data[f["payload_offset"]:f["payload_offset"] + f["payload_size"]]
    ctx.ok("blockhash %s <why it is blocked>" % hashlib.sha256(payload).hexdigest())
    ctx.info("by name instead: block %s %s <why it is blocked>" % (f["name"], f["version"] or "*"))
    return 0


def package(ctx, file="", out=""):
    """Wraps the text into an unsigned PURR_IMG_MODULE (subtype secdb, for any chip). Sign it with the boot or system key, then publish it
    with `dev recovery --secdb`."""
    path, data, db = _read(ctx, file)
    if db is None:
        return 1
    image = pimg.make_image("secdb", image_version(db["issued"]), pimg.IMG_MODULE, pimg.MOD_SECDB, data, pimg.CHIP_ANY)
    dest = out or "out/secdb/secdb.cat"
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "wb") as fh:
        fh.write(image)
    ctx.ok("%s: serial %d of %s, %d block(s), unsigned" % (dest, db["serial"], db["issued"], len(db["blocks"])))
    ctx.info("sign it: purrstrap keys sign --key <boot or system key> --image %s --key-id <id>" % dest)
    return 0


SCRIPT = Script(
    name="secdb",
    title="Security database",
    description="Check the list of blocked apps and audit limits, and package it as the signed update devices download.",
    actions=(
        Action("check", "Check", check, help="read a database file as a device would",
               params=(Param("file", "path", default="", help="the database (default: the one built into PURR OS)"),)),
        Action("hash", "Hash of an app", hash_of, help="the blockhash line for an app image",
               params=(Param("image", "path", required=True, help="the app image (.cat)"),)),
        Action("package", "Package an update", package, help="wrap a database as an image; sign it afterwards",
               params=(Param("file", "path", default="", help="the database (default: the one built into PURR OS)"),
                       Param("out", "path", default="", help="output (default: out/secdb/secdb.cat)"))),
    ),
)
