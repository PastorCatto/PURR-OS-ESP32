"""The board generator (boardgen.py): every board file is sound, the generated build options are what the hand-written ones were, the capabilities agree with Kconfig, and each mistake is named."""
import copy
import os
import re
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import boardgen  # noqa: E402

ROOT = boardgen.ROOT
BOARDS = ("tdeck", "tdeck_plus", "waveshare154", "heltec_v3", "playtime")
GENERATED_ONLY = {'CONFIG_IDF_TARGET="esp32s3"', "CONFIG_PARTITION_TABLE_CUSTOM=y"}     # lines the generator always writes; some hand files lacked them because sdkconfig.defaults or the IDF default supplied them


def path(b):
    return os.path.join(boardgen.BOARDS, b + ".toml")


def hand_lines(b):
    with open(os.path.join(ROOT, "PurrOS", "sdkconfig.board." + b), encoding="utf-8") as fh:
        return {l.strip() for l in fh if l.strip() and not l.lstrip().startswith("#")}


class Boards(unittest.TestCase):
    def test_every_board_file_is_sound(self):
        for b in BOARDS:
            self.assertEqual(boardgen.check(boardgen.load(path(b)), path(b)), [], b)

    def test_the_generated_options_are_the_hand_written_ones(self):
        for b in BOARDS:
            gen = set(boardgen.sdkconfig_lines(boardgen.load(path(b))))
            hand = hand_lines(b)
            self.assertEqual(hand - gen, set(), "%s: a hand-written option the generator does not write" % b)
            self.assertEqual(gen - hand - GENERATED_ONLY, set(), "%s: an option the generator adds" % b)

    def test_the_bootloader_options_are_the_hand_written_ones(self):
        for b in BOARDS:
            with open(os.path.join(ROOT, "bootloader", "sdkconfig.board." + b), encoding="utf-8") as fh:
                hand = {l.strip() for l in fh if l.strip() and not l.lstrip().startswith("#")}
            self.assertEqual(set(boardgen.bootloader_lines(boardgen.load(path(b)))), hand, b)

    def test_the_capabilities_agree_with_kconfig(self):
        kconfig = open(os.path.join(ROOT, "PurrOS", "components", "kernel", "Kconfig"), encoding="utf-8").read()
        lcd = set(m.lower() for m in re.findall(r"PURR_BOARD_([A-Z0-9_]+)", re.search(r"config PURR_BOARD_COLOR_LCD.*?default y if ([^\n]+)", kconfig, re.S).group(1)))
        node = set(m.lower() for m in re.findall(r"PURR_BOARD_([A-Z0-9_]+)", re.search(r"config PURR_NODE_SERVICE_SESSION.*?default y if ([^\n]+)", kconfig, re.S).group(1)))
        for b in BOARDS:
            caps = boardgen.load(path(b)).get("capabilities", {}).get("list", [])
            self.assertEqual("color_lcd" in caps, b in lcd, b)
            self.assertEqual("node_session" in caps, b in node, b)
            self.assertEqual("epaper_fast" in caps, b == "waveshare154", b)

    def test_build_writes_the_three_files(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(boardgen.build(path("tdeck_plus"), d), ["board.cmake", "bootloader-sdkconfig.board.tdeck_plus", "purr_caps.h", "sdkconfig.board.tdeck_plus"])
            h = open(os.path.join(d, "purr_caps.h")).read()
            self.assertIn("#define PURR_CAP_COLOR_LCD 1", h)
            self.assertIn("#define PURR_CAP_EPAPER 0", h)
            self.assertIn('#define PURR_BOARD_ID "tdeck_plus"', h)
            self.assertIn("set(PURR_CAP_TOUCH 1)", open(os.path.join(d, "board.cmake")).read())


class Mistakes(unittest.TestCase):
    def base(self):
        return copy.deepcopy(boardgen.load(path("tdeck_plus")))

    def errs(self, b):
        return "\n".join(boardgen.check(b, path("tdeck_plus")))

    def test_each_mistake_is_named(self):
        b = self.base(); b["board"]["chip"] = "esp8266"
        self.assertIn("chip", self.errs(b))
        b = self.base(); b["board"]["flash_mb"] = 5
        self.assertIn("flash_mb", self.errs(b))
        b = self.base(); b["memory"]["psram_mode"] = "none"
        self.assertIn("psram_mb is 8", self.errs(b))
        b = self.base(); b["flash"]["table"] = "nope.csv"
        self.assertIn("not a file", self.errs(b))
        b = self.base(); b["capabilities"]["list"].append("hologram")
        self.assertIn("not a capability", self.errs(b))
        b = self.base(); b["capabilities"]["list"].append("color_lcd")
        self.assertIn("twice", self.errs(b))
        b = self.base(); b["capabilities"]["list"].append("epaper")
        self.assertIn("cannot both", self.errs(b))
        b = self.base(); del b["touch"]
        self.assertIn("no [touch] section", self.errs(b))
        b = self.base(); b["ui"]["shell"] = "windows"
        self.assertIn("shell", self.errs(b))
        b = self.base(); b["ui"]["fonts"] = [13]
        self.assertIn("font size", self.errs(b))
        b = self.base(); b["sdkconfig"] = {"extra": ["oops"]}
        self.assertIn("CONFIG_NAME", self.errs(b))
        b = self.base(); b["gizmo"] = {}
        self.assertIn("unknown section", self.errs(b))
        b = self.base(); b["board"]["id"] = "Other"
        self.assertIn("lower case", self.errs(b))
        self.assertIn("called tdeck_plus.toml", self.errs(b))


if __name__ == "__main__":
    unittest.main()
