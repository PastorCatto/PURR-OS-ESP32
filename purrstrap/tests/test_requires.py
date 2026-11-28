"""The [requires] table of an app manifest reaches the repository index (plan6.md: one listing per app)."""
import os
import tempfile
import unittest

from scripts import dev


class RequiresBlock(unittest.TestCase):
    def manifest(self, text):
        fd, path = tempfile.mkstemp(suffix=".toml")
        with os.fdopen(fd, "w") as fh:
            fh.write(text)
        self.addCleanup(os.unlink, path)
        return path

    def test_game(self):
        r = dev._requires_from_manifest(self.manifest(
            'name="x"\n[requires]\nscreen="required"\nmin_w=320\nmin_h=240\npsram_kb=2048\ninput=["keys","bogus"]\n'))
        self.assertEqual(r, {"screen": "required", "min_w": 320, "min_h": 240, "psram_kb": 2048, "input": "keys"})

    def test_none_and_junk(self):
        self.assertEqual(dev._requires_from_manifest(self.manifest('name="x"\n')), {})
        r = dev._requires_from_manifest(self.manifest('[requires]\nscreen="huge"\nmin_w=-4\nram_kb="a"\n'))
        self.assertEqual(r, {})


if __name__ == "__main__":
    unittest.main()
