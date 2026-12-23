#!/usr/bin/env python3
"""The board generator (plan1.md, "1.2 design" D4): one board file in, everything a build needs from it out.

    python3 tools/board/boardgen.py check  <board.toml>...        the problems of each file, in plain words
    python3 tools/board/boardgen.py build  <board.toml> --out DIR  writes sdkconfig.board.<id>, bootloader-sdkconfig.board.<id>, purr_caps.h and board.cmake into DIR
    python3 tools/board/boardgen.py list                           the boards in sdk/boards/

Standard library only (Python 3.11 or later: tomllib). The device data of a board (pins, buses, parts) is checked and written by the SDK
(sdk/purrsdk/boards.py: the kernel board file and /etc/board.conf); this module owns what the build derives from the rest of the file:
[board] chip and sizes, [memory], [flash], [ui], [capabilities] and [sdkconfig].
"""
import argparse
import os
import sys
import tomllib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
BOARDS = os.path.join(ROOT, "sdk", "boards")
PARTITIONS = os.path.join(ROOT, "PurrOS", "partitions")

SCHEMA_VERSION = 1
CHIPS = ("esp32s3", "esp32")
FLASH_MB = (4, 8, 16, 32)
PSRAM_MODES = ("oct", "quad", "none")
SHELLS = ("holo", "ipod", "type", "wheel", "none")
UI_MODES = ("android", "nav", "w10m")
FONT_SIZES = (12, 14, 16, 20, 28, 40)          # sizes the LVGL build can be given (lv_conf: CONFIG_LV_FONT_MONTSERRAT_<n>)
# The capabilities a board may claim (purr_caps.h gives each a PURR_CAP_<NAME>). Adding one is a change to this list, its doc and the C code that tests it.
CAPABILITIES = ("color_lcd", "epaper", "epaper_fast", "touch", "keyboard", "trackball", "wheel_input", "gamepad_input", "node_session", "eth_w5500", "lora", "gnss", "sd", "battery_gauge")
# A capability that needs a section of its own in the board file, so a claim cannot be made without the data behind it.
NEEDS_SECTION = {"touch": "touch", "keyboard": "keyboard"}
KNOWN_SECTIONS = {"board", "spi", "display", "keyboard", "touch", "buttons", "device", "partition", "game", "memory", "flash", "ui", "capabilities", "sdkconfig", "bootloader", "build"}


class BoardError(Exception):
    pass


def load(path):
    with open(path, "rb") as fh:
        return tomllib.load(fh)


