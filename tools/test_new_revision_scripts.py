#!/usr/bin/env python3
"""tools/new_revision_scripts.py on a synthetic content tree. Hermetic.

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
import new_revision_scripts as nrs  # noqa: E402


def put(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def read(root, rel):
    with open(os.path.join(root, rel)) as f:
        return f.read()


def rules(text):
    return [l for l in text.split("\n") if l and not l.startswith("//")]


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="new_revision_scripts.")
        put(self.root, "meta.ini", "[cache]\nrev_name = osrs243\n")
        put(self.root, "server/scripts/osrs243/areas/a.rs2", "[proc,a]\n")
        put(self.root, "server/scripts/osrs243/areas/b.rs2", "[proc,b]\n")
        put(self.root, "server/scripts/osrs243/areas/a.spawn", "spawn a\n")
        put(self.root, "server/scripts/osrs243/areas/a.varp", "[a]\n")
        put(self.root, "server/scripts/osrs243/engine.constant", "^a = 1\n")
        put(self.root, "server/scripts/osrs1/x.rs2", "[proc,x]\n")
        put(self.root, "server/scripts/torirs/replaces/areas/b.rs2", "[proc,b] world\n")
        put(self.root, "pack/osrs243/script.packsources",
            "// osrs243\nserver/scripts/osrs243/\n")
        put(self.root, "pack/osrs1/script.packsources",
            "server/scripts/osrs1/x.rs2\nserver/scripts/osrs243/engine.constant\n")
        put(self.root, "pack/torirs/script.packsources",
            "server/scripts/osrs243/\nserver/scripts/torirs/\n"
            "server/scripts/osrs243/areas/b.rs2 -> server/scripts/torirs/replaces/areas/b.rs2\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self, *args):
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            code = nrs.main(["--content", self.root] + list(args))
        return code, err.getvalue()

    def test_dir_reached_rs2_and_spawn(self):
        code, _ = self.run_tool("--old", "osrs243", "--new", "osrs244",
                                "server/scripts/osrs243/areas/a.rs2", "areas/a.spawn")
        self.assertEqual(code, 0)
        self.assertEqual(read(self.root, "server/scripts/osrs244/areas/a.rs2"), "[proc,a]\n")
        self.assertEqual(read(self.root, "server/scripts/osrs244/areas/a.spawn"), "spawn a\n")
        # The old files stay where they are, named by the old world.
        self.assertEqual(read(self.root, "server/scripts/osrs243/areas/a.rs2"), "[proc,a]\n")
        self.assertEqual(read(self.root, "pack/osrs243/script.packsources"),
                         "// osrs243\nserver/scripts/osrs243/\n")
        self.assertEqual(rules(read(self.root, "pack/osrs244/script.packsources")), [
            "server/scripts/osrs243/",
            "server/scripts/osrs244/",
            "server/scripts/osrs243/areas/a.rs2 -> server/scripts/osrs244/areas/a.rs2",
            "server/scripts/osrs243/areas/a.spawn -> server/scripts/osrs244/areas/a.spawn",
        ])
        # Unchanged files are copied nowhere.
        self.assertFalse(os.path.exists(
            os.path.join(self.root, "server/scripts/osrs244/areas/b.rs2")))

    def test_second_run_keeps_the_copy(self):
        self.run_tool("--old", "osrs243", "--new", "osrs244", "areas/a.rs2")
        put(self.root, "server/scripts/osrs244/areas/a.rs2", "[proc,a] changed\n")
        code, _ = self.run_tool("--old", "osrs243", "--new", "osrs244", "areas/a.rs2", "areas/b.rs2")
        self.assertEqual(code, 0)
        # The change made in the copy survives a second run.
        self.assertEqual(read(self.root, "server/scripts/osrs244/areas/a.rs2"), "[proc,a] changed\n")
        self.assertEqual(rules(read(self.root, "pack/osrs244/script.packsources")), [
            "server/scripts/osrs243/",
            "server/scripts/osrs244/",
            "server/scripts/osrs243/areas/a.rs2 -> server/scripts/osrs244/areas/a.rs2",
            "server/scripts/osrs243/areas/b.rs2 -> server/scripts/osrs244/areas/b.rs2",
        ])

    def test_next_revision_replaces_every_older_version(self):
        self.run_tool("--old", "osrs243", "--new", "osrs244", "areas/a.rs2")
        put(self.root, "server/scripts/osrs244/areas/a.rs2", "[proc,a] 244\n")
        code, _ = self.run_tool("--old", "osrs244", "--new", "osrs245", "areas/a.rs2")
        self.assertEqual(code, 0)
        # The newest version is the 244 copy, not the 243 original.
        self.assertEqual(read(self.root, "server/scripts/osrs245/areas/a.rs2"), "[proc,a] 244\n")
        self.assertEqual(rules(read(self.root, "pack/osrs245/script.packsources")), [
            "server/scripts/osrs243/",
            "server/scripts/osrs244/",
            "server/scripts/osrs245/",
            "server/scripts/osrs243/areas/a.rs2 -> server/scripts/osrs245/areas/a.rs2",
            "server/scripts/osrs244/areas/a.rs2 -> server/scripts/osrs245/areas/a.rs2",
        ])

    def test_world_copy_is_the_newest(self):
        code, _ = self.run_tool("--old", "torirs", "--new", "torirs244", "areas/b.rs2")
        self.assertEqual(code, 0)
        self.assertEqual(read(self.root, "server/scripts/torirs244/areas/b.rs2"),
                         "[proc,b] world\n")
        self.assertEqual(rules(read(self.root, "pack/torirs244/script.packsources")), [
            "server/scripts/osrs243/",
            "server/scripts/torirs/",
            "server/scripts/torirs244/",
            "server/scripts/osrs243/areas/b.rs2 -> server/scripts/torirs244/areas/b.rs2",
            "server/scripts/torirs/replaces/areas/b.rs2 -> server/scripts/torirs244/areas/b.rs2",
        ])

    def test_per_file_lines_are_swapped_in_place(self):
        code, _ = self.run_tool("--old", "osrs1", "--new", "osrs2", "engine.constant", "x.rs2")
        self.assertEqual(code, 0)
        self.assertEqual(rules(read(self.root, "pack/osrs2/script.packsources")), [
            "server/scripts/osrs2/x.rs2",
            "server/scripts/osrs2/engine.constant",
        ])
        self.assertEqual(read(self.root, "server/scripts/osrs2/engine.constant"), "^a = 1\n")

    def test_refusals_write_nothing(self):
        for paths, says in (
                (["areas/a.rs2", "areas/a.varp"], "a directory line reaches it"),
                (["engine.constant"], "a directory line reaches it"),
                (["areas/none.rs2"], "names no such file"),
                (["server/a.rs2"], "not under server/scripts/")):
            code, err = self.run_tool("--old", "osrs243", "--new", "osrs244", *paths)
            self.assertEqual(code, 2, paths)
            self.assertIn(says, err)
            self.assertFalse(os.path.exists(os.path.join(self.root, "server/scripts/osrs244")))
            self.assertFalse(os.path.exists(os.path.join(self.root, "pack/osrs244")))

    def test_same_revision_refused(self):
        code, err = self.run_tool("--old", "osrs243", "--new", "osrs243", "areas/a.rs2")
        self.assertEqual(code, 2)
        self.assertIn("both osrs243", err)


if __name__ == "__main__":
    unittest.main()
