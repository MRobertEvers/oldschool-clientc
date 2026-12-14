#!/usr/bin/env python3
"""tools/revconfig_lists.py on small trees written here: a world's lists name
every file it builds (convert writes them from today's folder and arrow lines;
check refuses the old forms, a missing or repeated file, and a file under a
world's own folder that no list names)."""

import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import revconfig_lists  # noqa: E402


def put(root, rel, text=""):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def lines(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8") as f:
        return [l.rstrip("\n") for l in f if l.strip() and not l.startswith("//")]


class ListsTest(unittest.TestCase):
    def setUp(self):
        self.tree = tempfile.mkdtemp(prefix="revconfig_lists_")
        t = self.tree
        # A revision (rev) and a world over it (wld) that keeps its own copy of
        # one official script and adds a folder of its own.
        put(t, "server/scripts/rev/a/a.rs2")
        put(t, "server/scripts/rev/a/configs/a.constant")
        put(t, "server/scripts/rev/b/b.rs2")
        put(t, "server/scripts/rev/b/t.dbtable")
        put(t, "server/scripts/rev/b/m50_50.spawn")
        put(t, "server/scripts/rev/z/m51_50.spawn")
        put(t, "server/scripts/rev/notes.txt")
        put(t, "server/scripts/wld/.revision", "wld\n")
        put(t, "server/scripts/wld/w.rs2")
        put(t, "server/scripts/wld/w.constant")
        put(t, "server/scripts/wld/replaces/b/b.rs2")
        put(t, "server/scripts/wld/m52_50.spawn")
        # A revision folder below a root is not entered by today's walk.
        put(t, "server/scripts/rev/old/.revision", "old\n")
        put(t, "server/scripts/rev/old/never.rs2")
        put(t, "pack/rev/scripts.sources", "// rev\nserver/scripts/rev/\n")
        put(t, "pack/wld/scripts.sources",
            "server/scripts/rev/\nserver/scripts/wld/\n"
            "server/scripts/rev/b/b.rs2 -> server/scripts/wld/replaces/b/b.rs2\n")
        for w, roots in (("rev", "server/scripts/rev"),
                         ("wld", "server/scripts/rev server/scripts/wld")):
            put(t, "pack/%s/pack_revconfig_%s.ini" % (w, w),
                "[pack]\nrevision = 1\n[sources]\nconfigs = configs/rev\nspawns = %s\n" % roots)

    def tearDown(self):
        shutil.rmtree(self.tree)

    def convert(self):
        revconfig_lists.convert(self.tree, ["rev", "wld"],
                                ["scripts.sources", "spawns.sources"])

    def check(self, worlds=("rev", "wld")):
        return revconfig_lists.check(self.tree, list(worlds),
                                     ["scripts.sources", "spawns.sources"])

    def test_convert_names_every_file(self):
        self.convert()
        self.assertEqual(lines(self.tree, "pack/rev/scripts.sources"), [
            "server/scripts/rev/a/a.rs2",
            "server/scripts/rev/a/configs/a.constant",
            "server/scripts/rev/b/b.rs2",
            "server/scripts/rev/b/t.dbtable",
        ])
        # The copy is named, the official file it replaced is not.
        self.assertEqual(lines(self.tree, "pack/wld/scripts.sources"), [
            "server/scripts/rev/a/a.rs2",
            "server/scripts/rev/a/configs/a.constant",
            "server/scripts/rev/b/t.dbtable",
            "server/scripts/wld/replaces/b/b.rs2",
            "server/scripts/wld/w.constant",
            "server/scripts/wld/w.rs2",
        ])
        # Spawns in load order: the roots' order, each sorted, is path order.
        self.assertEqual(lines(self.tree, "pack/wld/spawns.sources"), [
            "server/scripts/rev/b/m50_50.spawn",
            "server/scripts/rev/z/m51_50.spawn",
            "server/scripts/wld/m52_50.spawn",
        ])
        self.assertEqual(self.check(), [])

    def test_old_forms_are_refused(self):
        problems = self.check()
        text = "\n".join(problems)
        self.assertIn('pack/rev/scripts.sources:2: "server/scripts/rev/" names a folder', text)
        self.assertIn("pack/wld/scripts.sources:3: `server/scripts/rev/b/b.rs2 -> "
                      "server/scripts/wld/replaces/b/b.rs2` swaps one file", text)
        self.assertIn("pack/rev/spawns.sources: missing", text)
        self.assertIn("tools/revconfig_lists.py convert", text)

    def test_missing_repeated_unsorted_and_wrong_kind(self):
        self.convert()
        put(self.tree, "pack/rev/scripts.sources",
            "server/scripts/rev/b/b.rs2\nserver/scripts/rev/a/a.rs2\n"
            "server/scripts/rev/a/a.rs2\nserver/scripts/rev/gone.rs2\n"
            "server/scripts/rev/notes.txt\n"
            "server/scripts/rev/a/configs/a.constant\nserver/scripts/rev/b/t.dbtable\n")
        text = "\n".join(self.check(["rev"]))
        self.assertIn("pack/rev/scripts.sources:2: server/scripts/rev/a/a.rs2 is out of order", text)
        self.assertIn("pack/rev/scripts.sources:3: server/scripts/rev/a/a.rs2 is named twice "
                      "(first on line 2)", text)
        self.assertIn("pack/rev/scripts.sources:4: server/scripts/rev/gone.rs2 does not exist", text)
        self.assertIn('pack/rev/scripts.sources:5: "server/scripts/rev/notes.txt" is not a', text)

    def test_a_file_no_list_names(self):
        self.convert()
        put(self.tree, "server/scripts/wld/new.rs2")
        put(self.tree, "server/scripts/wld/m53_50.spawn")
        text = "\n".join(self.check())
        self.assertIn("server/scripts/wld/new.rs2 is in no revconfig: pack/wld/scripts.sources "
                      "does not name it", text)
        self.assertIn("server/scripts/wld/m53_50.spawn is in no revconfig: "
                      "pack/wld/spawns.sources", text)
        # The revision's own folder below a world is the revision's: a file in
        # it no list names is reported for the revision, not the world.
        put(self.tree, "server/scripts/rev/c.rs2")
        text = "\n".join(self.check())
        self.assertIn("server/scripts/rev/c.rs2 is in no revconfig: pack/rev/", text)
        self.assertNotIn("server/scripts/rev/c.rs2 is in no revconfig: pack/wld/", text)

    def test_unlisted_says_so(self):
        self.convert()
        put(self.tree, "server/scripts/wld/draft.rs2")
        with open(os.path.join(self.tree, "pack/wld/scripts.sources"), "a") as f:
            f.write("// unlisted: server/scripts/wld/draft.rs2 not finished\n")
        self.assertEqual(self.check(), [])


if __name__ == "__main__":
    unittest.main()
