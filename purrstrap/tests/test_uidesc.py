"""The UI description compiler (lib/uidesc.py): sound descriptions compile, every kind of mistake is named, and the blob is what the C reader (test_uidesc.c) is checked against."""
import os
import struct
import unittest

import helpers  # noqa: F401  (sets the import path)
from lib import uidesc

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
VIEWS = open(os.path.join(ROOT, "Apps", "messages", "ui", "views.toml"), encoding="utf-8").read()
DEFAULT = open(os.path.join(ROOT, "Apps", "messages", "ui", "default.toml"), encoding="utf-8").read()
IPOD = open(os.path.join(ROOT, "Apps", "messages", "ui", "ipod.toml"), encoding="utf-8").read()


def problems(profile_text, views_text=VIEWS):
    try:
        uidesc.compile_project(views_text, {"p": profile_text})
    except uidesc.UiDescError as e:
        return str(e)
    return ""


class CompileTests(unittest.TestCase):
    def test_the_messages_descriptions_are_sound(self):
        blobs = uidesc.compile_project(VIEWS, {"default": DEFAULT, "ipod": IPOD})
        self.assertEqual(sorted(blobs), ["default", "ipod"])
        magic, ver, n, soff, ssize = struct.unpack_from("<IHHII", blobs["default"], 0)
        self.assertEqual((magic, ver, n), (uidesc.MAGIC, 1, 5))
        self.assertEqual(len(blobs["default"]), soff + ssize)
        self.assertEqual(soff, uidesc.HDR + n * uidesc.REC)

    def test_a_screen_may_ask_for_an_accent_by_name(self):
        text = DEFAULT.replace('[screen.home]', '[screen.home]\naccent = "Teal"', 1)
        blobs = uidesc.compile_project(VIEWS, {"default": text})
        flags = blobs["default"][uidesc.HDR + 3]                         # the flags byte of the first record (home)
        self.assertEqual(flags, uidesc.ACCENTS.index("Teal") + 1)
        plain = uidesc.compile_project(VIEWS, {"default": DEFAULT})
        self.assertEqual(plain["default"][uidesc.HDR + 3], 0)            # none asked for: the system accent
        with self.assertRaises(uidesc.UiDescError):
            uidesc.compile_project(VIEWS, {"default": DEFAULT.replace('[screen.home]', '[screen.home]\naccent = "Chartreuse"', 1)})

    def test_a_link_must_open_a_real_screen_or_run_a_real_action(self):
        self.assertIn("not a screen", problems(DEFAULT.replace("New message|open:people", "New message|open:nowhere")))
        self.assertIn("not a declared action", problems(DEFAULT.replace("New message|open:people", "Boom|action:explode")))
        self.assertIn("must be", problems(DEFAULT.replace("New message|open:people", "no bar here")))

    def test_a_tap_may_be_a_field_of_the_row(self):
        self.assertEqual(problems(DEFAULT.replace("open:thread?thread={id}", "{id}")), "")
        self.assertIn("which the view does not give", problems(DEFAULT.replace("open:thread?thread={id}", "{nope}")))

    def test_a_chat_screen_is_a_list_painted_as_bubbles(self):
        chat = DEFAULT.replace('[screen.home]', '[screen.zero]\nkind = "chat"\nsource = "threads"\nrow_title = "{last}"\nrow_badge = "{unread}"\nrow_sub = "{name}"\n\n[screen.home]')
        blob = uidesc.compile_project(VIEWS, {"p": chat})["p"]
        kinds = [blob[uidesc.HDR + k * uidesc.REC + 2] for k in range(struct.unpack_from("<H", blob, 6)[0])]
        self.assertIn(4, kinds)
        self.assertIn("needs a source", problems(chat.replace('kind = "chat"\nsource = "threads"', 'kind = "chat"')))

    def test_home_is_the_first_screen(self):
        blob = uidesc.compile_project(VIEWS, {"p": DEFAULT.replace("[screen.home]", "[screen.zero]\nkind = \"compose\"\nsend = \"send\"\n\n[screen.home]")})["p"]
        n, soff = struct.unpack_from("<HI", blob, 6)[0], struct.unpack_from("<I", blob, 8)[0]
        first_id = struct.unpack_from("<H", blob, uidesc.HDR)[0]
        self.assertTrue(blob[soff + first_id:].startswith(b"home\0"))

    def test_a_template_may_use_only_what_the_view_gives(self):
        self.assertIn("{nope}", problems(DEFAULT.replace("{name}", "{nope}")))

    def test_a_screen_needs_a_real_view(self):
        self.assertIn("not a view", problems(DEFAULT.replace('source = "threads"', 'source = "ghosts"')))

    def test_a_tap_may_open_only_a_screen_that_exists(self):
        self.assertIn("not a screen", problems(DEFAULT.replace("open:thread", "open:nowhere")))

    def test_a_tap_may_run_only_a_declared_action(self):
        self.assertIn("not a declared action", problems(DEFAULT.replace("open:thread?thread={id}", "action:explode")))

    def test_compose_needs_a_send_action(self):
        self.assertIn("needs send", problems(DEFAULT.replace('send = "send"', 'send = "ghost"')))

    def test_there_must_be_a_home(self):
        self.assertIn("no screen called home", problems(DEFAULT.replace("[screen.home]", "[screen.start]")))

    def test_an_unknown_key_is_refused(self):
        self.assertIn("unknown key", problems(DEFAULT.replace('kind = "list"', 'kind = "list"\ncolour = "red"', 1)))

    def test_braces_can_be_literal(self):
        self.assertEqual(problems(DEFAULT.replace('"Messages"', '"Messages {{beta}}"', 1)), "")

    def test_the_c_source_names_the_table_the_runtime_reads(self):
        src = uidesc.c_source(uidesc.compile_project(VIEWS, {"default": DEFAULT}))
        self.assertIn("purr_app_ui_descs", src)
        self.assertIn('{"default", ui_blob_0,', src)