def check(board, path=""):
    """Every problem of a board file (the parts this module owns), as a list of sentences."""
    errs = []
    b = board.get("board", {})
    for k in ("id", "name", "chip", "flash_mb"):
        if k not in b:
            errs.append("[board] needs %s" % k)
    bid = b.get("id", "")
    if bid and (not bid.replace("_", "").isalnum() or not bid.islower()):
        errs.append("[board] id %r: lower case letters, digits and _ only" % bid)
    if path and bid and os.path.splitext(os.path.basename(path))[0] != bid:
        errs.append("the file is called %s but the board id is %s" % (os.path.basename(path), bid))
    if b.get("chip") not in CHIPS:
        errs.append("[board] chip %r is not one of %s" % (b.get("chip"), ", ".join(CHIPS)))
    if b.get("flash_mb") not in FLASH_MB:
        errs.append("[board] flash_mb %r is not one of %s" % (b.get("flash_mb"), ", ".join(map(str, FLASH_MB))))
    mem = board.get("memory", {})
    psram_mb = b.get("psram_mb", 0)
    mode = mem.get("psram_mode", "none" if psram_mb == 0 else None)
    if mode not in PSRAM_MODES:
        errs.append("[memory] psram_mode %r is not one of %s" % (mode, ", ".join(PSRAM_MODES)))
    if mode == "none" and psram_mb:
        errs.append("[board] psram_mb is %s but [memory] psram_mode is none" % psram_mb)
    if mode in ("oct", "quad") and not psram_mb:
        errs.append("[memory] psram_mode is %s but [board] psram_mb is 0" % mode)
    if mem.get("psram_speed_mhz", 80) not in (40, 80, 120):
        errs.append("[memory] psram_speed_mhz must be 40, 80 or 120")
    flash = board.get("flash", {})
    table = flash.get("table")
    if not table:
        errs.append("[flash] needs table (a file in PurrOS/partitions/)")
    elif not os.path.isfile(os.path.join(PARTITIONS, table)):
        errs.append("[flash] table %r is not a file in PurrOS/partitions/" % table)
    ui = board.get("ui", {})
    if "default_mode" in ui and ui["default_mode"] not in UI_MODES:
        errs.append("[ui] default_mode %r is not one of %s" % (ui["default_mode"], ", ".join(UI_MODES)))
    if "shell" in ui and ui["shell"] not in SHELLS:
        errs.append("[ui] shell %r is not one of %s" % (ui["shell"], ", ".join(SHELLS)))
    for f in ui.get("fonts", []):
        if f not in FONT_SIZES:
            errs.append("[ui] font size %r is not one of %s" % (f, ", ".join(map(str, FONT_SIZES))))
    caps = board.get("capabilities", {}).get("list", [])
    for c in caps:
        if c not in CAPABILITIES:
            errs.append("[capabilities] %r is not a capability (%s)" % (c, ", ".join(CAPABILITIES)))
    if len(set(caps)) != len(caps):
        errs.append("[capabilities] a capability is listed twice")
    for c, sec in NEEDS_SECTION.items():
        if c in caps and sec not in board and b.get("device_data") != "kernel":
            errs.append("[capabilities] claims %s but the file has no [%s] section" % (c, sec))
    if "color_lcd" in caps and "epaper" in caps:
        errs.append("[capabilities] color_lcd and epaper cannot both be claimed")
    if "epaper_fast" in caps and "epaper" not in caps:
        errs.append("[capabilities] epaper_fast needs epaper")
    if "color_lcd" in caps and not ui.get("fonts") and ui.get("shell", "none") != "none":
        errs.append("[ui] a board with a shell needs fonts")
    for line in board.get("sdkconfig", {}).get("extra", []):
        if not (isinstance(line, str) and line.startswith("CONFIG_") and "=" in line):
            errs.append("[sdkconfig] extra %r must look like CONFIG_NAME=value" % (line,))
    unknown = set(board) - KNOWN_SECTIONS
    if unknown:
        errs.append("unknown section(s): %s" % ", ".join(sorted(unknown)))
    return errs


def sdkconfig_lines(board):
    """The CONFIG lines of the firmware's sdkconfig.board.<id>, in a fixed order."""
    b, mem, flash, ui = board["board"], board.get("memory", {}), board["flash"], board.get("ui", {})
    L = []
    L.append('CONFIG_IDF_TARGET="%s"' % b["chip"])
    L.append("CONFIG_ESPTOOLPY_FLASHSIZE_%dMB=y" % b["flash_mb"])
    L.append("CONFIG_PARTITION_TABLE_CUSTOM=y")
    L += ['CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions/%s"' % flash["table"], 'CONFIG_PARTITION_TABLE_FILENAME="partitions/%s"' % flash["table"]]
    L.append("CONFIG_PURR_BOARD_%s=y" % b["id"].upper())
    mode = mem.get("psram_mode", "none")
    if mode != "none":
        L += ["CONFIG_SPIRAM=y", "CONFIG_SPIRAM_MODE_%s=y" % mode.upper(), "CONFIG_SPIRAM_SPEED_%dM=y" % mem.get("psram_speed_mhz", 80)]
    if ui.get("lvgl_clib_malloc"):
        L.append("CONFIG_LV_USE_CLIB_MALLOC=y")
    L += ["CONFIG_LV_FONT_MONTSERRAT_%d=y" % f for f in ui.get("fonts", [])]
    if "default_mode" in ui:
        L.append('CONFIG_PURR_UI_DEFAULT_MODE="%s"' % ui["default_mode"])
    if mem.get("mbedtls_external"):
        L.append("CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y")
    if "malloc_always_internal" in mem:
        L.append("CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=%d" % mem["malloc_always_internal"])
    if mem.get("bss_external"):
        L.append("CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y")
    if ui.get("shell", "none") != "none":
        L.append("CONFIG_PURR_SHELL_%s=y" % ui["shell"].upper())
    L += board.get("sdkconfig", {}).get("extra", [])
    return [l for l in L if l]


