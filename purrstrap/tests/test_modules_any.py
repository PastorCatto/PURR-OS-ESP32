"""`--board any` (plan6.md, 1.2): one app for every device. The header says chip any, the toolchain is the ESP32-S3 one, and only apps may be built that way."""
import importlib.util
import os
import struct
import tempfile
import unittest

from helpers import TOOL_DIR, make_ctx

spec = importlib.util.spec_from_file_location("modules_any_under_test", os.path.join(TOOL_DIR, "scripts", "modules.py"))
modules = importlib.util.module_from_spec(spec)
spec.loader.exec_module(modules)
from lib import image as pimg  # noqa: E402

ROOT = os.path.abspath(os.path.join(TOOL_DIR, ".."))


class AnyBoardTests(unittest.TestCase):
    def test_any_is_a_board_with_the_chip_any_id(self):
        prefix, chip = modules.BOARDS["any"]
        self.assertEqual((prefix, chip), ("xtensa-esp32s3-elf", pimg.CHIP_ANY))

    def test_a_driver_cannot_be_built_for_any(self):
        ctx, out = make_ctx()
        rc = modules.build(ctx, "any", "x.c", "x_entry", "driver", "x", "1.0.0", "")
        self.assertEqual(rc, 1)
        self.assertIn("apps only", out.getvalue())

    @unittest.skipUnless(modules.find_tool("xtensa-esp32s3-elf", "gcc"), "the ESP32-S3 toolchain is not on this machine")
    def test_an_app_built_for_any_carries_chip_any(self):
        ctx, out = make_ctx(ROOT)
        cat = os.path.join(tempfile.mkdtemp(), "anytest.cat")
        rc = modules.build(ctx, "any", os.path.join(ROOT, "Apps", "hello", "hello_app.c"), "hello_app_entry", "app", "anytest", "1.0.0", cat)
        self.assertEqual(rc, 0, out.getvalue())
        data = open(cat, "rb").read()
        self.assertEqual(pimg.parse_header(data)[3], pimg.CHIP_ANY)


if __name__ == "__main__":
    unittest.main()
