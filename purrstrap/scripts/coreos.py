"""Build the PURR OS base system (PurrOS/) with ESP-IDF. See SPEC.md section 5."""

import glob
import json
import os
import shlex
import shutil
import sys
from dataclasses import dataclass

from lib import image as pimg
from lib.model import Action, Param, Script

IDF_VERSION = "5.3.5"
# A board decides the chip. Adding a board means adding a row here and a folder of
# settings files in PurrOS/.
BOARDS = {"tdeck": "esp32s3", "tdeck_plus": "esp32s3", "cyd_24c": "esp32", "waveshare154": "esp32s3", "playtime": "esp32s3", "studio": "esp32s3", "heltec_v3": "esp32s3"}
PROFILES = ("minimal", "recovery", "full")
PROJECT_DIR = "PurrOS"

# Chip name (as BOARDS gives it) -> the numeric chip id purr_abi.h uses.
CHIP_IDS = {"esp32s3": pimg.CHIP_ESP32S3, "esp32": pimg.CHIP_ESP32}
# profile -> (image type, the name embedded in the header). Only profiles meant to be
# fetched and installed as a PURR image are here; "minimal" (the recovery loader itself)
# is flashed directly, never downloaded, so it has no packaged form.
PACKAGE_KIND = {"recovery": (pimg.IMG_RECOVERY, "kittenos"), "full": (pimg.IMG_OS, "purros")}


# -- finding ESP-IDF ---------------------------------------------------
@dataclass
class Idf:
    kind: str          # "active", "manifest" or "export"
    path: str = ""
    activation: str = ""
    version: str = ""


def _read_version(idf_path):
    try:
        with open(os.path.join(idf_path, "version.txt"), encoding="utf-8") as fh:
            return fh.read().strip().lstrip("v")
    except OSError:
        return ""


def _from_manifest(path):
    try:
        with open(path, encoding="utf-8") as fh:
            data = json.load(fh)
    except (OSError, ValueError):
        return None
    installs = data.get("idfInstalled") or []
    if not installs:
        return None
    chosen = next((i for i in installs if i.get("id") == data.get("idfSelectedId")),
                  installs[0])
    activation = chosen.get("activationScript", "")
    if not activation or not os.path.exists(activation):
        return None
    return Idf("manifest", chosen.get("path", ""), activation,
               str(chosen.get("name", "")).lstrip("v"))


def find_idf(env=None, home=None, windows=None, which=None, win_roots=None):
    """Locate ESP-IDF in the order given in the spec, or return None."""
    env = os.environ if env is None else env
    home = home or os.path.expanduser("~")
    windows = (os.name == "nt") if windows is None else windows
    which = which or shutil.which

    idf_path = env.get("IDF_PATH")
    if idf_path and which("idf.py"):
        return Idf("active", idf_path, "", _read_version(idf_path))

    if windows:
        candidates = []
        if env.get("IDF_TOOLS_PATH"):
            candidates.append(os.path.join(env["IDF_TOOLS_PATH"], "eim_idf.json"))
        candidates.append(r"C:\Espressif\tools\eim_idf.json")
    else:
        candidates = [os.path.join(home, ".espressif", "eim_idf.json")]
    for cand in candidates:
        found = _from_manifest(cand)
        if found:
            return found

    if not windows:
        for script in sorted(glob.glob(os.path.join(home, "esp", "*", "esp-idf",
                                                    "export.sh"))):
            root = os.path.dirname(script)
            name = os.path.basename(os.path.dirname(root)).lstrip("v")
            return Idf("export", root, script, _read_version(root) or name)
        # the other common layout: ~/esp/esp-idf-v5.3.5/export.sh (or ~/esp/esp-idf/export.sh)
        for script in sorted(glob.glob(os.path.join(home, "esp", "esp-idf*", "export.sh"))):
            root = os.path.dirname(script)
            name = os.path.basename(root)[len("esp-idf"):].lstrip("-v")
            return Idf("export", root, script, _read_version(root) or name)
    else:
        # Windows without the installer's manifest: a plain checkout such as C:\esp-idf-5.3.5, or one under ~\esp or C:\Espressif\frameworks
        roots = win_roots if win_roots is not None else [os.path.join(home, "esp"), "C:\\", r"C:\Espressif\frameworks"]
        for base in roots:
            for script in sorted(glob.glob(os.path.join(base, "esp-idf*", "export.ps1")), reverse=True):
                root = os.path.dirname(script)
                name = os.path.basename(root)[len("esp-idf"):].lstrip("-v")
                return Idf("export", root, script, _read_version(root) or name)
    return None


