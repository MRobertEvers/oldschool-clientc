#!/usr/bin/env python3
"""tools/check_world_files.py on small trees written here: a world's own
square whose pack line still names the revision's file fails and is named;
the world's own line passes; a redirect to another of the world's own files
passes; a world with no own file of that kind is not read."""

import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_world_files  # noqa: E402


def write(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


class CheckWorldFiles(unittest.TestCase):
    def tree(self, pack):
        root = tempfile.mkdtemp(prefix="check_world_files_")
        write(root, "meta.ini", "[worlds]\nlist = wa\n")
        write(root, "configs/wa/.revision", "w\n")
        write(root, "maps/wa/m50_50.jm2", "==== MAP ====\n")
        write(root, "maps/wa/m50_50.jl2", "==== LOC ====\n")
        write(root, "pack/wa/5_maps.pack", pack)
        return root

    def test_stale_line_fails_and_is_named(self):
        root = self.tree('12850 = m50_50 file("osrs243/m50_50")\n12851 = m50_51 file("osrs243/m50_51")\n')
        problems = check_world_files.check_world(root, "wa")
        self.assertEqual(len(problems), 1)
        self.assertIn("5_maps.pack:1: m50_50", problems[0])
        self.assertIn('file("osrs243/m50_50")', problems[0])
        self.assertEqual(check_world_files.main(["--content", root]), 1)

    def test_dump_line_fails_only_when_the_dump_is_not_kept(self):
        root = tempfile.mkdtemp(prefix="check_world_files_")
        write(root, "pack/rv/npc.packsources", "// npc records\nserver/scripts/rv/_unpack/all.npc\n"
                                               "server/scripts/rv/areas/a/configs/a.npc\n")
        self.assertEqual(check_world_files.dump_lines(root)[0][:27], "pack/rv/npc.packsources:2: ")
        self.assertFalse(check_world_files.dump_untracked(root))
        write(root, ".gitignore", "# the raw dumps\nserver/scripts/*/_unpack/\n")
        self.assertTrue(check_world_files.dump_untracked(root))

    def test_own_line_passes(self):
        root = self.tree('12850 = m50_50 file("wa/m50_50")\n12851 = m50_51 file("osrs243/m50_51")\n')
        self.assertEqual(check_world_files.check_world(root, "wa"), [])
        self.assertEqual(check_world_files.main(["--content", root]), 0)

    def test_world_list(self):
        """meta.ini's [worlds] list against pack/: a world folder it does not
        name and a world it names with no folder are each a problem."""
        root = self.tree('12850 = m50_50 file("wa/m50_50")\n')
        self.assertEqual(check_world_files.world_list_problems(root, ["wa"]), [])
        os.makedirs(os.path.join(root, "pack", "wz"))
        self.assertEqual(check_world_files.world_list_problems(root, ["wa"]),
                         ["pack/wz/: a world folder meta.ini's [worlds] list does not name"])
        self.assertEqual(check_world_files.main(["--content", root]), 1)
        write(root, "meta.ini", "[worlds]\nlist = wa wy wz\n")
        self.assertEqual(check_world_files.world_list_problems(root, ["wa", "wy", "wz"]),
                         ["meta.ini [worlds] list names wy, which has no pack/wy/ folder"])
        self.assertEqual(check_world_files.main(["--content", root]), 1)

    def test_redirect_to_own_file_passes(self):
        root = self.tree('12850 = m50_50 file("wa/m50_51")\n')
        self.assertEqual(check_world_files.check_world(root, "wa"), [])

    def test_line_with_no_file_fails(self):
        root = self.tree('12850 = m50_50\n')
        self.assertEqual(len(check_world_files.check_world(root, "wa")), 1)

    def test_lists(self):
        """A world with a pack revconfig has every list checked: a folder line
        fails, naming the converter; lists naming every file pass; a record
        file of the world's own that no <type>.packsources names fails, and
        so does a list missing."""
        root = self.tree('12850 = m50_50 file("wa/m50_50")\n')
        write(root, "pack/wa/pack_revconfig_wa.ini", "[pack]\n")
        write(root, "server/scripts/wa/a.rs2", "[proc,a]\n")
        for name in check_world_files.LISTS:
            write(root, "pack/wa/" + name, "// wa\n")
        write(root, "pack/wa/script.packsources", "server/scripts/wa/\n")
        self.assertEqual(check_world_files.main(["--content", root]), 1)
        write(root, "pack/wa/script.packsources", "// wa\nserver/scripts/wa/a.rs2\n")
        self.assertEqual(check_world_files.main(["--content", root]), 0)
        write(root, "configs/wa/copy.npc", "[copy]\n")
        self.assertEqual(check_world_files.main(["--content", root]), 1)
        write(root, "pack/wa/npc.packsources", "// wa\nconfigs/wa/copy.npc\n")
        self.assertEqual(check_world_files.main(["--content", root]), 0)
        os.remove(os.path.join(root, "pack/wa/varc.packsources"))
        self.assertEqual(check_world_files.main(["--content", root]), 1)


if __name__ == "__main__":
    unittest.main()
