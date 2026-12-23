"""Tests for check_frames.py, on a small ELF made here. Run: python3 -m unittest discover -s tools -p 'test_check_frames.py'"""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_frames

BASE = 0x42000000


def entry(frame):
    """The three bytes of `entry a1, frame`."""
    imm = frame // 8
    return bytes((0x36, 0x01 | ((imm & 0xF) << 4), imm >> 4))


def make_elf(funcs):
    """A minimal ELF32: sections null, .text, .symtab, .strtab. funcs is [(name, code bytes)]."""
    text, names, syms = b"", b"\x00", struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
    for name, code in funcs:
        syms += struct.pack("<IIIBBH", len(names), BASE + len(text), len(code), 0x12, 0, 1)      # STB_GLOBAL, STT_FUNC, section 1
        names += name.encode() + b"\x00"
        text += code
    head = 52
    offs = [head, head + len(text), head + len(text) + len(syms)]
    shoff = offs[2] + len(names)
    sh = struct.pack("<IIIIIIIIII", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    sh += struct.pack("<IIIIIIIIII", 0, 1, 0x6, BASE, offs[0], len(text), 0, 0, 4, 0)            # .text: PROGBITS, ALLOC | EXECINSTR
    sh += struct.pack("<IIIIIIIIII", 0, 2, 0, 0, offs[1], len(syms), 3, 1, 4, 16)                 # .symtab, strings in section 3
    sh += struct.pack("<IIIIIIIIII", 0, 3, 0, 0, offs[2], len(names), 0, 0, 1, 0)                 # .strtab
    ident = b"\x7fELF" + bytes((1, 1, 1)) + b"\x00" * 9
    header = ident + struct.pack("<HHIIIIIHHHHHH", 2, 94, 1, BASE, 0, shoff, 0, head, 0, 0, 40, 4, 0)
    assert len(header) == head
    return header + text + syms + names + sh


class FrameTests(unittest.TestCase):
    def test_frames_are_read_from_the_prologue(self):
        elf = make_elf([("decoder_info", entry(4272) + b"\x1d\xf0"), ("small", entry(32) + b"\x1d\xf0"), ("leaf", b"\x1d\xf0\x00")])
        self.assertEqual(check_frames.frames(elf), [(4272, "decoder_info"), (32, "small"), (0, "leaf")])

    def test_the_biggest_frame_an_entry_can_make(self):
        self.assertEqual(check_frames.frame_of(entry(32760)), 32760)

    def test_entry_on_another_register_is_not_a_frame(self):
        self.assertEqual(check_frames.frame_of(bytes((0x36, 0x42, 0x00))), 0)

    def test_a_file_that_is_not_an_elf_is_refused(self):
        for bad in (b"", b"\x7fELF", b"MZ" + b"\x00" * 100, make_elf([])[:60]):
            with self.assertRaises(ValueError):
                check_frames.elf_functions(bad)


if __name__ == "__main__":
    unittest.main()