# -- running commands --------------------------------------------------
def _psq(text):
    return "'" + text.replace("'", "''") + "'"


def _idf_py_command(argv, env=None, which=None):
    """`idf.py ...` as something Windows can start. idf.py is a Python script: Unix runs it through its #! line, but CreateProcess
    cannot ([WinError 193] "not a valid Win32 application"; a bare "idf.py" resolves to the script, not to the idf.py.exe launcher
    the ESP-IDF installer also puts on PATH). So: use the launcher by its full path when there is one; otherwise run the script with
    the Python of the active ESP-IDF environment (IDF_PYTHON_ENV_PATH, which ESP-IDF's export sets) or the first python on PATH.
    Anything that is not idf.py is returned unchanged."""
    env = os.environ if env is None else env
    which = which or shutil.which
    if not argv or argv[0] != "idf.py":
        return list(argv)
    script = which("idf.py")
    if not script and env.get("IDF_PATH"):
        candidate = os.path.join(env["IDF_PATH"], "tools", "idf.py")
        script = candidate if os.path.isfile(candidate) else None
    if not script:
        return list(argv)               # let the caller report "cannot run idf.py" as before
    if script.lower().endswith(".exe"):
        # ESP-IDF's installer puts a real launcher, idf.py.exe, on PATH; a bare "idf.py" would find the script before it
        return [script] + list(argv[1:])
    python = ""
    if env.get("IDF_PYTHON_ENV_PATH"):
        python = os.path.join(env["IDF_PYTHON_ENV_PATH"], "Scripts", "python.exe")
        if not os.path.isfile(python):
            python = ""
    python = python or which("python") or sys.executable
    return [python, script] + list(argv[1:])


def wrap(idf, argv, windows=None):
    """Wrap a command so it runs with ESP-IDF activated."""
    windows = (os.name == "nt") if windows is None else windows
    if idf.kind == "active":
        return _idf_py_command(argv) if windows else list(argv)
    if windows:
        script = (f". {_psq(idf.activation)} *> $null; {argv[0]} "
                  + " ".join(_psq(a) for a in argv[1:])
                  + "; exit $LASTEXITCODE")
        return ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-Command", script]
    return ["bash", "-c",
            f". {shlex.quote(idf.activation)} >/dev/null 2>&1; "
            f"exec {shlex.join(argv)}"]


def child_env(env=None):
    """Environment for ESP-IDF commands, without the MSYS/MinGW variables.

    Git Bash sets MSYSTEM, and then idf.py prints a warning and exits 0
    without doing anything, which would look like a successful build.
    """
    env = os.environ if env is None else env
    return {k: v for k, v in env.items()
            if not k.upper().startswith(("MSYS", "MINGW"))}


# A flavor changes how the same board and profile are built, through one more settings overlay
# (PurrOS/sdkconfig.flavor.<name>). "standard" is no overlay. "vm": no radio, a W5500 Ethernet
# controller instead (plan4.md), for running in the emulator.
FLAVORS = ("standard", "vm")


# The official shell compiled into an image (plan7.md): the Windows 10 Mobile style one (no overlay) or the Android 2.2 style one.
SHELLS = ("w10m", "android", "type", "wheel")


def build_dir_name(board, profile, flavor="standard", shell="w10m"):
    return f"build/{board}-{profile}" + ("" if flavor == "standard" else f"-{flavor}") + ("" if shell == "w10m" else f"-{shell}")


def idf_args(board, profile, flavor="standard", shell="w10m"):
    d = build_dir_name(board, profile, flavor, shell)
    overlays = ["sdkconfig.defaults", f"sdkconfig.board.{board}", f"sdkconfig.profile.{profile}"]
    if shell != "w10m":
        overlays.append(f"sdkconfig.shell.{shell}")
    if flavor != "standard":
        overlays.append(f"sdkconfig.flavor.{flavor}")
    defaults = ";".join(overlays)
    return ["idf.py", "-B", d, "-D", f"IDF_TARGET={BOARDS[board]}",
            "-D", f"SDKCONFIG={d}/sdkconfig",
            "-D", f"SDKCONFIG_DEFAULTS={defaults}"]


