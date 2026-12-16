#!/usr/bin/env python3
"""tools/revconfig_lists.py on small trees written here, in the layout of
tools/content_layout.py: a world's `.packsources` lists name every file it
builds; check and the reader refuse the retired forms (a folder line, an
`<official> -> <copy>` line), a missing list, a missing or repeated file, and
report a file of a world's own (content_layout.split) that no list names."""

import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
import revconfig_lists  # noqa: E402

H = content_layout.home


def put(root, rel, text=""):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def lines(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8") as f:
        return [l.rstrip("\n") for l in f if l.strip() and not l.startswith("//")]


# A revision (rev) and a world over it (wld) that has its own version of one of
# the revision's scripts and a feature of its own.
REV_SCRIPTS = sorted([H("a", "rev", "a.rs2"), H("a", "rev", "a.constant"), H("b", "rev", "b.rs2")])
WLD_SCRIPTS = sorted([H("a", "rev", "a.rs2"), H("a", "rev", "a.constant"), H("b", "wld", "b.rs2"),
                      H("w", "wld", "w.rs2"), H("w", "wld", "w.constant")])
REV_SPAWNS = [H("b", "rev", "m50_50.spawn"), H("z", "rev", "m51_50.spawn")]
WLD_SPAWNS = REV_SPAWNS + [H("w", "wld", "m52_50.spawn")]
TABLES = [H("b", "rev", "t.dbtable")]


class ListsTest(unittest.TestCase):
    def setUp(self):
        self.tree = tempfile.mkdtemp(prefix="revconfig_lists_")
        t = self.tree
        for p in set(REV_SCRIPTS + WLD_SCRIPTS + WLD_SPAWNS + TABLES):
            put(t, p)
        put(t, H("b", "wld", "notes.txt"))
        put(t, content_layout.unpack_dir("rev") + "/all.npc", "[x]\n")   # the dump: no list names it
        for w, scripts, spawns in (("rev", REV_SCRIPTS, REV_SPAWNS), ("wld", WLD_SCRIPTS, WLD_SPAWNS)):
            put(t, "pack/%s/pack_revconfig_%s.ini" % (w, w), "[pack]\nrevision = 1\n[sources]\nrev = rev\n")
            self.write(w, "script.packsources", scripts)
            self.write(w, "spawn.packsources", spawns)
            for ty in revconfig_lists.RECORD_LISTS:
                self.write(w, "%s.packsources" % ty, TABLES if ty == "dbtable" else [])

    def tearDown(self):
        shutil.rmtree(self.tree)

    def write(self, world, name, paths):
        revconfig_lists.write_list(os.path.join(self.tree, "pack", world, name), world, paths)

    def check(self, worlds=("rev", "wld")):
        return revconfig_lists.check(self.tree, list(worlds))

    def test_complete_lists_pass(self):
        self.assertEqual(self.check(), [])
        self.assertEqual(lines(self.tree, "pack/wld/script.packsources"), WLD_SCRIPTS)
        self.assertEqual(lines(self.tree, "pack/wld/spawn.packsources"), WLD_SPAWNS)

    def test_old_forms_are_refused(self):
        put(self.tree, "pack/rev/script.packsources", "// rev\n%s/\n" % content_layout.folder("a", "rev"))
        put(self.tree, "pack/wld/script.packsources",
            "%s\n%s\n%s -> %s\n" % (H("a", "rev", "a.rs2"), H("a", "rev", "a.constant"),
                                     H("b", "rev", "b.rs2"), H("b", "wld", "b.rs2")))
        os.remove(os.path.join(self.tree, "pack/rev/spawn.packsources"))
        text = "\n".join(self.check())
        self.assertIn('pack/rev/script.packsources:2: "%s/" names a folder'
                      % content_layout.folder("a", "rev"), text)
        self.assertIn("pack/wld/script.packsources:3: `%s -> %s` swaps one file"
                      % (H("b", "rev", "b.rs2"), H("b", "wld", "b.rs2")), text)
        self.assertIn("pack/rev/spawn.packsources: missing", text)
        self.assertIn(revconfig_lists.EVERY_FILE, text)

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
        a, b, c = H("a", "rev", "a.rs2"), H("b", "rev", "b.rs2"), H("a", "rev", "a.constant")
        gone, notes = H("a", "rev", "gone.rs2"), H("b", "wld", "notes.txt")
        put(self.tree, "pack/rev/script.packsources", "\n".join([b, a, a, gone, notes, c]) + "\n")
        text = "\n".join(self.check(["rev"]))
        self.assertIn("pack/rev/script.packsources:2: %s is out of order" % a, text)
        self.assertIn("pack/rev/script.packsources:3: %s is named twice (first on line 2)" % a, text)
        self.assertIn("pack/rev/script.packsources:4: %s does not exist" % gone, text)
        self.assertIn('pack/rev/script.packsources:5: "%s" is not a' % notes, text)

    def test_spawn_list_keeps_its_load_order(self):
        self.write("rev", "spawn.packsources", list(reversed(REV_SPAWNS)))
        text = "\n".join(self.check(["rev"]))
        self.assertNotIn("out of order", text)
        out = os.path.join(self.tree, "pack/rev/spawn.packsources")
        revconfig_lists.write_list(out, "rev", ["z.spawn", "b.spawn", "z.spawn"])
        self.assertEqual(lines(self.tree, "pack/rev/spawn.packsources"), ["z.spawn", "b.spawn"])
        self.assertIn("in load order", open(out, encoding="utf-8").read())

    def test_a_file_no_list_names(self):
        put(self.tree, H("w", "wld", "new.rs2"))
        put(self.tree, H("w", "wld", "m53_50.spawn"))
        text = "\n".join(self.check())
        self.assertIn("%s is in no revconfig: pack/wld/script.packsources does not name it"
                      % H("w", "wld", "new.rs2"), text)
        self.assertIn("%s is in no revconfig: pack/wld/spawn.packsources" % H("w", "wld", "m53_50.spawn"), text)
        # The revision's file is the revision's: a file in its folder no list
        # names is reported for the revision, not for the world whose lists
        # name others of its files.
        put(self.tree, H("a", "rev", "c.rs2"))
        text = "\n".join(self.check())
        self.assertIn("%s is in no revconfig: pack/rev/" % H("a", "rev", "c.rs2"), text)
        self.assertNotIn("%s is in no revconfig: pack/wld/" % H("a", "rev", "c.rs2"), text)
        # The revision's dump is no world's file.
        self.assertNotIn(content_layout.unpack_dir("rev"), text)

    def test_unlisted_says_so(self):
        put(self.tree, H("w", "wld", "draft.rs2"))
        with open(os.path.join(self.tree, "pack/wld/script.packsources"), "a") as f:
            f.write("%s %s not finished\n" % (revconfig_lists.UNLISTED, H("w", "wld", "draft.rs2")))
        self.assertEqual(self.check(), [])


if __name__ == "__main__":
    unittest.main()
