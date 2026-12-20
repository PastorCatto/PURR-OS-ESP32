import os, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_ui_abi as c

B = ["fn:malloc", "fn:free", "data:lv_font_t:f12"]


class Lint(unittest.TestCase):
    def test_parse(self):
        t = "/* x\n SHELL_FN(skip) */\nSHELL_FN(malloc)\n  SHELL_DATA(lv_font_t, f12)\nSHELL_FN( free )\n"
        self.assertEqual(c.parse_def(t), ["fn:malloc", "data:lv_font_t:f12", "fn:free"])

    def test_same(self):
        self.assertEqual(c.compare(B, list(B), 2, 1, 2, 1), ([], [], 0))

    def test_append_is_a_minor_step(self):
        p, n, added = c.compare(B, B + ["fn:calloc", "fn:strlen"], 2, 1, 2, 1)
        self.assertEqual((p, added), ([], 2))

    def test_remove_without_bump_fails(self):
        p, n, added = c.compare(B, B[:2], 2, 1, 2, 1)
        self.assertEqual(len(p), 1)
        self.assertIn("position 2", p[0])

    def test_move_without_bump_fails(self):
        p, n, added = c.compare(B, ["fn:free", "fn:malloc", "data:lv_font_t:f12"], 2, 1, 2, 1)
        self.assertEqual(len(p), 1)

    def test_retype_fails(self):
        p, n, added = c.compare(B, ["fn:malloc", "fn:free", "data:lv_font_t:f14"], 2, 1, 2, 1)
        self.assertEqual(len(p), 1)

    def test_break_allowed_with_a_bump(self):
        p, n, added = c.compare(B, B[:2], 2, 1, 3, 1)
        self.assertEqual((p, len(n), added), ([], 1, 0))

    def test_version_down_and_min_up(self):
        self.assertEqual(len(c.compare(B, B, 2, 1, 1, 1)[0]), 1)
        self.assertEqual(len(c.compare(B, B, 2, 1, 2, 2)[0]), 1)
        self.assertEqual(c.compare(B, B, 2, 1, 3, 2)[0], [])


if __name__ == "__main__":
    unittest.main()