# -- project checks ----------------------------------------------------
def project_problems(project, board, profile, flavor="standard", shell="w10m"):
    """Files the build needs that are missing, as readable strings."""
    needed = ["CMakeLists.txt", "sdkconfig.defaults", f"sdkconfig.board.{board}",
              f"sdkconfig.profile.{profile}", f"partitions/{board}.csv"]
    if flavor != "standard":
        needed.append(f"sdkconfig.flavor.{flavor}")
    if shell != "w10m":
        needed.append(f"sdkconfig.shell.{shell}")
    return [f"{PROJECT_DIR}/{n} is missing" for n in needed
            if not os.path.isfile(os.path.join(project, n))]


def _project(ctx):
    return os.path.join(ctx.repo_root, PROJECT_DIR)


def _require_idf(ctx):
    idf = find_idf()
    if idf is None:
        ctx.error("ESP-IDF not found. Install it, or open an ESP-IDF shell. "
                  "Run 'coreos check' for details.")
        return None
    if idf.version and idf.version != IDF_VERSION:
        ctx.warn(f"ESP-IDF {idf.version} found, {IDF_VERSION} expected")
    return idf


# -- actions -----------------------------------------------------------
def check(ctx):
    bad = 0
    idf = find_idf()
    if idf is None:
        ctx.error("ESP-IDF: not found")
        bad += 1
    else:
        where = {"active": "active shell", "manifest": "installer manifest",
                 "export": "export.sh"}[idf.kind]
        ctx.ok(f"ESP-IDF: {idf.path or '(from PATH)'} via {where}")
        if not idf.version:
            ctx.warn(f"version unknown, {IDF_VERSION} expected")
        elif idf.version != IDF_VERSION:
            ctx.warn(f"version {idf.version}, {IDF_VERSION} expected")
        else:
            ctx.ok(f"version {idf.version}")
    project = _project(ctx)
    if not os.path.isdir(project):
        ctx.error(f"{PROJECT_DIR}/ does not exist")
        return 1
    for board in BOARDS:
        for profile in PROFILES:
            problems = project_problems(project, board, profile)
            if problems:
                bad += 1
                ctx.error(f"{board}/{profile}:")
                for line in problems:
                    ctx.info(f"    {line}")
            else:
                ctx.ok(f"{board}/{profile}: ready to build")
    return 1 if bad else 0


# The base version embedded in dev builds' version string (not the signed release version --
# see `coreos package --version` for that). Bump by hand when it's actually worth bumping;
# the trailing build number below is what actually changes on every build.
DEV_VERSION_BASE = "0.2.0"


def next_build_number(project):
    """A counter that goes up by one every build, so a serial log's version string alone
    says which attempt it came from. Local to this machine (PurrOS/build/ is gitignored),
    not meant to mean anything across machines or clones."""
    path = os.path.join(project, "build", ".build_number")
    n = 0
    try:
        with open(path, encoding="utf-8") as fh:
            n = int(fh.read().strip() or "0")
    except (OSError, ValueError):
        n = 0
    n += 1
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(str(n))
    return n


