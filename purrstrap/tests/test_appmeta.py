"""The app-meta footer (plan1.md D19, "Icons"): what purrstrap writes is what the device's parser (purr_appmeta.c) accepts, and the manifest fields are checked."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(HERE, ".."))

from lib import appmeta, image as pimg          # noqa: E402


def png(path, w, h, rgba=(200, 30, 30, 255)):
    raw = b"".join(b"\0" + bytes(rgba) * w for _ in range(h))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


class Footer(unittest.TestCase):
    def test_size_and_roundtrip_with_a_picture(self):
        pic = bytes(range(256)) * 27                                   # 6912 bytes
        pic = pic[:48 * 48 * 3]
        payload = b"\x11" * 300
        full, trailer = appmeta.attach(payload, pimg.HEADER_SIZE, "files", pic)
        self.assertEqual(len(full), 300 + appmeta.SIZE)
        self.assertEqual(trailer, pic)
        image = pimg.make_image("x", "1.0.0", pimg.IMG_APP, appmeta.IMGF_APP_META, full, pimg.CHIP_ANY) + trailer
        got = appmeta.parse(image, pimg.HEADER_SIZE, len(full))
        self.assertEqual(got, {"generic": "files", "picture": pic})
        flags = pimg.parse_header(image)[6]
        self.assertTrue(flags & appmeta.IMGF_APP_META)
        self.assertEqual(flags & 0xFF, 0)                              # the subtype byte is untouched

    def test_name_only(self):
        full, trailer = appmeta.attach(b"\x22" * 100, pimg.HEADER_SIZE, "music")
        self.assertEqual(trailer, b"")
        image = pimg.make_image("x", "1.0.0", pimg.IMG_APP, appmeta.IMGF_APP_META, full, pimg.CHIP_ANY)
        self.assertEqual(appmeta.parse(image, pimg.HEADER_SIZE, len(full)), {"generic": "music", "picture": None})

    def test_the_picture_is_signed_through_the_footer(self):
        pic = b"\x01" * (48 * 48 * 3)
        full, trailer = appmeta.attach(b"\x33" * 80, pimg.HEADER_SIZE, "photos", pic)
        image = bytearray(pimg.make_image("x", "1.0.0", pimg.IMG_APP, appmeta.IMGF_APP_META, full, pimg.CHIP_ANY) + trailer)
        image[-1] ^= 1                                                 # one bit of the picture
        self.assertIsNone(appmeta.parse(bytes(image), pimg.HEADER_SIZE, len(full)))
        hdr = pimg.parse_header(bytes(image))
        self.assertEqual(hdr[12], hashlib.sha256(full).digest())       # the payload hash covers the footer, so the picture's hash is signed

    def test_bad_input(self):
        with self.assertRaises(ValueError):
            appmeta.attach(b"x", pimg.HEADER_SIZE, "")
        with self.assertRaises(ValueError):
            appmeta.attach(b"x", pimg.HEADER_SIZE, "Files")
        with self.assertRaises(ValueError):
            appmeta.attach(b"x", pimg.HEADER_SIZE, "a" * 16)
        with self.assertRaises(ValueError):
            appmeta.attach(b"x", pimg.HEADER_SIZE, "files", b"\0" * 100)

    def test_vocabulary_is_the_firmware_list(self):
        import re
        src = open(os.path.join(ROOT, "PurrOS", "main", "purr_ui_icons.c")).read()
        fw = re.findall(r'"([a-z]+)"', re.search(r"k_vocab\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1))
        self.assertEqual(appmeta.vocabulary(ROOT), fw)
        self.assertIsNone(appmeta.check_name("", fw))
        self.assertIsNone(appmeta.check_name("music", fw))
        self.assertIn("not one of", appmeta.check_name("musik", fw))


class Manifest(unittest.TestCase):
    def setUp(self):
        sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
        import importlib.util
        spec = importlib.util.spec_from_file_location("apps_under_test", os.path.join(HERE, "..", "scripts", "apps.py"))
        self.apps = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.apps)
        self.tmp = tempfile.TemporaryDirectory()

        class Ctx:
            repo_root = ROOT
            errors = []
            def error(self, m): self.errors.append(m)
        self.ctx = Ctx()
        self.ctx.errors = []

    def tearDown(self):
        self.tmp.cleanup()

    def meta(self, display):
        return self.apps._app_meta(self.ctx, self.tmp.name, {"display": display}, "manifest.toml")

    def test_nothing_said_changes_nothing(self):
        self.assertIsNone(self.meta({"name": "Clock", "icon": ""}))

    def test_name_only_and_unknown_name(self):
        self.assertEqual(self.meta({"icon": "clock"}), ("clock", None))
        self.assertEqual(self.meta({"icon": "nonsense"}), 1)
        self.assertIn("not one of", self.ctx.errors[0])

    def test_picture(self):
        png(os.path.join(self.tmp.name, "icon.png"), 48, 48)
        g, pic = self.meta({"icon": "tools", "icon_image": "icon.png"})
        self.assertEqual((g, len(pic)), ("tools", 48 * 48 * 3))
        self.assertEqual(self.meta({"icon_image": "icon.png"})[0], "app")        # a picture with no name is the generic app

    def test_wrong_size_and_missing_file(self):
        png(os.path.join(self.tmp.name, "big.png"), 64, 64)
        self.assertEqual(self.meta({"icon_image": "big.png"}), 1)
        self.assertIn("exactly 48x48", self.ctx.errors[-1])
        self.assertEqual(self.meta({"icon_image": "nope.png"}), 1)


if __name__ == "__main__":
    unittest.main()
