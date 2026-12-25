"""Build a PURR module: Modules/SPEC.md. Also builds `.cat` apps (--kind app), reusing the
same pipeline (AppRuntime/SPEC.md's minimal-first manager, chunk C).

Compiles a module's C source with the ESP-IDF cross compiler, links it twice at two
different base addresses using a linker script that merges code, literals, rodata and
data into one segment, and compares the two results word by word to find every place
that needs the real load address added (the link-twice method, same idea
CatFormat/SPEC.md section 8 describes for `.cat` apps, extended to modules). Writes an
unsigned PURR_IMG_MODULE container (or PURR_IMG_APP for --kind app); sign it with `keys
sign` same as any other image.
"""

import bisect
import glob
import os
import shutil
import struct
import tomllib

from lib import appmeta as pappmeta
from lib import image as pimg
from lib.model import Action, Param, Script

# board -> (cross compiler prefix, chip id). Reuses coreos.py's mapping conventions.
BOARDS = {"tdeck": ("xtensa-esp32s3-elf", pimg.CHIP_ESP32S3),
          "tdeck_plus": ("xtensa-esp32s3-elf", pimg.CHIP_ESP32S3),
          "cyd_24c": ("xtensa-esp32-elf", pimg.CHIP_ESP32),
          "waveshare154": ("xtensa-esp32s3-elf", pimg.CHIP_ESP32S3),
          "heltec_v3": ("xtensa-esp32s3-elf", pimg.CHIP_ESP32S3),
          "playtime": ("xtensa-esp32s3-elf", pimg.CHIP_ESP32S3),
          "studio": ("xtensa-esp32s3-elf", pimg.CHIP_ESP32S3),
          # "any": ONE app for every device (plan6.md, 1.2 scope: no copy per board). Apps only: the code is compiled with the ESP32-S3 toolchain, which is the chip of every board that has the
          # app runtime today (the T-Deck, the Waveshare, the Heltec, Playtime), and the header says chip any, so the loader takes it on all of them. Drivers and the kernel are board specific.
          "any": ("xtensa-esp32s3-elf", pimg.CHIP_ANY)}

# name -> MOD_* subtype (purr_abi.h / purr_keybag.c's purr_role_may_sign).
# "coreos" added 2026-09-29 (PurrOS/SPEC.md section 6): the relocatable-module mechanism is
# the same one CoreOS-as-a-file will use, and PURR_MOD_COREOS already exists for it (it's
# PURR_ROLE_BOOT-only, same tier as kernel/bootpkg/loader -- purr_keybag.c), it just had no
# buildable kind here yet. kernel/bootpkg/loader stay out of this table on purpose: they are
# real ESP app images or the boot package binary, not relocatable module payloads, and go
# through coreos.py's packaging instead.
KINDS = {"driver": pimg.MOD_DRIVER, "appmanager": pimg.MOD_APPMANAGER,
         "runtime": pimg.MOD_RUNTIME, "devbundle": pimg.MOD_DEVBUNDLE,
         "coreos": pimg.MOD_COREOS}

# Not a module subtype -- picking this kind switches the whole output to a PURR_IMG_APP
# container instead of PURR_IMG_MODULE, with no subtype byte (purr_appmgr.c never looks at
# one). Added 2026-10-10 (AppRuntime/SPEC.md's minimal-first manager, chunk C): a `.cat` app's
# container, its flat-payload layout and its two-base relocation scheme are identical to a
# module's (CatFormat/SPEC.md's own payload-table/manifest design is superseded for now, same
# note as that spec carries), so this reuses build_one()/find_relocations()/pack_payload()
# rather than a near-duplicate "apps" subscript. purr_role_may_sign() (purr_keybag.c) accepts
# the same signing roles (developer among them) for PURR_IMG_APP as for modules.
APP_KIND = "app"

# What the kernel's loader will take, code and variables (.bss) together, in 64 KB pages (PurrOS/main/commands.c PURR_*_LOAD_MAX_PAGES).
LOADER_PAGE = 65536
LOADER_PAGES = {APP_KIND: 4}       # every other kind: 1
GAME_PAGES = 16                    # an app whose manifest says kind = "game"

# Far enough apart that a real relocated address can't be mistaken for an unrelated
# small integer constant that happens to differ between builds for some other reason.
BASE_A = 0x00000000
BASE_B = 0x00100000