def cmake_cache_mismatch(bdir, project):
    """True when `bdir` holds CMake state created for another source or build path (for example, copied from another machine)."""
    cache = os.path.join(bdir, "CMakeCache.txt")
    if not os.path.isfile(cache):
        return os.path.isfile(os.path.join(bdir, "build.ninja"))
    want_src = os.path.normcase(os.path.realpath(project))
    want_dir = os.path.normcase(os.path.realpath(bdir))
    try:
        with open(cache, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                for key, want in (("CMAKE_HOME_DIRECTORY:INTERNAL=", want_src),
                                  ("CMAKE_CACHEFILE_DIR:INTERNAL=", want_dir)):
                    if line.startswith(key):
                        got = os.path.normcase(os.path.realpath(line[len(key):].strip()))
                        if got != want:
                            return True
    except OSError:
        return False
    return False


def build(ctx, board, profile, clean, flavor="standard", shell="w10m"):
    project = _project(ctx)
    problems = project_problems(project, board, profile, flavor, shell)
    if problems:
        ctx.error(f"cannot build {board}/{profile}{'' if flavor == 'standard' else '/' + flavor}:")
        for line in problems:
            ctx.info(f"    {line}")
        return 1
    idf = _require_idf(ctx)
    if idf is None:
        return 1
    bdir = os.path.join(project, build_dir_name(board, profile, flavor, shell))
    stale = not clean and os.path.isdir(bdir) and cmake_cache_mismatch(bdir, project)
    if (clean or stale) and os.path.isdir(bdir):
        ctx.info(f"removing {bdir}" + (" (stale CMake cache from another path)" if stale else ""))
        shutil.rmtree(bdir)
    build_number = next_build_number(project)
    project_ver = f"internaldirty{DEV_VERSION_BASE}-{build_number}"
    ctx.info(f"building {board}/{profile} into {bdir} (version {project_ver})")
    code = ctx.run(wrap(idf, idf_args(board, profile, flavor, shell) +
                        ["-D", f"PROJECT_VER={project_ver}", "build"]), cwd=project,
                   env=child_env(),
                   log_path=os.path.join(bdir, "purrstrap-build.log"))
    if code != 0:
        ctx.error(f"build failed (exit code {code})")
        return code
    ctx.ok("build finished")
    try:
        with open(os.path.join(bdir, "project_description.json"),
                  encoding="utf-8") as fh:
            name = json.load(fh).get("project_name", "")
    except (OSError, ValueError):
        name = ""
    for rel in (f"{name}.bin" if name else "", "bootloader/bootloader.bin",
                "partition_table/partition-table.bin", "flash_args"):
        if rel and os.path.isfile(os.path.join(bdir, rel)):
            ctx.info(f"    {os.path.join(bdir, rel)}")
    return 0


def clean(ctx, board, profile):
    bdir = os.path.join(_project(ctx), build_dir_name(board, profile))
    if not os.path.isdir(bdir):
        ctx.info(f"nothing to clean: {bdir} does not exist")
        return 0
    shutil.rmtree(bdir)
    ctx.ok(f"removed {bdir}")
    return 0


def size(ctx, board, profile):
    project = _project(ctx)
    if not os.path.isdir(os.path.join(project, build_dir_name(board, profile))):
        ctx.error(f"no build for {board}/{profile}. Run 'coreos build' first.")
        return 1
    idf = _require_idf(ctx)
    if idf is None:
        return 1
    return ctx.run(wrap(idf, idf_args(board, profile) + ["size"]), cwd=project,
                   env=child_env())


def package(ctx, board, profile, version, out, shell="w10m"):
    """Wrap an already-built profile's binary into an unsigned PURR image container, ready
    for `keys sign`, so it can be published as a release asset (OTA/SPEC.md section 5)."""
    if profile not in PACKAGE_KIND:
        ctx.error(f"{profile}: nothing to package (it is flashed directly, never downloaded)")
        return 1
    project = _project(ctx)
    bdir = os.path.join(project, build_dir_name(board, profile, "standard", shell))
    binpath = os.path.join(bdir, "purros.bin")
    if not os.path.isfile(binpath):
        ctx.error(f"no build for {board}/{profile}. Run 'coreos build' first.")
        return 1
    with open(binpath, "rb") as fh:
        payload = fh.read()

    image_type, name = PACKAGE_KIND[profile]
    chip_id = CHIP_IDS[BOARDS[board]]
    image = pimg.make_image(name, version, image_type, 0, payload, chip_id)

    dest = out or os.path.join(bdir, f"{name}.kitt")
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "wb") as fh:
        fh.write(image)
    ctx.ok(f"{dest}: {len(image)} bytes ({name} {version}, unsigned)")
    ctx.info(f"sign it: purrstrap keys sign --key <role>.key --image {dest} --key-id <id>")
    return 0


# component name -> PURR_MOD_* subtype (purr_abi.h / commands.c's s_net_install_components).
# These are raw ESP app images (kernel) or the boot package's own blob format (bootpkg,
# already wrapped by `bootpkg build`) -- plain opaque payload bytes either way, since
# net_install's partition-level write path never parses the payload itself, only the
# bootloader does, later, when it tries to boot the partition. All PURR_ROLE_BOOT-only.
COMPONENT_KIND = {"kernel": pimg.MOD_KERNEL, "loader": pimg.MOD_LOADER, "bootloader": pimg.MOD_BOOTLOADER}


TEST_DEBUG_MARKER = b"PURR-TEST-DEBUG-BUILD-NEVER-SHIP"   # PurrOS/main/purr_testdbg.c: full debug access over USB, TEST builds only


