#!/usr/bin/env python3
"""tools/revconfig_lists.py on small trees written here: a world's
`.packsources` lists name every file it builds (convert writes them from the
retired folder and arrow lines and deletes those; check and the reader refuse
the retired forms, a missing or repeated file, and a file under a world's own
folder that no list names)."""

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
                "[pack]\nrevision = 1\n[sources]\nconfigs = configs/rev %s\nspawns = %s\n"
                % (roots, roots))

    def tearDown(self):
        shutil.rmtree(self.tree)

    def convert(self):
        revconfig_lists.convert(self.tree, ["rev", "wld"])

    def check(self, worlds=("rev", "wld")):
        return revconfig_lists.check(self.tree, list(worlds))

    def test_convert_names_every_file(self):
        self.convert()
        self.assertEqual(lines(self.tree, "pack/rev/script.packsources"), [
            "server/scripts/rev/a/a.rs2",
            "server/scripts/rev/a/configs/a.constant",
            "server/scripts/rev/b/b.rs2",
        ])
        # The copy is named, the official file it replaced is not.
        self.assertEqual(lines(self.tree, "pack/wld/script.packsources"), [
            "server/scripts/rev/a/a.rs2",
            "server/scripts/rev/a/configs/a.constant",
            "server/scripts/wld/replaces/b/b.rs2",
            "server/scripts/wld/w.constant",
            "server/scripts/wld/w.rs2",
        ])
        # The record lists the compiler reads.
        self.assertEqual(lines(self.tree, "pack/wld/dbtable.packsources"),
                         ["server/scripts/rev/b/t.dbtable"])
        self.assertEqual(lines(self.tree, "pack/wld/varp.packsources"), [])
        # Spawns in load order: the roots' order, each sorted, is path order.
        self.assertEqual(lines(self.tree, "pack/wld/spawn.packsources"), [
            "server/scripts/rev/b/m50_50.spawn",
            "server/scripts/rev/z/m51_50.spawn",
            "server/scripts/wld/m52_50.spawn",
        ])
        # The retired files are gone.
        self.assertFalse(os.path.exists(os.path.join(self.tree, "pack/wld/scripts.sources")))
        self.assertEqual(self.check(), [])

    def test_old_forms_are_refused(self):
        self.convert()
        put(self.tree, "pack/rev/script.packsources", "// rev\nserver/scripts/rev/\n")
        put(self.tree, "pack/wld/script.packsources",
            "server/scripts/rev/a/a.rs2\n"
            "server/scripts/rev/a/configs/a.constant\n"
            "server/scripts/rev/b/b.rs2 -> server/scripts/wld/replaces/b/b.rs2\n")
        os.remove(os.path.join(self.tree, "pack/rev/spawn.packsources"))
        text = "\n".join(self.check())
        self.assertIn('pack/rev/script.packsources:2: "server/scripts/rev/" names a folder', text)
        self.assertIn("pack/wld/script.packsources:3: `server/scripts/rev/b/b.rs2 -> "
                      "server/scripts/wld/replaces/b/b.rs2` swaps one file", text)
        self.assertIn("pack/rev/spawn.packsources: missing", text)
        self.assertIn("tools/revconfig_lists.py convert", text)

    def test_reader_refuses(self):
        """read_packsources, the python twin of rscache_packsources.c."""
        path = os.path.join(self.tree, "pack/rev/x.packsources")
        for text, says in (
                ("a.spawn\nb/\n", 'x.packsources:2: "b/" names a folder'),
                ("a.spawn -> b.spawn\n", "x.packsources:1: `a.spawn -> b.spawn` swaps one file"),
                ("a.rs2\n", 'x.packsources:1: "a.rs2" is not a .spawn file'),
                ("a.spawn\n// c\na.spawn\n", "x.packsources:3: a.spawn is named twice (first on line 1)")):
            put(self.tree, "pack/rev/x.packsources", text)
            with self.assertRaises(ValueError) as caught:
                revconfig_lists.read_packsources(path, (".spawn",))
            self.assertIn(says, str(caught.exception))
        put(self.tree, "pack/rev/x.packsources", "// a list\nb.spawn\na.spawn\n")
        self.assertEqual(revconfig_lists.read_packsources(path, (".spawn",)), ["b.spawn", "a.spawn"])

    def test_missing_repeated_unsorted_and_wrong_kind(self):
        self.convert()
        put(self.tree, "pack/rev/script.packsources",
            "server/scripts/rev/b/b.rs2\nserver/scripts/rev/a/a.rs2\n"
            "server/scripts/rev/a/a.rs2\nserver/scripts/rev/gone.rs2\n"
            "server/scripts/rev/notes.txt\n"
            "server/scripts/rev/a/configs/a.constant\n")
        text = "\n".join(self.check(["rev"]))
        self.assertIn("pack/rev/script.packsources:2: server/scripts/rev/a/a.rs2 is out of order", text)
        self.assertIn("pack/rev/script.packsources:3: server/scripts/rev/a/a.rs2 is named twice "
                      "(first on line 2)", text)
        self.assertIn("pack/rev/script.packsources:4: server/scripts/rev/gone.rs2 does not exist", text)
        self.assertIn('pack/rev/script.packsources:5: "server/scripts/rev/notes.txt" is not a', text)

    def test_spawn_list_keeps_its_load_order(self):
        self.convert()
        put(self.tree, "pack/rev/spawn.packsources",
            "// load order\nserver/scripts/rev/z/m51_50.spawn\nserver/scripts/rev/b/m50_50.spawn\n")
        text = "\n".join(self.check(["rev"]))
        self.assertNotIn("out of order", text)
        out = os.path.join(self.tree, "pack/rev/spawn.packsources")
        revconfig_lists.write_list(out, "rev", ["z.spawn", "b.spawn", "z.spawn"])
        self.assertEqual(lines(self.tree, "pack/rev/spawn.packsources"), ["z.spawn", "b.spawn"])
        self.assertIn("in load order", open(out, encoding="utf-8").read())

    def test_a_file_no_list_names(self):
        self.convert()
        put(self.tree, "server/scripts/wld/new.rs2")
        put(self.tree, "server/scripts/wld/m53_50.spawn")
        text = "\n".join(self.check())
        self.assertIn("server/scripts/wld/new.rs2 is in no revconfig: pack/wld/script.packsources "
                      "does not name it", text)
        self.assertIn("server/scripts/wld/m53_50.spawn is in no revconfig: "
                      "pack/wld/spawn.packsources", text)
        # The revision's own folder below a world is the revision's: a file in
        # it no list names is reported for the revision, not the world.
        put(self.tree, "server/scripts/rev/c.rs2")
        text = "\n".join(self.check())
        self.assertIn("server/scripts/rev/c.rs2 is in no revconfig: pack/rev/", text)
        self.assertNotIn("server/scripts/rev/c.rs2 is in no revconfig: pack/wld/", text)

    def test_unlisted_says_so(self):
        self.convert()
        put(self.tree, "server/scripts/wld/draft.rs2")
        with open(os.path.join(self.tree, "pack/wld/script.packsources"), "a") as f:
            f.write("// unlisted: server/scripts/wld/draft.rs2 not finished\n")
        self.assertEqual(self.check(), [])


if __name__ == "__main__":
    unittest.main()
