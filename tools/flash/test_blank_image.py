import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import blank_image as bi  # noqa: E402


def table(rows):
    t = b""
    for name, off, size in rows:
        t += b"\xaa\x50" + struct.pack("<BBII", 1, 2, off, size) + name.encode().ljust(16, b"\0") + b"\0" * 4
    return t


ROWS = [("purrcfg", 0xF000, 0x2000), ("bootpkg", 0x12000, 0xE000), ("kittenos", 0x20000, 0x160000), ("kernel", 0x180000, 0x180000),
        ("loader", 0x300000, 0x160000), ("root", 0x461000, 0x38B000), ("drivers", 0x7EC000, 0x14000)]


class T(unittest.TestCase):
    def build(self, **kw):
        a = dict(table=table(ROWS), bootloader=b"\xe9" + b"b" * 100, purrcfg=b"cfg", bootpkg=b"bp", kernel_slot=b"K" * 0x180000,
                 kittenos_slot=b"N", loader_slot=b"L", drivers=b"D")
        a.update(kw)
        return bi.assemble(**a)

    def test_placement_and_size(self):
        img, _ = self.build()
        self.assertEqual(len(img), 8 << 20)
        self.assertEqual(img[0], 0xE9)
        self.assertEqual(img[0xA000:0xA002], b"\xaa\x50")
        self.assertEqual(img[0xF000:0xF003], b"cfg")
        self.assertEqual(img[0x180000], ord("K"))
        self.assertEqual(img[0x7EC000], ord("D"))
        self.assertEqual(set(img[0x461000:0x461100]), {0xFF})   # root stays blank

    def test_too_big_is_refused(self):
        with self.assertRaises(bi.BlankImageError):
            self.build(kernel_slot=b"K" * 0x180001)

    def test_container_instead_of_raw_bootloader_is_refused(self):
        with self.assertRaises(bi.BlankImageError):
            self.build(bootloader=b"PURR" + b"x" * 50)

    def test_missing_partition_and_old_layout(self):
        with self.assertRaises(bi.BlankImageError):
            self.build(table=table([r for r in ROWS if r[0] != "loader"]))
        with self.assertRaises(bi.BlankImageError):
            self.build(table=table(ROWS + [("ui_assets", 0x501000, 0x1000)]))


if __name__ == "__main__":
    unittest.main()
