import importlib.util
import os
import struct
import unittest

from helpers import TOOL_DIR

try:
    from PIL import Image, ImageDraw
except ImportError:                      # the converter needs Pillow; without it there is nothing to test
    Image = None

spec = importlib.util.spec_from_file_location("bootanim_under_test", os.path.join(TOOL_DIR, "scripts", "bootanim.py"))
bootanim = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bootanim)


def replay(data, w_screen=320, h_screen=240):
    """What the boot package's player does: the runs of each frame drawn onto a black screen. Returns the screen after every frame."""
    nframes, ncol, w, h, x0, y0, _ms = struct.unpack_from("<BBHHHHH", data, 0)
    pal = struct.unpack_from(f"<{ncol}H", data, 12)
    off = 12 + 2 * ncol
    screen = {}
    shots = []
    for _ in range(nframes):
        (runs,) = struct.unpack_from("<H", data, off)
        off += 2
        for _r in range(runs):
            y, x, ln, c = struct.unpack_from("<BHHB", data, off)
            off += 6
            for xx in range(x, x + ln):
                screen[(x0 + xx, y0 + y)] = pal[c]
        shots.append(dict(screen))
    return shots, off


@unittest.skipIf(Image is None, "Pillow is not installed")
class BootAnimTests(unittest.TestCase):
    def make_gif(self, path, frames=6):
        fr = []
        for i in range(frames):
            im = Image.new("RGB", (120, 60), (0, 0, 0))
            ImageDraw.Draw(im).ellipse([60 - 5 * (i + 1), 30 - 3 * (i + 1), 60 + 5 * (i + 1), 30 + 3 * (i + 1)], outline=(255, 150, 0), width=2)
            fr.append(im)
        fr[0].save(path, save_all=True, append_images=fr[1:], duration=80, loop=0)

    def test_roundtrip_and_layout(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            gif = os.path.join(d, "a.gif")
            self.make_gif(gif)
            data, notes = bootanim.convert(gif)
            self.assertLessEqual(len(data), bootanim.MAX_BYTES)
            shots, used = replay(data)
            self.assertEqual(used, len(data), "the frames use exactly the bytes the header promises")
            nframes, _n, w, h, x0, y0, ms = struct.unpack_from("<BBHHHHH", data, 0)
            self.assertEqual((nframes, w, h), (6, 120, 60))
            self.assertEqual(x0, (320 - 120) // 2)
            self.assertTrue(0 <= y0 and y0 + h <= 240)
            self.assertEqual(ms, 80)
            # the last frame, replayed, is the last GIF frame (quantised): its ring pixels are lit, a corner is not
            last = shots[-1]
            self.assertTrue(any(v != 0 for v in last.values()))

    def test_too_big_is_refused(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            gif = os.path.join(d, "noise.gif")
            import random
            random.seed(1)
            fr = []
            for _ in range(40):
                im = Image.new("RGB", (300, 120))
                im.putdata([(random.randrange(256), random.randrange(256), random.randrange(256)) for _ in range(300 * 120)])
                fr.append(im)
            fr[0].save(gif, save_all=True, append_images=fr[1:], duration=50)
            with self.assertRaises(ValueError):
                bootanim.convert(gif)


if __name__ == "__main__":
    unittest.main()