def package_component(ctx, component, file, version, board, out, test_build=False):
    """Wraps an already-built raw binary (the standalone kernel, the recovery loader) into
    an unsigned PURR_IMG_MODULE container with the matching PURR_MOD_* subtype, ready for
    `keys sign` -- the same partition-level shape `netinstall <component>` already expects
    (OTA/SPEC.md section 3), so it can be published in the recovery manifest alongside
    kittenos/coreos. Unlike `coreos package` (IMG_OS/IMG_RECOVERY, the whole system), this is
    for the components net_install writes straight into a raw partition."""
    if component not in COMPONENT_KIND:
        ctx.error(f"unknown component {component!r}. Known: {', '.join(COMPONENT_KIND)}")
        return 1
    if not os.path.isfile(file):
        ctx.error(f"{file}: no such file")
        return 1
    with open(file, "rb") as fh:
        payload = fh.read()
    if TEST_DEBUG_MARKER in payload and not test_build:
        ctx.error(f"{file} is a TEST BUILD (it carries the debug-access console, PURR_TEST_DEBUG): it must never be released. "
                  "A bench image for your own device needs --test-build, and a release tool never passes it")
        return 1

    chip_id = CHIP_IDS[BOARDS[board]]
    image = pimg.make_image(component, version, pimg.IMG_MODULE, COMPONENT_KIND[component],
                            payload, chip_id)

    dest = out or f"{component}.cat"
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "wb") as fh:
        fh.write(image)
    ctx.ok(f"{dest}: {len(image)} bytes ({component} {version}, unsigned)")
    ctx.info("sign it: purrstrap keys sign --key boot.key --image "
             f"{dest} --key-id <id>")
    return 0


# slot name -> (image_type, module subtype) the partition may hold, as
# bootloader/SPEC.md section 3.1 and purr_slotverify.c define them.
SLOT_KIND = {"kernel": (pimg.IMG_MODULE, pimg.MOD_KERNEL),
             "kittenos": (pimg.IMG_RECOVERY, 0),
             "loader": (pimg.IMG_MODULE, pimg.MOD_LOADER)}
TRAILER_SIZE = 4096     # PURR_TRAILER_SIZE in purr_trailer.h


def _partition(project, board, name):
    """(offset, size) of a partition from the board's CSV, or None."""
    path = os.path.join(project, "partitions", f"{board}.csv")
    try:
        with open(path, encoding="utf-8") as fh:
            for line in fh:
                line = line.split("#", 1)[0].strip()
                cols = [c.strip() for c in line.split(",")]
                if len(cols) >= 5 and cols[0] == name:
                    return int(cols[3], 0), int(cols[4], 0)
    except OSError:
        pass
    return None


def slot_image(ctx, file, board, slot, out):
    """Cut a signed kernel/kittenos/loader container into a flashable image of the whole
    partition: the ESP app image at offset 0, erased flash, and the container header copied
    into the last sector as the signature trailer (bootloader/SPEC.md section 3.1). For
    development flashing with esptool; the installers (net_install, the recovery loader) write
    the same layout themselves."""
    if slot not in SLOT_KIND:
        ctx.error(f"unknown slot {slot!r}. Known: {', '.join(SLOT_KIND)}")
        return 1
    try:
        with open(file, "rb") as fh:
            data = fh.read()
    except OSError as err:
        ctx.error(f"{file}: {err}")
        return 1
    if not pimg.is_purr_image(data) or len(data) < pimg.HEADER_SIZE:
        ctx.error(f"{file}: not a PURR container")
        return 1

    f = pimg.parse_header(data)
    chip, image_type, flags = f[3], f[4], f[6]
    payload_offset, payload_size = f[pimg.IX_PAYLOAD_OFFSET], f[pimg.IX_PAYLOAD_SIZE]
    want_type, want_sub = SLOT_KIND[slot]
    if image_type != want_type or (want_type == pimg.IMG_MODULE and (flags & 0xFF) != want_sub):
        ctx.error(f"{file}: this container is not a {slot} image (type {image_type}, "
                  f"subtype {flags & 0xFF})")
        return 1
    if chip != CHIP_IDS[BOARDS[board]]:
        ctx.error(f"{file}: built for chip id {chip}, but {board} is {BOARDS[board]}")
        return 1
    if payload_offset < pimg.HEADER_SIZE or payload_offset > TRAILER_SIZE or \
            payload_offset + payload_size > len(data):
        ctx.error(f"{file}: inconsistent payload offset/size")
        return 1

    part = _partition(_project(ctx), board, slot)
    if part is None:
        ctx.error(f"no {slot} partition in {PROJECT_DIR}/partitions/{board}.csv")
        return 1
    offset, size = part
    if payload_size > size - TRAILER_SIZE:
        ctx.error(f"the image ({payload_size} bytes) does not fit the {slot} partition "
                  f"({size - TRAILER_SIZE} bytes once the {TRAILER_SIZE}-byte trailer is reserved)")
        return 1

    payload = data[payload_offset:payload_offset + payload_size]
    trailer = data[:pimg.HEADER_SIZE]
    blob = payload + b"\xff" * (size - TRAILER_SIZE - len(payload)) + \
        trailer + b"\xff" * (TRAILER_SIZE - len(trailer))
    assert len(blob) == size

    dest = out or f"{slot}_slot.bin"
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    with open(dest, "wb") as fh:
        fh.write(blob)
    signed = any(f[pimg.IX_SIGNATURE])
    ctx.ok(f"{dest}: {size} bytes for the {slot} partition at {offset:#x} "
           f"({'signed' if signed else 'UNSIGNED: sign it first with keys sign'})")
    ctx.info(f"flash it with: python -m esptool --chip {BOARDS[board]} write_flash {offset:#x} {dest}")
    return 0


