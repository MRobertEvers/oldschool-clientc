#!/usr/bin/env python3
"""Tests for the rename table the cache upgrade writes (tools/cache_upgrade_names.py).

    python3 tools/test_cache_upgrade_renames.py

`<content>/port/renames.compack` holds `<type> <old>=<new>` for every record
that kept its id and changed its name, so a player save that names the old
one still loads it (docs/PACK_REVCONFIG.md "Names, not ids, on disk"). These
hold its rules: one line per old name (the server refuses two), a chain over
two upgrades resolves, a name live again is dropped (A->B then B->A), and a
name the tree authored on an id the old cache did not have is not a rename.

Everything is built under a temporary directory.
"""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import cache_upgrade_names as names  # noqa: E402


def entries(text):
    out = {}
    for ln in text.splitlines():
        m = names.RENAME_LINE.match(ln.split("//", 1)[0].strip())
        if m:
            key = (m.group(1), m.group(2))
            assert key not in out, f"two lines for {key}"
            out[key] = m.group(3)
    return out


def live(**kinds):
    return {k: set(v) for k, v in kinds.items()}


class MergeTest(unittest.TestCase):
    def test_a_new_table_gets_a_header_and_the_pairs(self):
        text = names.renames_merge("", [("obj", "old_sword", "new_sword")], live(obj={"new_sword"}), "241")
        self.assertTrue(text.startswith("// Renames"))
        self.assertEqual(entries(text), {("obj", "old_sword"): "new_sword"})

    def test_a_chain_over_two_upgrades_resolves_in_one_step(self):
        one = names.renames_merge("", [("obj", "a", "b")], live(obj={"b"}), "241")
        two = names.renames_merge(one, [("obj", "b", "c")], live(obj={"c"}), "242")
        self.assertEqual(entries(two), {("obj", "a"): "c", ("obj", "b"): "c"})

    def test_a_name_live_again_is_dropped_and_no_cycle_is_left(self):
        one = names.renames_merge("", [("varp", "a", "b")], live(varp={"b"}), "241")
        two = names.renames_merge(one, [("varp", "b", "a")], live(varp={"a"}), "242")
        self.assertEqual(entries(two), {("varp", "b"): "a"})

    def test_a_cycle_of_dead_names_goes_whole(self):
        text = names.renames_merge("", [("obj", "a", "b"), ("obj", "b", "a")], live(obj={"z"}), "x")
        self.assertEqual(entries(text), {})

    def test_one_line_per_old_name_the_later_wins(self):
        existing = "// hand-kept\nobj a=x // why\nobj a=y\n"
        text = names.renames_merge(existing, [("obj", "a", "z")], live(obj={"z"}), "243")
        self.assertEqual(entries(text), {("obj", "a"): "z"})
        self.assertIn("// hand-kept\n", text)
        self.assertEqual(text.count("obj a="), 1)

    def test_an_alias_type_is_the_same_type(self):
        text = names.renames_merge("namedobj a=b\n", [("obj", "a", "c")], live(obj={"c"}), "243")
        self.assertEqual(entries(text), {("obj", "a"): "c"})

    def test_a_var_name_is_live_only_as_spelled(self):
        # The server matches a save's name only as the table spells it: with
        # `a` live, a save's `varp448_a` is not it, and the line is read.
        text = names.renames_merge("", [("varp", "varp448_a", "varp448_b")], live(varp={"a"}), "x")
        self.assertEqual(entries(text), {("varp", "varp448_a"): "varp448_b"})

    def test_a_full_spelling_renamed_to_a_new_full_spelling(self):
        # What the content migration writes: Jagex's spelling to the tree's.
        text = names.renames_merge("", [("varp", "varp6402_bankpin_code", "varp_bankpin_code")],
                                   live(varp={"varp_bankpin_code"}), "x")
        self.assertEqual(entries(text), {("varp", "varp6402_bankpin_code"): "varp_bankpin_code"})

    def test_existing_lines_and_comments_stay_where_they_are(self):
        existing = "// header\nobj keep=me\n"
        text = names.renames_merge(existing, [("dbrow", "r1", "r2")], live(obj={"me"}, dbrow={"r2"}), "243")
        self.assertTrue(text.startswith("// header\nobj keep=me\n"))
        self.assertIn("// 243: 1 rename(s)\ndbrow r1=r2\n", text)


class PairsTest(unittest.TestCase):
    ROWS = [
        ("pack/obj.pack", "1", "old_sword", "new_sword", "upstream"),
        # A log written before the id tables were pack/<rev>/<type>.pack.
        ("configs/all.varbit.compack", "2", "varb2_mine", "varb2_jagex", "conflict"),
        ("pack/varp.pack", "9001", "varp9001_ours", "varp9001_theirs", "authored"),
        ("pack/mapelement.pack", "3", "m_old", "m_new", "upstream"),
        ("interfaces/chatbox.compack", "567", "chatmodal", "chatoverlay", "upstream"),
        ("pack/varp.pack", "5", "varp5_x", "x", "upstream"),
    ]

    def test_only_renames_of_one_record_in_a_type_the_server_reads(self):
        # `varp5_x` -> `x` is a rename: a save's `varp5_x` does not match `x`.
        self.assertEqual(names.rename_pairs(self.ROWS), [
            ("obj", "old_sword", "new_sword"),
            ("varbit", "varb2_mine", "varb2_jagex"),
            ("varp", "varp5_x", "x"),
        ])


