#!/usr/bin/env python3
"""tools/check_engine_ids.py on a small repository and content tree written
here: a constant every world pins at its id passes; one a world pins at
another id (the 2730/3096 zbuffer_model case), names bare, or whose id a world
gives to another name fails; a misspelt name no world states fails; a world
that has neither the name nor the id is fine.

    python3 tools/test_check_engine_ids.py
"""

import contextlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_engine_ids as cei  # noqa: E402


def put(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


TABLE_HEAD = "// a world's param ids\n\n0=stabattack\n"


class EngineIds(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="check_engine_ids_")
        self.repo = os.path.join(self.root, "repo")
        self.content = os.path.join(self.root, "content")
        os.makedirs(self.repo)
        subprocess.run(["git", "init", "-q", self.repo], check=True)
        put(self.content, "pack/osrs243/param.pack", TABLE_HEAD + "2730=param_2730\n")
        put(self.content, "pack/osrs1/varp.pack", "168=varp_option_music\n")

    def tearDown(self):
        shutil.rmtree(self.root, ignore_errors=True)

    def run_check(self, header, extras_table):
        put(self.repo, "src/engine/ids.h", header)
        subprocess.run(["git", "-C", self.repo, "add", "-A"], check=True)
        put(self.content, "pack/torirs_extras/param.pack", extras_table)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = cei.check(self.repo, self.content)
        return rc, out.getvalue()

    ZB = "#define TORIRS_PARAM_ZBUFFER_MODEL %d /* engine-id param zbuffer_model */\n"

    def test_pinned_where_the_world_pins_it(self):
        rc, out = self.run_check(self.ZB % 3096, TABLE_HEAD + "2730=param_2730\n3096=zbuffer_model\n")
        self.assertEqual(rc, 0, out)
        self.assertIn("(torirs_extras)", out)

    def test_the_world_pins_it_elsewhere(self):
        rc, out = self.run_check(self.ZB % 2730, TABLE_HEAD + "2730=param_2730\n3096=zbuffer_model\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("pins zbuffer_model at 3096", out)
        self.assertIn("gives 2730 to param_2730", out)

    def test_bare_name_is_server_only(self):
        rc, out = self.run_check(self.ZB % 3096, TABLE_HEAD + "zbuffer_model\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("bare (server-only)", out)

    def test_the_id_taken_by_another_name(self):
        rc, out = self.run_check(self.ZB % 3096, TABLE_HEAD + "3096=zbuffer_model\n")
        self.assertEqual(rc, 0, out)
        put(self.content, "pack/osrs243/param.pack", TABLE_HEAD + "3096=some_jagex_param\n")
        rc, out = self.run_check(self.ZB % 3096, TABLE_HEAD + "3096=zbuffer_model\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("pack/osrs243/param.pack gives 3096 to some_jagex_param", out)

    def test_misspelt_name_checks_nothing_so_fails(self):
        rc, out = self.run_check(self.ZB.replace("zbuffer_model", "zbufer_model") % 3096,
                                 TABLE_HEAD + "3096=zbuffer_model\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("no world's param.pack names zbufer_model", out)

    def test_other_types_and_a_world_without_the_type(self):
        header = "#define RS_CS2_VARP_MUSIC_VOLUME 168 /* engine-id varp varp_option_music */\n"
        rc, out = self.run_check(header, TABLE_HEAD)
        self.assertEqual(rc, 0, out)
        self.assertIn("(osrs1)", out)

    def test_no_constant_is_an_error(self):
        rc, out = self.run_check("#define X 1\n", TABLE_HEAD)
        self.assertEqual(rc, 2, out)


if __name__ == "__main__":
    unittest.main()
