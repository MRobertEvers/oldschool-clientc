#!/usr/bin/env python3
"""tools/new_revision_scripts.py on a synthetic content tree in the layout of
tools/content_layout.py, its worlds' lists naming every file. Hermetic.

    python3 tools/test_new_revision_scripts.py
"""

import contextlib
import io
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
import new_revision_scripts as nrs  # noqa: E402

H = content_layout.home


def put(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def read(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8") as f:
        return f.read()


def rules(text):
    return [l for l in text.split("\n") if l and not l.startswith("//")]


A, B = H("areas", "osrs243", "a.rs2"), H("areas", "osrs243", "b.rs2")
SPAWN_A, SPAWN_Z = H("areas", "osrs243", "a.spawn"), H("zones", "osrs243", "z.spawn")
VARP = H("areas", "osrs243", "a.varp")
CONSTANT = H("engine", "osrs243", "engine.constant")
X = H("misc", "osrs1", "x.rs2")
TB = H("areas", "torirs", "b.rs2")


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="new_revision_scripts.")
        r = self.root
        for w in ("osrs1", "osrs243", "torirs"):
            os.makedirs(os.path.join(r, "pack", w))
        for p, text in ((A, "[proc,a]\n"), (B, "[proc,b]\n"), (SPAWN_A, "spawn a\n"), (SPAWN_Z, "spawn z\n"),
                        (VARP, "[a]\n"), (CONSTANT, "^a = 1\n"), (X, "[proc,x]\n"), (TB, "[proc,b] world\n")):
            put(r, p, text)
        put(r, "pack/osrs243/script.packsources", "// osrs243\n" + "\n".join(sorted([A, B, CONSTANT])) + "\n")
        put(r, "pack/osrs243/spawn.packsources", "// load order\n%s\n%s\n" % (SPAWN_Z, SPAWN_A))
        put(r, "pack/osrs243/varp.packsources", "// osrs243\n%s\n" % VARP)
        put(r, "pack/osrs1/script.packsources", "\n".join(sorted([X, CONSTANT])) + "\n")
        put(r, "pack/torirs/script.packsources", "\n".join(sorted([A, TB, CONSTANT])) + "\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self, *args):
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            code = nrs.main(["--content", self.root] + list(args))
        return code, err.getvalue()

    def list_of(self, world, kind):
        return rules(read(self.root, "pack/%s/%s.packsources" % (world, kind)))

    def test_copies_are_named_in_place(self):
        code, err = self.run_tool("--old", "osrs243", "--new", "osrs244", A, "areas/a.spawn", "a.varp")
        self.assertEqual(code, 0, err)
        a244, s244, v244 = (H("areas", "osrs244", n) for n in ("a.rs2", "a.spawn", "a.varp"))
        self.assertEqual(read(self.root, a244), "[proc,a]\n")
        self.assertEqual(read(self.root, s244), "spawn a\n")
        self.assertEqual(read(self.root, v244), "[a]\n")
        # The old files stay where they are, named by the old world.
        self.assertEqual(read(self.root, A), "[proc,a]\n")
        self.assertEqual(self.list_of("osrs243", "script"), sorted([A, B, CONSTANT]))
        # The new world's lists: the copy on the original's line, sorted; the
        # spawn list in its load order.
        self.assertEqual(self.list_of("osrs244", "script"), sorted([a244, B, CONSTANT]))
        self.assertEqual(self.list_of("osrs244", "spawn"), [SPAWN_Z, s244])
        self.assertEqual(self.list_of("osrs244", "varp"), [v244])
        # Unchanged files are copied nowhere.
        self.assertFalse(os.path.exists(os.path.join(self.root, H("areas", "osrs244", "b.rs2"))))

    def test_second_run_keeps_the_copy(self):
        self.run_tool("--old", "osrs243", "--new", "osrs244", "areas/a.rs2")
        a244, b244 = H("areas", "osrs244", "a.rs2"), H("areas", "osrs244", "b.rs2")
        put(self.root, a244, "[proc,a] changed\n")
        code, err = self.run_tool("--old", "osrs243", "--new", "osrs244", "areas/a.rs2", "areas/b.rs2")
        self.assertEqual(code, 0, err)
        # The change made in the copy survives a second run.
        self.assertEqual(read(self.root, a244), "[proc,a] changed\n")
        self.assertEqual(self.list_of("osrs244", "script"), sorted([a244, b244, CONSTANT]))

    def test_next_revision_copies_the_newest(self):
        self.run_tool("--old", "osrs243", "--new", "osrs244", "areas/a.rs2")
        put(self.root, H("areas", "osrs244", "a.rs2"), "[proc,a] 244\n")
        code, err = self.run_tool("--old", "osrs244", "--new", "osrs245", "areas/a.rs2")
        self.assertEqual(code, 0, err)
        a245 = H("areas", "osrs245", "a.rs2")
        self.assertEqual(read(self.root, a245), "[proc,a] 244\n")
        self.assertEqual(self.list_of("osrs245", "script"), sorted([a245, B, CONSTANT]))

    def test_world_copy_is_the_newest(self):
        code, err = self.run_tool("--old", "torirs", "--new", "torirs244", "areas/b.rs2")
        self.assertEqual(code, 0, err)
        b = H("areas", "torirs244", "b.rs2")
        self.assertEqual(read(self.root, b), "[proc,b] world\n")
        self.assertEqual(self.list_of("torirs244", "script"), sorted([A, b, CONSTANT]))

    def test_a_file_of_no_feature_takes_one(self):
        put(self.root, "loose/y.rs2", "[proc,y]\n")
        put(self.root, "pack/osrs1/script.packsources", "\n".join(sorted([X, CONSTANT, "loose/y.rs2"])) + "\n")
        code, err = self.run_tool("--old", "osrs1", "--new", "osrs2", "loose/y.rs2")
        self.assertEqual(code, 2)
        self.assertIn("--feature", err)
        code, err = self.run_tool("--old", "osrs1", "--new", "osrs2", "--feature", "misc", "loose/y.rs2")
        self.assertEqual(code, 0, err)
        self.assertEqual(read(self.root, H("misc", "osrs2", "y.rs2")), "[proc,y]\n")

    def test_refusals_write_nothing(self):
        for specs, says in (
                (["areas/none.rs2"], "name no such file"),
                (["engine.constant", "nothing.rs2"], "name no such file"),
                (["a.rs2", "x.npc"], "name no such file")):
            code, err = self.run_tool("--old", "osrs243", "--new", "osrs244", *specs)
            self.assertEqual(code, 2, specs)
            self.assertIn(says, err)
            self.assertFalse(os.path.exists(os.path.join(self.root, "pack/osrs244")))
            self.assertFalse(os.path.exists(os.path.join(self.root, content_layout.folder("areas", "osrs244"))))

    def test_two_files_one_spec_refused(self):
        put(self.root, H("zones", "osrs243", "a.rs2"), "[proc,a2]\n")
        put(self.root, "pack/osrs243/script.packsources",
            "\n".join(sorted([A, B, CONSTANT, H("zones", "osrs243", "a.rs2")])) + "\n")
        code, err = self.run_tool("--old", "osrs243", "--new", "osrs244", "a.rs2")
        self.assertEqual(code, 2)
        self.assertIn("names 2 files", err)

    def test_same_revision_refused(self):
        code, err = self.run_tool("--old", "osrs243", "--new", "osrs243", "areas/a.rs2")
        self.assertEqual(code, 2)
        self.assertIn("both osrs243", err)


if __name__ == "__main__":
    unittest.main()
