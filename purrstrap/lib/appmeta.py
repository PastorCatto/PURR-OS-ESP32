"""The app-meta footer (PurrOS/components/coreos/include/purr_appmeta.h; CatFormat/SPEC.md section 12; plan1.md D19, "Icons").

An app's .cat carries, for the launcher, its generic icon name and optionally its own picture:
  header flags bit 8 (IMGF_APP_META) | payload ... | 64-byte footer (the last bytes of the payload, so signed) | picture bytes (after the payload; their SHA-256 is in the footer)
and, for the kernel, the permissions the app may ask for at all (its manifest's [permissions] requests):
  header flags bit 9 (IMGF_APP_PERMS) | ... code, ending in the 16-byte declaration block (laid out by the linker, before the .bss) | the "PBSS" trailer | footer
"""
import hashlib
import os
import struct
import tomllib

IMGF_APP_META = 1 << 8
IMGF_APP_PERMS = 1 << 9
IMGF_APP_GAME = 1 << 10      # the manifest says kind = "game": the loader gives it more code pages (purr_abi.h)
DECL_MAGIC = 0x4D524550                # "PERM"
DECL_VERSION = 1
DECL_SIZE = 16
# The permission names, in the kernel's order (purr_perm.c's table): bit i of the declaration is permission i. tests/test_appmeta.py keeps the two in step.
PERMISSIONS = ("keep-awake", "wake-alarm", "shared-storage", "system-files", "manage-devices", "install-apps", "messaging", "contacts", "radio", "audio", "link",
               "mic", "network", "location", "sd-card")
MAGIC = 0x54454D50                     # "PMET"
VERSION = 1
SIZE = 64
NAME_LEN = 16
ICON_MAX = 8192
FMT_NONE = 0
FMT_RGB565A8 = 1
ICON_PX = 48                           # the size a picture must be: nothing is resampled
FOOTER_FMT = "<IBBBBII32s16s"          # magic, version, format, w, h, offset, size, sha256, generic

assert struct.calcsize(FOOTER_FMT) == SIZE


def vocabulary(repo_root):
    """The generic names, in order, from spec/icons/vocabulary.toml."""
    with open(os.path.join(repo_root, "spec", "icons", "vocabulary.toml"), "rb") as fh:
        return list(tomllib.load(fh)["generic"])


def check_name(name, vocab):
    """None when fine, else the reason. An empty name is fine (the app says nothing; the device then falls back to the lookup by id)."""
    if name == "":
        return None
    if name not in vocab:
        return f"icon {name!r} is not one of the generic names ({', '.join(vocab)})"
    return None


def attach(payload, header_size, generic, picture=None):
    """(payload with the footer at its end, bytes to put after the payload). `picture` is RGB565A8 data of ICON_PX x ICON_PX, or None.
    The footer's offset is from the start of the file, so it needs the header size."""
    if not generic:
        raise ValueError("no generic name: nothing to carry")
    raw = generic.encode("ascii")
    if len(raw) >= NAME_LEN or not raw.isalpha() or raw != raw.lower():
        raise ValueError(f"generic name {generic!r}: lower case letters, at most {NAME_LEN - 1}")
    if picture is None:
        footer = struct.pack(FOOTER_FMT, MAGIC, VERSION, FMT_NONE, 0, 0, 0, 0, b"\0" * 32, raw)
        return payload + footer, b""
    if len(picture) != ICON_PX * ICON_PX * 3 or len(picture) > ICON_MAX:
        raise ValueError(f"the picture is {len(picture)} bytes, expected {ICON_PX * ICON_PX * 3} (RGB565A8, {ICON_PX}x{ICON_PX})")
    offset = header_size + len(payload) + SIZE
    footer = struct.pack(FOOTER_FMT, MAGIC, VERSION, FMT_RGB565A8, ICON_PX, ICON_PX, offset, len(picture), hashlib.sha256(picture).digest(), raw)
    return payload + footer, bytes(picture)


def parse(file_bytes, payload_offset, payload_size):
    """The footer of a file as a dict, or None when there is none or it does not check out (the same rules as purr_appmeta_read)."""
    end = payload_offset + payload_size
    if payload_size < SIZE or end > len(file_bytes):
        return None
    magic, ver, fmt, w, h, off, size, sha, gen = struct.unpack(FOOTER_FMT, file_bytes[end - SIZE:end])
    name = gen.split(b"\0", 1)[0]
    if magic != MAGIC or ver != VERSION or not name or not name.isalpha() or name != name.lower() or b"\0" not in gen:
        return None
    if fmt == FMT_NONE:
        return {"generic": name.decode(), "picture": None} if size == 0 and w == 0 and h == 0 else None
    if fmt != FMT_RGB565A8 or not (0 < w <= 64 and 0 < h <= 64) or size != w * h * 3 or size > ICON_MAX or off < end or off + size > len(file_bytes):
        return None
    pic = file_bytes[off:off + size]
    return {"generic": name.decode(), "picture": pic} if hashlib.sha256(pic).digest() == sha else None


def perm_bits(names):
    """The declaration bits of a manifest's [permissions] requests. ValueError for a name the kernel does not know: a typing slip must not become a silent refusal."""
    bits = 0
    for name in names:
        if name not in PERMISSIONS:
            raise ValueError(f"unknown permission {name!r} (the permissions are: {', '.join(PERMISSIONS)})")
        bits |= 1 << PERMISSIONS.index(name)
    return bits


def decl_words(bits):
    """The declaration block as four little-endian words: magic, version (and three zero bytes), the permission bits, zero."""
    return DECL_MAGIC, DECL_VERSION, bits, 0


def parse_decl(file_bytes, payload_offset, payload_size, flags):
    """The declared permission bits of an app image, or None when it carries none or it does not check out (the same rules as purr_appmeta_read_decl)."""
    if not flags & IMGF_APP_PERMS:
        return None
    end = payload_offset + payload_size
    if flags & IMGF_APP_META:
        end -= SIZE
    if end - 8 >= payload_offset and file_bytes[end - 8:end - 4] == b"PBSS":
        end -= 8
    if end - DECL_SIZE < payload_offset or end > len(file_bytes):
        return None
    magic, word1, bits, reserved = struct.unpack("<IIII", file_bytes[end - DECL_SIZE:end])
    return bits if magic == DECL_MAGIC and word1 == DECL_VERSION and reserved == 0 else None