class TreeTest(unittest.TestCase):
    """The merge against a tree on disk, through the tool's command line and
    through the name merge that writes the log."""

    def test_names_merge_logs_authored_and_renames_follow(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            tree, base, theirs = tmp / "tree", tmp / "base", tmp / "theirs"
            # Each tree's pack files are its own revision's folder, pack/<rev>/
            # (meta.ini rev_name): the new cache's unpack is another revision.
            for d, rev in ((tree, "osrs242"), (base, "osrs242"), (theirs, "osrs243")):
                (d / "pack" / rev).mkdir(parents=True)
                (d / "meta.ini").write_text(f"[cache]\nrev_name = {rev}\n")
            # 0: Jagex renamed it. 1: the tree's own record on an id the old
            # cache did not have, which the new cache gives another record.
            (base / "pack/osrs242/obj.pack").write_text("0=old_sword\n")
            (theirs / "pack/osrs243/obj.pack").write_text("0=new_sword\n1=jagex_thing\n")
            (tree / "pack/osrs242/obj.pack").write_text("// header\n0=old_sword\n1=our_thing\n")
            # An interface's component table, beside the interface's file where
            # the tree's 3_interfaces.pack line puts it: the tree keeps an older
            # revision's file, the new cache's unpack has its own.
            for d, where in ((tree, "osrs1"), (base, "osrs1"), (theirs, "osrs243")):
                rev = "osrs243" if d is theirs else "osrs242"
                (d / "pack" / rev / "3_interfaces.pack").write_text(f'162=chatbox file("{where}/chatbox")\n')
                (d / "interfaces" / where).mkdir(parents=True)
            (base / "interfaces/osrs1/chatbox.compack").write_text("567=chatmodal\n")
            (theirs / "interfaces/osrs243/chatbox.compack").write_text("567=chatoverlay\n")
            (tree / "interfaces/osrs1/chatbox.compack").write_text("567=chatmodal\n")
            (tree / "interfaces/osrs1/chatbox.if").write_text("// the interface\n")
            # An asset pack, read from each tree's own revision folder.
            (base / "pack/osrs242/12_clientscripts.pack").write_text("5=old_script\n")
            (theirs / "pack/osrs243/12_clientscripts.pack").write_text("5=new_script\n")
            (tree / "pack/osrs242/12_clientscripts.pack").write_text("5=old_script\n")
            (tree / "port").mkdir()
            (tree / "port" / "renames.compack").write_text("// kept\nobj older_sword=old_sword\n")
            log = tree / "port" / "cache_upgrade_names_x.tsv"
            tool = os.path.join(HERE, "cache_upgrade_names.py")
            subprocess.run([sys.executable, tool, "--tree", tree, "--base", base, "--theirs", theirs,
                            "--log", log, "--write"], check=True, stdout=subprocess.DEVNULL)
            rows = names.read_log(log)
            self.assertIn(("pack/obj.pack", "1", "our_thing", "jagex_thing", "authored"), rows)
            self.assertIn(("interfaces/chatbox.compack", "567", "chatmodal", "chatoverlay", "upstream"), rows)
            self.assertEqual((tree / "pack/osrs242/obj.pack").read_text(),
                             "// header\n0=new_sword\n1=jagex_thing\n")
            # osrs1's file is osrs1's: the edit goes to the tree's own world's
            # place, the interface's files copied there and its line swapped.
            self.assertEqual((tree / "interfaces/osrs1/chatbox.compack").read_text(), "567=chatmodal\n")
            self.assertEqual((tree / "interfaces/osrs242/chatbox.compack").read_text(), "567=chatoverlay\n")
            self.assertEqual((tree / "interfaces/osrs242/chatbox.if").read_text(), "// the interface\n")
            self.assertEqual((tree / "pack/osrs242/3_interfaces.pack").read_text(),
                             '162=chatbox file("osrs242/chatbox")\n')
            self.assertEqual((tree / "pack/osrs242/12_clientscripts.pack").read_text(), "5=new_script\n")
            subprocess.run([sys.executable, tool, "--renames", "--tree", tree, "--log", log, "--write"],
                           check=True, stdout=subprocess.DEVNULL)
            text = (tree / "port" / "renames.compack").read_text()
            self.assertEqual(entries(text), {
                ("obj", "older_sword"): "new_sword",
                ("obj", "old_sword"): "new_sword",
            })
            self.assertTrue(text.startswith("// kept\n"))


if __name__ == "__main__":
    unittest.main()
