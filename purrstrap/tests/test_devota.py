"""dev ota (a build wrapped, signed and hosted in one step) and the status layer a control program reads."""
import http.client
import json
import os
import tempfile
import threading
import unittest

from helpers import make_ctx
from scripts import dev, keys
from lib import image as pimg


class Ota(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.repo = os.path.join(self.tmp, "repo")
        self.bins = {}
        for comp in ("kernel", "loader", "kittenos"):
            path = os.path.join(self.tmp, comp + ".bin")
            with open(path, "wb") as fh:
                fh.write((comp.encode() + b"-bytes-") * 40)
            self.bins[comp] = path
        os.environ["PURRSTRAP_KEY_PASSWORD"] = "test-pass"
        keydir = os.path.join(self.tmp, "keys")
        os.makedirs(keydir)
        self.key = os.path.join(keydir, "boot.key")
        ctx, out = make_ctx(self.tmp)
        self.assertEqual(keys.generate(ctx, "boot", keydir, 3), 0, out.getvalue())

    def tearDown(self):
        os.environ.pop("PURRSTRAP_KEY_PASSWORD", None)

    def run_ota(self, **kw):
        ctx, out = make_ctx(self.tmp)
        args = dict(dir=self.repo, board="tdeck_plus", version="1.3.0", key=self.key, key_id=3, kernel_bin=self.bins["kernel"],
                    loader_bin=self.bins["loader"], kittenos_bin=self.bins["kittenos"])
        args.update(kw)
        return dev.ota(ctx, **args), out.getvalue()

    def test_publishes_signed_images_at_the_given_version(self):
        rc, out = self.run_ota()
        self.assertEqual(rc, 0, out)
        st = dev.recovery_status(self.repo)["boards"]["tdeck_plus"]
        got = {c["component"]: c for c in st}
        self.assertEqual(sorted(got), ["kernel", "kittenos", "loader"])
        for c in got.values():
            self.assertEqual(c["version"], "1.3.0")
            self.assertEqual(c["key_id"], 3)
            self.assertTrue(c["signed"])
        text = open(os.path.join(self.repo, "recovery", "recovery.manifest")).read()
        self.assertIn("component=kernel", text)
        self.assertIn("version=1.3.0", text)

    def test_a_wrong_password_publishes_nothing(self):
        os.environ["PURRSTRAP_KEY_PASSWORD"] = "wrong"
        rc, _ = self.run_ota()
        self.assertNotEqual(rc, 0)
        self.assertEqual(dev.recovery_status(self.repo)["boards"], {})

    def test_the_password_variable_is_put_back(self):
        os.environ["PURRSTRAP_KEY_PASSWORD"] = "test-pass"
        self.run_ota()
        self.assertEqual(os.environ.get("PURRSTRAP_KEY_PASSWORD"), "test-pass")

    def test_one_component_only(self):
        rc, _ = self.run_ota(loader_bin="", kittenos_bin="")
        self.assertEqual(rc, 0)
        self.assertEqual([c["component"] for c in dev.recovery_status(self.repo)["boards"]["tdeck_plus"]], ["kernel"])

    def test_a_second_build_replaces_the_first(self):
        self.run_ota(version="1.3.0")
        self.run_ota(version="1.3.1")
        got = {c["component"]: c["version"] for c in dev.recovery_status(self.repo)["boards"]["tdeck_plus"]}
        self.assertEqual(set(got.values()), {"1.3.1"})

    def test_nothing_to_publish_is_an_error(self):
        rc, _ = self.run_ota(kernel_bin="", loader_bin="", kittenos_bin="")
        self.assertNotEqual(rc, 0)

    def test_a_bad_version_is_refused(self):
        rc, _ = self.run_ota(version="one")
        self.assertNotEqual(rc, 0)

    def test_unsigned_is_marked_as_such(self):
        rc, _ = self.run_ota(unsigned=True)
        self.assertEqual(rc, 0)
        self.assertFalse(dev.recovery_status(self.repo)["boards"]["tdeck_plus"][0]["signed"])


class Status(unittest.TestCase):
    def test_the_server_reports_what_was_fetched(self):
        tmp = tempfile.mkdtemp()
        repo = os.path.join(tmp, "repo")
        os.makedirs(os.path.join(repo, "recovery"))
        with open(os.path.join(repo, "recovery", "kernel-tdeck_plus.cat"), "wb") as fh:
            fh.write(pimg.make_image("kernel", "1.3.0", pimg.IMG_MODULE, 0, b"x" * 64, pimg.CHIP_ESP32S3))
        dev.build_recovery_manifests(repo)
        dev._Handler.repo, dev._Handler.name, dev._Handler.repo_id, dev._Handler.quiet = os.path.abspath(repo), "t", "id1", True
        dev._Handler.total, dev._Handler.devices = 0, {}
        dev._Handler.recent.clear()
        srv = dev._Server(("127.0.0.1", 0), dev._Handler)
        port = srv.server_address[1]
        dev._Handler.port = port
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        try:
            c = http.client.HTTPConnection("127.0.0.1", port)
            c.request("GET", "/recovery/recovery.manifest")
            self.assertEqual(c.getresponse().status, 200)
            c = http.client.HTTPConnection("127.0.0.1", port)
            c.request("GET", "/recovery/nope.bin")
            self.assertEqual(c.getresponse().status, 404)
            c = http.client.HTTPConnection("127.0.0.1", port)
            c.request("GET", "/purr/v1/status.json")
            r = c.getresponse()
            self.assertEqual(r.status, 200)
            st = json.loads(r.read())
        finally:
            srv.shutdown()
            srv.server_close()
        self.assertEqual(st["recovery"]["boards"]["tdeck_plus"][0]["version"], "1.3.0")
        dev_state = st["requests"]["devices"]["127.0.0.1"]
        self.assertEqual(dev_state["fetched"], {"/recovery/recovery.manifest": 1})       # only the 200s count as fetched
        self.assertEqual([r["code"] for r in st["requests"]["recent"]][:2], [200, 404])


if __name__ == "__main__":
    unittest.main()


class Channels(Ota):
    """OTA/channels/stable and beta: where the files live in the repository, and what a channel folder records."""

    def setUp(self):
        super().setUp()
        self.fake_root = os.path.join(self.tmp, "root")
        os.makedirs(self.fake_root)
        self._root, self._git = dev.repo_root, dev.git_id
        dev.repo_root = lambda: self.fake_root          # a channel folder is made under a throwaway repo root, never the real one
        dev.git_id = lambda: "a1b2c3d4"

    def tearDown(self):
        dev.repo_root, dev.git_id = self._root, self._git
        super().tearDown()

    def test_a_channel_publishes_into_its_folder(self):
        rc, out = self.run_ota(channel="beta", version="1.3.1", dir=os.path.join(self.tmp, "ignored"))
        self.assertEqual(rc, 0, out)
        folder = os.path.join(self.fake_root, "OTA", "channels", "beta")
        self.assertTrue(os.path.isfile(os.path.join(folder, "recovery", "recovery.manifest")))
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "ignored")))
        with open(os.path.join(folder, "build-info-tdeck_plus.json")) as fh:
            info = json.load(fh)
        self.assertEqual((info["channel"], info["version"], info["git"]), ("beta", "1.3.1", "a1b2c3d4"))
        self.assertIn("kernel", info["components"])
        self.assertIn("git a1b2c3d4", out)

    def test_stable_and_beta_stay_apart(self):
        self.assertEqual(self.run_ota(channel="stable", version="1.3.0")[0], 0)
        self.assertEqual(self.run_ota(channel="beta", version="1.3.1")[0], 0)
        for ch, ver in (("stable", "1.3.0"), ("beta", "1.3.1")):
            with open(os.path.join(self.fake_root, "OTA", "channels", ch, "recovery", "recovery.manifest")) as fh:
                text = fh.read()
            self.assertIn(ver, text)
            self.assertNotIn("1.3.1" if ch == "stable" else "1.3.0", text)

    def test_an_unknown_channel_is_refused(self):
        rc, out = self.run_ota(channel="nightly")
        self.assertNotEqual(rc, 0)
        self.assertIn("channel is one of", out)
        self.assertFalse(os.path.exists(os.path.join(self.fake_root, "OTA")))

    def test_no_channel_leaves_the_repository_alone(self):
        self.assertEqual(self.run_ota()[0], 0)
        self.assertFalse(os.path.exists(os.path.join(self.fake_root, "OTA")))
        self.assertFalse(any(n.startswith("build-info") for n in os.listdir(self.repo)))


class ChannelModules(Channels):
    """The command modules and kernel modules travel with the system image into the channel folder."""

    def test_modules_are_published_with_the_build(self):
        mods = os.path.join(self.tmp, "mods")
        os.makedirs(mods)
        for name in ("fs", "login"):
            with open(os.path.join(mods, name + ".cat"), "wb") as fh:
                fh.write(pimg.make_image(name, "1.3.0", pimg.IMG_MODULE, 0, name.encode() * 64, pimg.CHIP_ANY))
        with open(os.path.join(mods, "notes.txt"), "w") as fh:
            fh.write("not a module")
        rc, out = self.run_ota(channel="beta", version="1.3.0", modules=mods)
        self.assertEqual(rc, 0, out)
        with open(os.path.join(self.fake_root, "OTA", "channels", "beta", "recovery", "modules.manifest")) as fh:
            text = fh.read()
        self.assertIn("fs", text)
        self.assertIn("login", text)
        self.assertNotIn("notes", text)