def bootloader_lines(board):
    """The CONFIG lines of bootloader/sdkconfig.board.<id>: the flash size, and for boards whose bootloader is not built with the shared default table, the partition file."""
    b, bl, flash = board["board"], board.get("bootloader", {}), board["flash"]
    L = ["CONFIG_ESPTOOLPY_FLASHSIZE_%dMB=y" % b["flash_mb"]]
    if bl.get("partition_table_lines"):
        L += ['CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions/%s"' % flash["table"], 'CONFIG_PARTITION_TABLE_FILENAME="partitions/%s"' % flash["table"]]
    if "partition_table_offset" in bl:
        L.append("CONFIG_PARTITION_TABLE_OFFSET=%s" % bl["partition_table_offset"])
    L += bl.get("extra", [])
    return L


def caps_header(board):
    bid = board["board"]["id"]
    caps = board.get("capabilities", {}).get("list", [])
    out = ["/* generated by tools/board/boardgen.py from boards/%s.toml: do not edit */" % bid, "#ifndef PURR_CAPS_H", "#define PURR_CAPS_H", "",
           '#define PURR_BOARD_ID "%s"' % bid, "#define PURR_BOARD_FLASH_MB %d" % board["board"]["flash_mb"], "#define PURR_BOARD_PSRAM_MB %d" % board["board"].get("psram_mb", 0), ""]
    for c in CAPABILITIES:
        out.append("#define PURR_CAP_%s %d" % (c.upper(), 1 if c in caps else 0))
    return "\n".join(out + ["", "#endif", ""])


def cmake_fragment(board):
    caps = board.get("capabilities", {}).get("list", [])
    out = ["# generated by tools/board/boardgen.py: do not edit", 'set(PURR_BOARD_ID "%s")' % board["board"]["id"], "set(PURR_BOARD_CAPS %s)" % " ".join(caps)]
    for c in CAPABILITIES:
        out.append("set(PURR_CAP_%s %d)" % (c.upper(), 1 if c in caps else 0))
    return "\n".join(out) + "\n"


def build(path, out_dir):
    board = load(path)
    errs = check(board, path)
    if errs:
        raise BoardError("%s:\n  %s" % (path, "\n  ".join(errs)))
    os.makedirs(out_dir, exist_ok=True)
    bid = board["board"]["id"]
    files = {"sdkconfig.board.%s" % bid: "\n".join(sdkconfig_lines(board)) + "\n", "bootloader-sdkconfig.board.%s" % bid: "\n".join(bootloader_lines(board)) + "\n",
             "purr_caps.h": caps_header(board), "board.cmake": cmake_fragment(board)}
    for name, text in files.items():
        with open(os.path.join(out_dir, name), "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
    return sorted(files)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check")
    c.add_argument("files", nargs="+")
    bld = sub.add_parser("build")
    bld.add_argument("file")
    bld.add_argument("--out", required=True)
    sub.add_parser("list")
    a = ap.parse_args(argv)
    if a.cmd == "list":
        for n in sorted(os.listdir(BOARDS)):
            if n.endswith(".toml"):
                print(n[:-5])
        return 0
    if a.cmd == "check":
        bad = 0
        for f in a.files:
            errs = check(load(f), f)
            for e in errs:
                print("%s: %s" % (f, e))
            bad += bool(errs)
        return 1 if bad else 0
    try:
        print("wrote", ", ".join(build(a.file, a.out)), "to", a.out)
    except BoardError as e:
        print(e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
