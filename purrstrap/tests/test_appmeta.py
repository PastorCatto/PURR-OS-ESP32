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
from helpers import make_ctx                    # noqa: E402
import importlib.util                           # noqa: E402

_spec = importlib.util.spec_from_file_location("modules_appmeta_under_test", os.path.join(HERE, "..", "scripts", "modules.py"))
modules = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(modules)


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


class Declaration(unittest.TestCase):
    """The permissions an app declares (purr_appmeta.h; plan6.md, permissions): what the tool writes is what the kernel reads, and the names are the kernel's."""

    def test_the_names_are_the_kernels_table(self):
        import re
        src = open(os.path.join(ROOT, "PurrOS", "components", "coreos", "src", "purr_perm.c")).read()
        table = re.search(r"k_perm\[PURR_PERM_COUNT\]\s*=\s*\{(.*?)\n\};", src, re.S).group(1)
        self.assertEqual(list(appmeta.PERMISSIONS), re.findall(r'\{"([a-z-]+)",', table))

    def test_bits(self):
        self.assertEqual(appmeta.perm_bits([]), 0)
        self.assertEqual(appmeta.perm_bits(["network", "keep-awake"]), (1 << 12) | 1)
        self.assertEqual(appmeta.perm_bits(["mic", "mic"]), 1 << 11)
        with self.assertRaises(ValueError):
            appmeta.perm_bits(["netwrok"])

    def test_the_block_is_found_before_the_trailer_and_the_footer(self):
        block = struct.pack("<IIII", *appmeta.decl_words(0x1234))
        code = b"\x90" * 64 + block + b"PBSS" + struct.pack("<I", 16)
        full, _ = appmeta.attach(code, pimg.HEADER_SIZE, "clock")
        for payload, flags in ((code, appmeta.IMGF_APP_PERMS), (full, appmeta.IMGF_APP_PERMS | appmeta.IMGF_APP_META)):
            image = pimg.make_image("x", "1.0.0", pimg.IMG_APP, flags, payload, pimg.CHIP_ANY)
            self.assertEqual(appmeta.parse_decl(image, pimg.HEADER_SIZE, len(payload), flags), 0x1234)
        self.assertIsNone(appmeta.parse_decl(image, pimg.HEADER_SIZE, len(full), appmeta.IMGF_APP_META))       # no flag: an older package
        bad = b"\x90" * 64 + struct.pack("<IIII", appmeta.DECL_MAGIC, 2, 0, 0) + b"PBSS" + struct.pack("<I", 0)
        self.assertIsNone(appmeta.parse_decl(bytes(pimg.HEADER_SIZE) + bad, pimg.HEADER_SIZE, len(bad), appmeta.IMGF_APP_PERMS))


@unittest.skipUnless(modules.find_tool("xtensa-esp32s3-elf", "gcc"), "the ESP32-S3 toolchain is not on this machine")
class BuiltDeclaration(unittest.TestCase):
    """A real build: the declaration is inside the module, the .bss starts after it, and a manifest slip stops the build."""

    SOURCE = """
#include <stdint.h>
volatile int zeroed[4];
const void *x_entry(void) { return (const void *)&zeroed; }
"""

    def build(self, requests, name="x"):
        tmp = tempfile.mkdtemp()
        with open(os.path.join(tmp, "x.c"), "w") as fh:
            fh.write(self.SOURCE)
        with open(os.path.join(tmp, "manifest.toml"), "w") as fh:
            fh.write('name = "%s"\nversion = "1.0.0"\nentry = "x_entry"\n[permissions]\nrequests = %s\n' % (name, requests))
        ctx, out = make_ctx(ROOT)
        cat = os.path.join(tmp, "x.cat")
        rc = modules.build(ctx, "any", os.path.join(tmp, "x.c"), "x_entry", "app", "x", "1.0.0", cat)
        return rc, out.getvalue(), (open(cat, "rb").read() if rc == 0 else b"")

    def test_the_manifest_beside_the_source_is_declared(self):
        rc, log, data = self.build('["network", "audio"]')
        self.assertEqual(rc, 0, log)
        hdr = pimg.parse_header(data)
        flags, off, size = hdr[6], hdr[pimg.IX_PAYLOAD_OFFSET], hdr[pimg.IX_PAYLOAD_SIZE]
        self.assertTrue(flags & appmeta.IMGF_APP_PERMS)
        self.assertEqual(appmeta.parse_decl(data, off, size, flags), appmeta.perm_bits(["network", "audio"]))
        payload = data[off:off + size]
        self.assertEqual(payload[-8:-4], b"PBSS")
        entry, ndata = struct.unpack_from("<II", payload)
        ncode = struct.unpack_from("<I", payload, 8 + 4 * ndata)[0]
        code = payload[12 + 4 * ndata + 4 * ncode:-8]                  # what the loader copies into memory
        self.assertEqual(code[-16:-12], struct.pack("<I", appmeta.DECL_MAGIC))
        # the entry returns the address of zeroed, which the linker put after the whole module: the declaration cannot overlap the .bss
        lit = [struct.unpack_from("<I", code, i)[0] for i in range(0, len(code) - 16, 4)]
        self.assertTrue(any(v >= len(code) for v in lit if v < 0x10000), "no reference past the module's end")

    def test_no_requests_declares_nothing_and_a_wrong_name_stops_the_build(self):
        rc, log, data = self.build("[]")
        self.assertEqual(rc, 0, log)
        hdr = pimg.parse_header(data)
        self.assertEqual(appmeta.parse_decl(data, hdr[pimg.IX_PAYLOAD_OFFSET], hdr[pimg.IX_PAYLOAD_SIZE], hdr[6]), 0)
        rc, log, _ = self.build('["internet"]')
        self.assertEqual(rc, 1)
        self.assertIn("unknown permission", log)
        rc, log, _ = self.build("[]", name="y")
        self.assertEqual(rc, 1)
        self.assertIn("describes", log)


if __name__ == "__main__":
    unittest.main()
