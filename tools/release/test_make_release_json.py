import hashlib, json, os, sys, tempfile, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_release_json as m


def stanza(name, data, board="tdeck_plus"):
    return "component=%s\nversion=1.2\nchip=esp32s3\nboard=%s\nfile=%s\nsize=%d\nsha256=%s\nkey=3\n\n" % (
        name, board, name + ".bin", len(data), hashlib.sha256(data).hexdigest())


class T(unittest.TestCase):
    def make(self, tamper=False):
        d = tempfile.mkdtemp(dir=os.environ.get("TMPDIR"))
        os.makedirs(os.path.join(d, "JJ1"))
        data = b"kernel-bytes"
        with open(os.path.join(d, "JJ1", "kernel.bin"), "wb") as f:
            f.write(b"X" + data[1:] if tamper else data)
        with open(os.path.join(d, "JJ1", "recovery.manifest"), "w") as f:
            f.write("# c\n" + stanza("kernel", data))
        return d

    def test_ok(self):
        idx, pr = m.build(self.make())
        self.assertEqual(pr, [])
        self.assertEqual(idx["schema_version"], 1)
        self.assertEqual(idx["components"][0]["component"], "kernel")
        self.assertIn("tdeck_plus", idx["boards"])

    def test_tamper(self):
        idx, pr = m.build(self.make(True))
        self.assertTrue(any("sha256" in p for p in pr))

    def test_missing(self):
        d = self.make()
        os.remove(os.path.join(d, "JJ1", "kernel.bin"))
        self.assertTrue(m.build(d)[1])


if __name__ == "__main__":
    unittest.main()
