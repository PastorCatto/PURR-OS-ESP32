"""The security database on the publishing side: the same rules as the device reads, the image it makes, and the manifest entry."""
import importlib.util
import os
import tempfile
import unittest

from helpers import make_ctx
from lib import image as pimg
from scripts import dev

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))


def _load(name):
    spec = importlib.util.spec_from_file_location(name + "_under_test", os.path.join(HERE, "..", "scripts", name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


secdb = _load("secdb")
keys = _load("keys")

HEAD = "purrsecdb 1\nserial 2\nissued 2026-12-24\n"


class Parsing(unittest.TestCase):
    def test_the_built_in_database_reads(self):
        with open(os.path.join(ROOT, secdb.BUILTIN), "rb") as fh:
            db = secdb.parse(fh.read())
        self.assertGreaterEqual(db["serial"], 1)

    def test_blocks_and_limits(self):
        db = secdb.parse(HEAD + "# note\nblock cheattool * Sends your files away.\nblockhash " + "AB" * 32 + " Drains it.\nlimit flood 400\n")
        self.assertEqual(db["blocks"][0], ("cheattool", "*", "", "Sends your files away."))
        self.assertEqual(db["blocks"][1], ("", "", "ab" * 32, "Drains it."))
        self.assertEqual(db["limits"], {"flood": 400})

    def test_damaged_files_are_refused(self):
        for bad in ("", "serial 3\n", "purrsecdb 2\nserial 3\nissued 2026-12-24\n", "purrsecdb 1\nissued 2026-12-24\n",
                    HEAD + "serial 3\n", HEAD + "block ../x * Why.\n", HEAD + "block a *\n", HEAD + "block a one.two Why.\n",
                    HEAD + "blockhash 1234 Why.\n", HEAD + "limit flood 10\n", HEAD + "block a * Why \u00e9.\n",
                    HEAD + "block a * " + "x" * 220 + "\n", "#" * 9000):
            with self.assertRaises(secdb.SecdbError, msg=repr(bad[:60])):
                secdb.parse(bad)


class Publishing(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.db = os.path.join(self.tmp, "db.secdb")
        with open(self.db, "w", newline="\n") as fh:
            fh.write(HEAD + "block cheattool * Sends your files away.\n")

    def build(self):
        ctx, out = make_ctx(self.tmp)
        image = os.path.join(self.tmp, "secdb.cat")
        self.assertEqual(secdb.package(ctx, self.db, image), 0, out.getvalue())
        return image

    def test_the_image_is_a_data_module_for_every_chip(self):
        with open(self.build(), "rb") as fh:
            data = fh.read()
        f = pimg.header_fields(pimg.parse_header(data))
        self.assertEqual((f["name"], f["version"], f["image_type"], f["flags"], f["chip_id"]),
                         ("secdb", "26.12.24", pimg.IMG_MODULE, pimg.MOD_SECDB, pimg.CHIP_ANY))
        with open(self.db, "rb") as fh:
            self.assertEqual(data[f["payload_offset"]:], fh.read())

    def test_only_a_signed_database_is_published(self):
        image = self.build()
        repo = os.path.join(self.tmp, "repo")
        ctx, out = make_ctx(self.tmp)
        empty = dict(dir=repo, board="tdeck_plus", kernel="", kittenos="", loader="", bootpkg="", legal="", modules="")
        self.assertNotEqual(dev.recovery(ctx, secdb=image, **empty), 0)
        self.assertIn("not signed", out.getvalue())

        old = os.environ.get("PURRSTRAP_KEY_PASSWORD")
        os.environ["PURRSTRAP_KEY_PASSWORD"] = "throwaway"
        try:
            ctx, out = make_ctx(self.tmp)
            self.assertEqual(keys.generate(ctx, "boot", os.path.join(self.tmp, "k"), 3), 0, out.getvalue())
            signed = os.path.join(self.tmp, "signed.cat")
            self.assertEqual(keys.sign(ctx, os.path.join(self.tmp, "k", "boot.key"), 3, image, signed), 0, out.getvalue())
        finally:
            if old is None:
                os.environ.pop("PURRSTRAP_KEY_PASSWORD", None)
            else:
                os.environ["PURRSTRAP_KEY_PASSWORD"] = old
        ctx, out = make_ctx(self.tmp)
        self.assertEqual(dev.recovery(ctx, secdb=signed, **empty), 0, out.getvalue())
        with open(os.path.join(repo, "recovery", "recovery.manifest")) as fh:
            entry = [s for s in fh.read().split("\n\n") if s.startswith("component=secdb\n")]
        self.assertEqual(len(entry), 1)
        for line in ("version=26.12.24", "chip=any", "board=any"):
            self.assertIn(line, entry[0].split("\n"))


if __name__ == "__main__":
    unittest.main()