def _lower_exe(path):
    """On Windows shutil.which spells the extension as PATHEXT does (.EXE). ESP-IDF's compiler drivers choose their chip
    configuration from their own file name, and called as ...gcc.EXE they quietly fall back to the default (big-endian) one:
    a link then picks the wrong libgcc.a ("compiled for a big endian system and target is little endian"). Give the name back
    with a lowercase .exe."""
    if os.name == "nt" and path.lower().endswith(".exe") and not path.endswith(".exe"):
        return path[:-4] + ".exe"
    return path


def find_tool(prefix, name):
    exe = f"{prefix}-{name}"
    found = shutil.which(exe)
    if found:
        return _lower_exe(found)
    roots = [os.environ.get("IDF_TOOLS_PATH", ""), r"C:\Espressif",
             os.path.expanduser("~/.espressif")]
    for root in roots:
        if not root:
            continue
        pattern = os.path.join(root, "tools", "xtensa-esp-elf", "*", "xtensa-esp-elf",
                               "bin", exe + (".exe" if os.name == "nt" else ""))
        hits = sorted(glob.glob(pattern))
        if hits:
            return hits[-1]
    return None


def compile_args(repo_root):
    # kernel/include and littlefs are needed only for TYPES a coreos header transitively
    # pulls in (purr_appmgr.h's purr_fs_t parameters need purr_fs.h, which embeds an lfs_t) --
    # never for linkage, same as coreos's own CMakeLists reaching into them the same way.
    extra = os.environ.get("PURR_MODULE_CFLAGS", "").split()      # for one build: extra -D options (a build of the proximity driver for the Heltec node sets smaller buffers)
    return extra + ["-O2", "-std=gnu11", "-ffreestanding", "-fno-builtin", "-mlongcalls",
            "-mtext-section-literals", "-ffunction-sections", "-fdata-sections",
            "-fno-tree-loop-distribute-patterns",       # a copy or clear loop must stay a loop: a module has no memcpy/memset to be turned into calls to
            "-Wall", "-Wextra", "-Werror",
            "-I", os.path.join(repo_root, "PurrOS", "components", "coreos", "include"),
            "-I", os.path.join(repo_root, "PurrOS", "components", "kernel", "include"),
            "-I", os.path.join(repo_root, "PurrOS", "components", "littlefs")]


def linker_script(base, entry, decl=None):
    """Merges every input section that could hold code or relocatable data into one
    output section at `base`, so the whole module is a single flat, single-based blob --
    Modules/SPEC.md section 3's "one segment, not several". ENTRY() gives --gc-sections a
    root to keep live; without one everything looks unreferenced and gets discarded. `decl` (apps) is the permission declaration block, laid out last so that
    the .bss starts after it and any loader, old or new, sees it as ordinary constant data."""
    declaration = ""
    if decl is not None:
        declaration = "\n        " + " ".join(f"LONG({w:#010x});" for w in pappmeta.decl_words(decl))
    return f"""
ENTRY({entry})

SECTIONS
{{
    .module {base:#x} : {{
        *(.literal*)
        *(.text*)
        *(.rodata*)
        *(.data*)
        . = ALIGN(4);{declaration}
    }}
    .bss (NOLOAD) : {{
        *(.bss*)
        *(COMMON)
    }}
    /DISCARD/ : {{ *(.comment) *(.xtensa.info) *(.xt.prop) *(.debug*) *(.note*) }}
}}
"""


def _symbols(nm_output):
    table = {}
    for line in nm_output.splitlines():
        parts = line.split()
        if len(parts) == 3:
            table[parts[2]] = int(parts[0], 16)
    return table


class _CodeAddresses:
    """Every address that lies inside a function (ELF symbol type FUNC, from `readelf -s`): its first byte and every byte after.

    Not just function starts. A `switch` compiles to a jump table whose words hold addresses in the MIDDLE of a function; they are
    jumped to, so they must be relocated against the executable alias like a function pointer is. Classed as plain data they point at
    the writable alias, the first `jx` lands in data memory, and the app dies on its first switch (Device Manager on its first tap,
    Files on Back)."""

    def __init__(self, ranges):
        self._ranges = sorted(ranges)
        self._starts = [r[0] for r in self._ranges]

    def __contains__(self, addr):
        i = bisect.bisect_right(self._starts, addr) - 1
        return i >= 0 and self._ranges[i][0] <= addr < self._ranges[i][1]

    def __len__(self):
        return len(self._ranges)