_BOARD = Param("board", "choice", default="tdeck_plus", choices=tuple(BOARDS),
               help="the board to build for (it decides the chip)")
_PROFILE = Param("profile", "choice", default="full", choices=PROFILES,
                help="minimal = recovery loader, recovery = KittenOS, full = normal system")

SCRIPT = Script(
    name="coreos",
    title="Core OS",
    description="Build the PURR OS base system (PurrOS/) with ESP-IDF.",
    actions=(
        Action("check", "Check", check,
               help="report ESP-IDF and project status without building"),
        Action("build", "Build", build,
               help="build one board and profile",
               params=(_BOARD, _PROFILE,
                       Param("clean", "bool", default=False,
                             help="delete the build directory first"),
                       Param("flavor", "choice", default="standard", choices=FLAVORS,
                             help="standard, or vm: no radio, a W5500 Ethernet controller instead"),
                       Param("shell", "choice", default="w10m", choices=SHELLS,
                             help="the official shell to compile in: w10m, android (Froyo), type (the Playtime launcher) or wheel (the Click Wheel, the Type shell with an iPod-style face)"))),
        Action("clean", "Clean", clean,
               help="delete one build directory", params=(_BOARD, _PROFILE)),
        Action("size", "Size", size,
               help="show memory use of an existing build",
               params=(_BOARD, _PROFILE)),
        Action("package", "Package", package,
               help="wrap a built recovery/full binary into an unsigned PURR image, ready to sign",
               params=(_BOARD, _PROFILE,
                       Param("version", "str", required=True, help='e.g. "1.2.0"'),
                       Param("out", "path", default="",
                             help="output file (default: <board>-<profile> build dir)"),
                       Param("shell", "choice", default="w10m", choices=SHELLS,
                             help="the shell the build was made with"))),
        Action("package-component", "Package a partition-level component", package_component,
               help="wrap a built kernel/loader binary into an unsigned PURR_IMG_MODULE, "
                    "ready to sign",
               params=(Param("component", "choice", required=True,
                             choices=tuple(COMPONENT_KIND),
                             help="which component this file is"),
                       Param("file", "path", required=True,
                             help="the already-built raw binary to wrap"),
                       Param("version", "str", required=True, help='e.g. "1.2.0"'),
                       _BOARD,
                       Param("out", "path", default="",
                             help="output file (default: <component>.cat)"),
                       Param("test_build", "bool", default=False,
                             help="allow a TEST BUILD (debug-access console) for a bench device; never for a release"))),
        Action("slot-image", "Cut a flashable slot image", slot_image,
               help="turn a signed kernel/kittenos/loader container into a whole-partition "
                    "image with its signature trailer, for esptool",
               params=(Param("file", "path", required=True,
                             help="the signed container (.cat / .kitt)"),
                       _BOARD,
                       Param("slot", "choice", required=True, choices=tuple(SLOT_KIND),
                             help="which partition it is for"),
                       Param("out", "path", default="",
                             help="output file (default: <slot>_slot.bin)"))),
    ),
)
