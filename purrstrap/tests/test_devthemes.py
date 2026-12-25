import json
import os
import tempfile
import unittest

from helpers import TOOL_DIR  # noqa: E402,F401  (puts the tool's folder on the path)
from lib import image as pimg  # noqa: E402

import importlib.util

_spec = importlib.util.spec_from_file_location("dev_themes_under_test", os.path.join(os.path.dirname(__file__), "..", "scripts", "dev.py"))
dev = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(dev)


class Ctx:
    def __init__(self):
        self.errors = []

    def ok(self, *a):
        pass

    def warn(self, *a):
        pass

    def info(self, *a):
        pass

    def error(self, text):
        self.errors.append(text)


def package(path, itype, subtype, name, payload=b"x" * 64):
    with open(path, "wb") as fh:
        fh.write(pimg.make_image(name, "1.0.0", itype, subtype, payload, 9))


class ThemePublishTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = os.path.join(self.tmp.name, "repo")

    def tearDown(self):
        self.tmp.cleanup()

    def entries(self):
        return dev.build_index(self.repo, "t", "id")["apps"]

    def test_a_theme_is_listed_as_one_the_store_can_install(self):
        cat = os.path.join(self.tmp.name, "froyo.cat")
        package(cat, pimg.IMG_MODULE, pimg.MOD_SHELL, "froyo")
        ctx = Ctx()
        self.assertEqual(dev.publish(ctx, cat, self.repo, "Froyo", "Android 2.2", False, skin="android"), 0, ctx.errors)
        e = self.entries()[0]
        self.assertEqual((e["type"], e["dest"], e["category"], e["title"]), ("shell", "shell.cat", "android", "Froyo"))

    def test_a_theme_without_a_skin_gets_the_default_one(self):
        cat = os.path.join(self.tmp.name, "ipod.cat")
        package(cat, pimg.IMG_MODULE, pimg.MOD_SHELL, "ipod")
        self.assertEqual(dev.publish(Ctx(), cat, self.repo, "", "", False), 0)
        self.assertEqual(self.entries()[0]["category"], "w10m")

    def test_an_app_stays_an_app_and_takes_no_skin(self):
        cat = os.path.join(self.tmp.name, "hello.cat")
        package(cat, pimg.IMG_APP, 0, "hello")
        ctx = Ctx()
        self.assertEqual(dev.publish(ctx, cat, self.repo, "", "", False, skin="android"), 1)
        self.assertEqual(dev.publish(Ctx(), cat, self.repo, "", "", False), 0)
        self.assertNotIn("type", self.entries()[0])
        self.assertNotIn("category", self.entries()[0])

    def test_other_modules_are_refused(self):
        cat = os.path.join(self.tmp.name, "drv.cat")
        package(cat, pimg.IMG_MODULE, pimg.MOD_DRIVER, "drv")
        self.assertEqual(dev.publish(Ctx(), cat, self.repo, "", "", False), 1)


if __name__ == "__main__":
    unittest.main()