def _function_addresses(readelf_output):
    """The code addresses of the module (see _CodeAddresses), from `readelf -s`. Deliberately not nm's section-letter classification:
    with everything merged into one section (linker_script(), for the "one segment" design), nm's T/t just means "lives in .module"
    and includes read-only DATA (a const struct, a string) placed there by -mtext-section-literals -- not "this is callable".
    readelf's type column is the compiler's real, section-independent answer to "is this a function or an object"."""
    ranges = []
    for line in readelf_output.splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[3] == "FUNC":
            try:
                start = int(parts[1], 16)
                size = int(parts[2], 0)
            except ValueError:
                continue
            ranges.append((start, start + max(size, 1)))
    return _CodeAddresses(ranges)


def build_one(ctx, gcc, objcopy, nm, readelf, sources, out_dir, tag, base, entry, decl=None):
    """Compiles and links `sources` (one or more files -- CoreOS itself will eventually
    span many, unlike every single-file module built so far) at `base`. Returns
    (flat_bytes, entry_symbol_table, function_addresses) or None on failure (ctx.error
    already called)."""
    objs = []
    for i, source in enumerate(sources):
        obj = os.path.join(out_dir, f"module_{tag}_{i}.o")
        code = ctx.run([gcc] + compile_args(ctx.repo_root) + ["-c", source, "-o", obj])
        if code != 0:
            ctx.error(f"compile failed ({tag}): {source}")
            return None
        objs.append(obj)

    ld = os.path.join(out_dir, f"module_{tag}.ld")
    with open(ld, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(linker_script(base, entry, decl))

    elf = os.path.join(out_dir, f"module_{tag}.elf")
    # -lgcc: compiler-support helpers (64-bit division/shift on a 32-bit target, e.g.
    # __udivdi3) that gcc emits calls to regardless of -ffreestanding -- found building the
    # first real kernel-table module (`uptime`'s divide). Not libc: still fine under -nostdlib.
    code = ctx.run([gcc, "-nostdlib", "-Wl,--gc-sections", "-T", ld,
                    f"-Wl,-Map={os.path.join(out_dir, f'module_{tag}.map')}",
                    *objs, "-lgcc", "-o", elf])
    if code != 0:
        ctx.error(f"link failed ({tag})")
        return None

    flat = os.path.join(out_dir, f"module_{tag}.bin")
    code = ctx.run([objcopy, "-O", "binary", "-j", ".module", elf, flat])
    if code != 0:
        ctx.error(f"objcopy failed ({tag})")
        return None
    with open(flat, "rb") as fh:
        data = fh.read()

    # The module's own variables (.bss) are not in the file: they sit right after the code in memory. The loader on a board with no PSRAM allocates exactly what the module
    # needs, so the size goes into the file as an 8 byte trailer, "PBSS" and the size (a loader that does not know it just sees two more words of the code blob).
    sec_path = os.path.join(out_dir, f"module_{tag}_sections.txt")
    if ctx.run([readelf, "-S", "-W", elf], log_path=sec_path) != 0:
        return None
    bss_size = 0
    with open(sec_path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            parts = line.replace("[", " ").replace("]", " ").split()
            if len(parts) >= 6 and parts[1] == ".bss":
                bss_size = int(parts[5], 16)
    if len(data) % 4 != 0:
        data += b"\0" * (4 - len(data) % 4)
    data += b"PBSS" + struct.pack("<I", (bss_size + 15) & ~15)

    listing = os.path.join(out_dir, f"module_{tag}_symbols.txt")
    code = ctx.run([nm, elf], log_path=listing)
    if code != 0:
        return None
    with open(listing, encoding="utf-8", errors="replace") as fh:
        syms = _symbols(fh.read())

    elf_syms_path = os.path.join(out_dir, f"module_{tag}_elfsyms.txt")
    code = ctx.run([readelf, "-s", elf], log_path=elf_syms_path)
    if code != 0:
        return None
    with open(elf_syms_path, encoding="utf-8", errors="replace") as fh:
        func_addrs = _function_addresses(fh.read())

    return data, syms, func_addrs


def loaded_size(code):
    """(bytes of code and data, bytes of variables) a module takes in memory once loaded: the flat blob with its "PBSS" trailer (build_one())."""
    if len(code) >= 8 and code[-8:-4] == b"PBSS":
        return len(code) - 8, struct.unpack("<I", code[-4:])[0]
    return len(code), 0


def check_budget(ctx, kind, code, game=False):
    """True when the loader will take a module of this size. It refuses a bigger one, so this stops it here, with the numbers."""
    size, bss = loaded_size(code)
    pages = GAME_PAGES if game else LOADER_PAGES.get(kind, 1)
    used = (size + bss + LOADER_PAGE - 1) // LOADER_PAGE
    if size + bss > pages * LOADER_PAGE:
        ctx.error(f"too big to load: {size} bytes of code and {bss} of variables need {used} pages of 64 KB; a {kind} gets {pages}")
        return False
    ctx.info(f"memory: {size} bytes of code, {bss} of variables ({used} of {pages} page(s))")
    return True


def find_relocations(ctx, code_a, code_b, delta, func_addrs):
    """Word-by-word diff between the two builds, split into (data_relocs, code_relocs), or
    None (ctx.error already called) if anything doesn't fit the "differs by exactly delta, or
    doesn't differ at all" rule -- that means something in the module isn't relocatable this
    way (Modules/SPEC.md section 4).

    The split matters and can't be skipped: a word will be relocated against wherever the
    module is mapped EXECUTABLE if the address it holds is a function's (it will be called
    through), or against the plain WRITABLE copy otherwise (an object's address, read or
    written) -- the writable mapping has no exec permission and the executable one is
    typically exec+read only, not writable, so a global relocated to the wrong one either
    can't be written to, or can't be run. Found exactly this on real hardware: a module with
    one writable global crashed with a "cache disabled" panic from writing through the
    executable alias, which a single-base scheme had put its address on."""
    if len(code_a) != len(code_b):
        ctx.error(f"the two builds came out different sizes ({len(code_a)} vs {len(code_b)}) "
                 "-- something about the module isn't deterministic across base addresses")
        return None
    if len(code_a) % 4 != 0:
        ctx.error(f"module size ({len(code_a)}) isn't a multiple of 4")
        return None

    data_relocs, code_relocs = [], []
    mask = 0xFFFFFFFF
    for off in range(0, len(code_a), 4):
        wa = int.from_bytes(code_a[off:off + 4], "little")
        wb = int.from_bytes(code_b[off:off + 4], "little")
        if wa == wb:
            continue
        if (wb - wa) & mask != delta & mask:
            ctx.error(f"offset {off:#x}: not relocatable (base-A word {wa:#010x}, "
                     f"base-B word {wb:#010x} -- doesn't differ by exactly the base delta). "
                     "This usually means a hardcoded address or something non-relocatable.")
            return None
        (code_relocs if wa in func_addrs else data_relocs).append(off)
    return data_relocs, code_relocs


def pack_payload(entry_offset, data_relocs, code_relocs, code):
    body = struct.pack("<II", entry_offset, len(data_relocs))
    body += b"".join(struct.pack("<I", r) for r in data_relocs)
    body += struct.pack("<I", len(code_relocs))
    body += b"".join(struct.pack("<I", r) for r in code_relocs)
    body += code
    return body


def manifest_perms(ctx, manifest_path, name):
    """(True, the declaration bits) from an app's manifest.toml, or (False, None) after saying what is wrong."""
    try:
        with open(manifest_path, "rb") as fh:
            manifest = tomllib.load(fh)
        if manifest.get("name") != name:
            ctx.error(f"{manifest_path}: it describes {manifest.get('name')!r}, not {name!r}")
            return False, None
        requests = manifest.get("permissions", {}).get("requests", [])
        if not isinstance(requests, list) or not all(isinstance(r, str) for r in requests):
            raise ValueError("[permissions] requests must be a list of names")
        return True, pappmeta.perm_bits(requests)
    except (OSError, ValueError, tomllib.TOMLDecodeError, AttributeError) as exc:
        ctx.error(f"{manifest_path}: {exc}")
        return False, None


def _manifest_app_meta(ctx, path):
    """The launcher icon a manifest's [display] asks for, made as `apps build` makes it (scripts/apps.py, _app_meta): None when it asks for none, 1 after an error."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("purrstrap_modules_dep_apps", os.path.join(os.path.dirname(os.path.abspath(__file__)), "apps.py"))
    apps = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(apps)
    with open(path, "rb") as fh:
        meta = tomllib.load(fh)
    return apps._app_meta(ctx, os.path.dirname(path), meta, path)


def build(ctx, board, source, entry, kind, name, version, out, app_meta=None, perms=None, manifest=""):
    if board not in BOARDS:
        ctx.error(f"unknown board {board}")
        return 1
    if kind not in KINDS and kind != APP_KIND:
        ctx.error(f"unknown module kind {kind!r}. Known: {', '.join(KINDS)}, {APP_KIND}")
        return 1
    if board == "any" and kind != APP_KIND:
        ctx.error("--board any is for apps only: a driver or a system module is built for one board")
        return 1
    # --source takes one path, same as always, or a comma-separated list -- CoreOS will
    # need many files linked into one relocatable blob, unlike every module built so far.
    sources = [s.strip() for s in source.split(",") if s.strip()]
    if not sources:
        ctx.error("--source: no files given")
        return 1
    for s in sources:
        if not os.path.isfile(s):
            ctx.error(f"{s}: no such file")
            return 1

    prefix, chip_id = BOARDS[board]
    gcc, objcopy, nm, readelf = (find_tool(prefix, t) for t in ("gcc", "objcopy", "nm", "readelf"))
    if not (gcc and objcopy and nm and readelf):
        ctx.error(f"{prefix} tools not found. Install ESP-IDF, or put them on PATH.")
        return 1

    # What the app may ask the user for is part of the signed package (plan6.md, permissions): from `perms` (apps build) or the manifest given, or the one beside the first source.
    decl = None
    if kind == APP_KIND:
        decl = perms
        if decl is None:
            path = manifest or os.path.join(os.path.dirname(os.path.abspath(sources[0])), "manifest.toml")
            if os.path.isfile(path):
                ok, decl = manifest_perms(ctx, path, name)
                if not ok:
                    return 1
                if app_meta is None:                       # the launcher's icon comes from the same manifest (`apps build` passes it in)
                    app_meta = _manifest_app_meta(ctx, path)
                    if app_meta == 1:
                        return 1
            elif manifest:
                ctx.error(f"{manifest}: no such file")
                return 1
            else:
                ctx.info("no manifest.toml: the package declares no permissions (an older kind of package: the device refuses it the network unless the user allows it)")

    out_dir = os.path.join(ctx.repo_root, "Apps" if kind == APP_KIND else "Modules", "build", name)
    os.makedirs(out_dir, exist_ok=True)

    a = build_one(ctx, gcc, objcopy, nm, readelf, sources, out_dir, "a", BASE_A, entry, decl)
    if a is None:
        return 1
    b = build_one(ctx, gcc, objcopy, nm, readelf, sources, out_dir, "b", BASE_B, entry, decl)
    if b is None:
        return 1
    code_a, syms_a, func_addrs_a = a
    code_b, syms_b, _func_addrs_b = b

    if entry not in syms_a:
        ctx.error(f"entry symbol {entry!r} not found. Known symbols: "
                 f"{', '.join(sorted(syms_a)) or '(none)'}")
        return 1
    entry_offset = syms_a[entry] - BASE_A

    split = find_relocations(ctx, code_a, code_b, BASE_B - BASE_A, func_addrs_a)
    if split is None:
        return 1
    data_relocs, code_relocs = split
    game = False
    if kind == APP_KIND:
        mpath = manifest or os.path.join(os.path.dirname(os.path.abspath(sources[0])), "manifest.toml")
        if os.path.isfile(mpath):
            with open(mpath, "rb") as fh:
                game = tomllib.load(fh).get("kind") == "game"
    if not check_budget(ctx, kind, code_a, game):
        return 1

    payload = pack_payload(entry_offset, data_relocs, code_relocs, code_a)
    if kind == APP_KIND:
        image_type, subtype = pimg.IMG_APP, 0
    else:
        image_type, subtype = pimg.IMG_MODULE, KINDS[kind]
    trailer = b""
    if app_meta is not None and kind == APP_KIND:           # (generic icon name, picture or None): the app-meta footer ends the payload, the picture follows it (lib/appmeta.py)
        payload, trailer = pappmeta.attach(payload, pimg.HEADER_SIZE, app_meta[0], app_meta[1])
        subtype |= pappmeta.IMGF_APP_META
    if decl is not None:
        subtype |= pappmeta.IMGF_APP_PERMS
    if game:
        subtype |= pappmeta.IMGF_APP_GAME
    image = pimg.make_image(name, version, image_type, subtype, payload, chip_id) + trailer

    dest = out or os.path.join(out_dir, f"{name}.cat")
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "wb") as fh:
        fh.write(image)
    ctx.ok(f"{dest}: {len(image)} bytes ({name} {version}, unsigned, "
           f"{len(data_relocs)} data + {len(code_relocs)} code relocation(s), "
           f"entry at code offset {entry_offset:#x})")
    ctx.info(f"sign it: purrstrap keys sign --key <role>.key --image {dest} --key-id <id>")
    return 0


def index(ctx, board, modules_dir, kernelmods_dir, coreos_version, key, out):
    """Builds the module index (OTA/SPEC.md section 6.1): one stanza per already-built,
    already-signed .cat file found in `modules_dir`/`kernelmods_dir`, using the same flat
    key=value format and parser (`purr_manifest.c`) the recovery manifest uses. `type=module`
    for files from `modules_dir` (-> /system), `type=kernelmod` for `kernelmods_dir`
    (-> /kernelmods). Each file's own header supplies its name and version; this tool supplies
    what the header doesn't carry (board, the signing role, and the CoreOS version it targets)."""
    if board not in BOARDS:
        ctx.error(f"unknown board {board}")
        return 1

    entries = []
    for kind_name, d in (("module", modules_dir), ("kernelmod", kernelmods_dir)):
        if not d:
            continue
        if not os.path.isdir(d):
            ctx.error(f"{d}: no such directory")
            return 1
        for fname in sorted(os.listdir(d)):
            if not fname.endswith(".cat"):
                continue
            path = os.path.join(d, fname)
            with open(path, "rb") as fh:
                data = fh.read()
            if not pimg.is_purr_image(data):
                ctx.error(f"{path}: not a PURR image, skipping")
                continue
            f = pimg.header_fields(pimg.parse_header(data))
            entries.append((kind_name, fname, f, len(data), pimg.sha256(data)))

    if not entries:
        ctx.error("no .cat files found in the given directories")
        return 1

    lines = []
    for kind_name, fname, f, size, digest in entries:
        lines.append(f"component={f['name']}")
        lines.append(f"type={kind_name}")
        lines.append(f"version={f['version']}")
        lines.append(f"board={board}")
        lines.append(f"file={fname}")
        lines.append(f"size={size}")
        lines.append(f"sha256={digest.hex()}")
        lines.append(f"key={key}")
        if coreos_version:
            lines.append(f"min_coreos={coreos_version}")
        lines.append("")

    dest = out or "modules.manifest"
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "w", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    ctx.ok(f"{dest}: {len(entries)} entries ({sum(1 for e in entries if e[0] == 'module')} "
           f"module(s), {sum(1 for e in entries if e[0] == 'kernelmod')} kernelmod(s))")
    return 0


SCRIPT = Script(
    name="modules",
    title="Modules",
    description="Build a PURR module (Modules/SPEC.md): compile, relocate, and pack.",
    actions=(
        Action("build", "Build", build,
               help="compile a module's C source, find its relocations, and pack it",
               params=(
                   Param("board", "choice", default="tdeck_plus", choices=tuple(BOARDS),
                         help="the board to build for (it decides the chip and compiler)"),
                   Param("source", "path", required=True,
                         help="the module's C source file, or several comma-separated"),
                   Param("entry", "str", required=True,
                         help="the C symbol the core calls to enter the module"),
                   Param("kind", "choice", default="driver", choices=tuple(KINDS) + (APP_KIND,),
                         help="the module subtype, or 'app' for a PURR_IMG_APP .cat (AppRuntime)"),
                   Param("name", "str", required=True, help='the module\'s name, e.g. "hello"'),
                   Param("version", "str", required=True, help='e.g. "0.1.0"'),
                   Param("out", "path", default="",
                         help="output file (default: Modules/build/<name>/<name>.cat)"),
                   Param("manifest", "path", default="",
                         help="apps: the manifest.toml whose permissions the package declares (default: the one beside the first source)"),
               )),
        Action("index", "Build module index", index,
               help="build the module index (OTA/SPEC.md section 6.1) from already-built, "
                    "already-signed .cat files",
               params=(
                   Param("board", "choice", default="tdeck_plus", choices=tuple(BOARDS),
                         help="the board these modules were built for"),
                   Param("modules_dir", "path", default="",
                         help="folder of .cat files for /system (type=module)"),
                   Param("kernelmods_dir", "path", default="",
                         help="folder of .cat files for /kernelmods (type=kernelmod)"),
                   Param("coreos_version", "str", default="",
                         help="the CoreOS version these modules target (min_coreos)"),
                   Param("key", "str", default="developer",
                         help="the role that signed these files, e.g. \"developer\""),
                   Param("out", "path", default="",
                         help="output file (default: modules.manifest)"),
               )),
    ),
)
