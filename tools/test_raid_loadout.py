#!/usr/bin/env python3
"""Tests for tools/raid_agent/loadout.py's reading of a player save.

    python3 tools/test_raid_loadout.py

A save's `[container.<inv>]` and `[kept.<section>]` headers (lines the server
held because the content could not place them, torirs_server_save_kept.h)
are sections of their own: neither may be read into the section before it,
and a loadout made from a save keeps the held lines of what it keeps.
"""
import io
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "raid_agent"))

import loadout  # noqa: E402

SAVE = (
    "[player]\nname = seat1\n"
    "\n[inv]\n; <slot> = <obj> <count>\n0 = coins 5\n"
    "\n[worn]\n3 = bronze_sword 1\n"
    "\n[worn_var]\n3 coins = 2\n"
    "\n[container.tob_chests]\n2 = coins 50\n"
    "\n[varps]\nvarp281_tutorial = 1000\n"
    "\n[random]\nengine = 1\n"
    "\n[kept.inv]\n; held: this content could not place these lines. Loaded again when it can.\n"
    "1 = zz_renamed_sword 1\n"
    "\n[kept.inv_var]\n1 coins = 5 zz_renamed_sword\n"
    "\n[kept.varps]\nzz_held_varp = 7\n"
    "\n[kept.container.tob_chests]\n4 = zz_held 2\n"
)


class SectionsTest(unittest.TestCase):
    def test_every_header_is_its_own_section(self):
        got = loadout.sections(SAVE)
        self.assertEqual(got["worn_var"], ["3 coins = 2\n", "\n"])
        self.assertEqual(got["container.tob_chests"], ["2 = coins 50\n", "\n"])
        self.assertIn("1 = zz_renamed_sword 1\n", got["kept.inv"])
        self.assertNotIn("1 = zz_renamed_sword 1\n", got["random"])

    def test_a_loadout_keeps_the_held_lines_of_what_it_keeps(self):
        out = io.StringIO()
        loadout.write_kept_sections(out, loadout.sections(SAVE))
        text = out.getvalue()
        self.assertIn("[kept.inv]\n", text)
        self.assertIn("1 = zz_renamed_sword 1\n", text)
        self.assertIn("[kept.inv_var]\n1 coins = 5 zz_renamed_sword\n", text)
        self.assertIn("[kept.varps]\nzz_held_varp = 7\n", text)
        self.assertIn("[worn_var]\n3 coins = 2\n", text)
        # Not a section a loadout keeps, held or not.
        self.assertNotIn("container.tob_chests", text)
        self.assertNotIn("2 = coins 50", text)


class MergeVarpsTest(unittest.TestCase):
    """A loadout's [varps] follow the server's load: a name matches only its
    full spelling, an id is the varp the name table gives it."""

    NAMES = {281: "varp281_tutorial", 6402: "varp6402_bankpin_code"}

    def test_an_id_is_written_under_its_full_name(self):
        got = loadout.merge_varps(["varp281_tutorial = 5\n", "281 = 1000\n"], self.NAMES)
        self.assertEqual(got, [("varp281_tutorial", "1000")])

    def test_a_bare_name_is_not_the_prefixed_one(self):
        got = loadout.merge_varps(["varp6402_bankpin_code = 1\n", "bankpin_code = 2\n"], self.NAMES)
        self.assertEqual(got, [("varp6402_bankpin_code", "1"), ("bankpin_code", "2")])

    def test_a_name_is_not_matched_by_the_id_in_it(self):
        got = loadout.merge_varps(["varp281_tutorial = 1\n", "varp281_other = 2\n"], self.NAMES)
        self.assertEqual(got, [("varp281_tutorial", "1"), ("varp281_other", "2")])

    def test_an_id_the_table_does_not_name_stays_a_number(self):
        got = loadout.merge_varps(["7136 = 1\n"], self.NAMES)
        self.assertEqual(got, [("7136", "1")])


if __name__ == "__main__":
    unittest.main()