FORM_DIR = os.path.join(ROOT, "PurrOS", "components", "coreos", "test", "host", "uidesc_form")
FVIEWS = open(os.path.join(FORM_DIR, "views.toml"), encoding="utf-8").read()
FDEFAULT = open(os.path.join(FORM_DIR, "default.toml"), encoding="utf-8").read()


class FormTests(unittest.TestCase):
    def test_a_form_description_compiles_to_version_2(self):
        blob = uidesc.compile_project(FVIEWS, {"default": FDEFAULT})["default"]
        magic, ver, n, soff, ssize, eoff, ne, _ = struct.unpack_from("<IHHIIIHH", blob, 0)
        self.assertEqual((magic, ver, n, ne), (uidesc.MAGIC, 2, 2, 9))
        self.assertEqual(eoff, uidesc.HDR2 + n * uidesc.REC2)
        self.assertEqual(soff, eoff + ne * uidesc.EREC)
        self.assertEqual(len(blob), soff + ssize)

    def test_without_a_form_screen_the_blob_stays_version_1(self):
        self.assertEqual(struct.unpack_from("<H", uidesc.compile_project(VIEWS, {"d": DEFAULT})["d"], 4)[0], 1)

    def test_mistakes_in_elements_are_named(self):
        def bad(old, new):
            return problems(FDEFAULT.replace(old, new, 1), FVIEWS)
        self.assertIn("is not one of", bad('type = "toggle"', 'type = "dial"'))
        self.assertIn("not declared", bad('key = "volume"', 'key = "loudness"'))
        self.assertIn("min < max", bad("max = 100", "max = 0"))
        self.assertIn("at least two", bad('options = ["Auto", "2.4 GHz", "5 GHz"]', 'options = ["Auto"]'))
        self.assertIn("not a view", bad('source = "networks"', 'source = "nets"'))
        self.assertIn("which the view does not give", bad("{ssid}\"\nrow_value", "{nope}\"\nrow_value"))
        self.assertIn("not a declared action", bad("action:scan", "action:rescan"))
        self.assertIn("not a screen", bad("open:join", "open:nowhere"))
        self.assertIn("one of normal, primary, danger", bad('style = "primary"', 'style = "loud"'))
        self.assertIn("unknown key", bad('label = "Scan"', 'label = "Scan"\ncolour = "red"'))
        self.assertIn("needs label", bad('type = "button"\nlabel = "Scan"', 'type = "button"'))
        self.assertIn("belong to a form", problems("[screen.home]\nkind = \"detail\"\nsource = \"threads\"\n[[screen.home.element]]\ntype = \"section\"\nlabel = \"x\"", VIEWS))

    def test_a_form_needs_elements_and_takes_no_row_keys(self):
        self.assertIn("at least one", problems('[screen.home]\nkind = "form"\ntitle = "X"', FVIEWS))
        self.assertIn("not from source", problems('[screen.home]\nkind = "form"\nsource = "networks"\n[[screen.home.element]]\ntype = "section"\nlabel = "x"', FVIEWS))

if __name__ == "__main__":
    unittest.main()
