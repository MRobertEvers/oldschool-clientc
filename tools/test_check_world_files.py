#!/usr/bin/env python3
"""tools/check_world_files.py on small trees written here: a valid world
passes; each rule fails, named by file:line, when its file breaks it (a
missing pack file, a line that does not parse, an id or name twice, a
file() naming nothing, a table missing, the client and server group lists
disagreeing, a config type's id table no server line names, the client's ids
against 2_configs.groups, a [statements] file missing or stated twice, a
retired `[sources] statements` or `[world]`); the lists, the dump lines and
the [worlds] list as before."""

import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_world_files  # noqa: E402

INI = """; The wa pack revconfig.
[pack]
revision = 243
epoch = dat2

[sources]
content = ../..
rev = rv
scripts = ../../server/scripts/build_wa

[statements]
2_configs.groups = 2_configs.groups
8_sprites.encoding = 8_sprites.encoding

[dat2_pack:client]
master_index = 255
2 = 2_configs.client.pack
5 = 5_maps.pack
7 = 7_models.pack
24 = 24_gamevals.pack

[dat2_pack:server]
master_index = 255
2 = 2_configs.server.pack
32 = 32_server.pack
33 = ../../server/scripts/build_wa/scripts.pack
"""

CLIENT = """; The wa world's own pack file.

2 = config_2 file("rv/config_2")
6 = loc @ loc.pack
9 = npc @ npc.pack
34 = struct @ struct.pack
"""
SERVER = "6 = loc @ loc.pack\n9 = npc @ npc.pack\n34 = struct @ struct.pack\n"
MAPS = ('12850 = m50_50 file("wa/m50_50")\n'
        '12851 = m50_51 file("rv/m50_51")\n'
        '12852 = m50_52 file("rv/m50_52")\n')
MODELS = ('0 = npc/guard_head file("rv/npc/guard_head")  // a trailing comment\n'
          '1 = model_1 hashcode(-123) file("wa/model_1")\n'
          '2 = model_2 hashname("a \\"b\\" c") file("rv/model_2")\n')
GAMEVALS = '0 = gameval_obj file("rv/gameval_obj")\n1 = gameval_npc\n'
SERVER32 = "0 = stamp\n6 = category @ category.pack\n7 = stat @ stat.pack\n"


def write(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


class Rules(unittest.TestCase):
    """The pack-file rules, one world `wa` over a revision `rv`."""

    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="check_world_files_")
        r = self.root
        write(r, "meta.ini", "[worlds]\nlist = wa\n")
        write(r, "pack/wa/pack_revconfig_wa.ini", INI)
        write(r, "pack/wa/2_configs.client.pack", CLIENT)
        write(r, "pack/wa/2_configs.server.pack", SERVER)
        write(r, "pack/wa/5_maps.pack", MAPS)
        write(r, "pack/wa/7_models.pack", MODELS)
        write(r, "pack/wa/24_gamevals.pack", GAMEVALS)
        write(r, "pack/wa/32_server.pack", SERVER32)
        for t in ("loc", "npc", "struct", "category", "stat"):
            write(r, "pack/wa/%s.pack" % t, "0=%s_0\n" % t)
        write(r, "pack/wa/2_configs.groups", "// statements\nprotocol=7\ngroup=2 compression=gzip\n"
                                             "group=6 compression=gzip\ngroup=9 compression=gzip\ngroup=34 compression=gzip\n")
        write(r, "pack/wa/8_sprites.encoding", "x\n")
        write(r, "configs/rv/config_2.bin", "b")
        # a square as three files, one as a folder, one bare
        write(r, "maps/wa/m50_50.jm2", "m")
        write(r, "maps/wa/m50_50.jl2", "l")
        write(r, "maps/rv/m50_51/a.bin", "f")
        write(r, "maps/rv/m50_52", "bare")
        write(r, "models/rv/npc/guard_head.model", "m")
        write(r, "models/wa/model_1.model", "m")
        write(r, "models/rv/model_2.model", "m")
        write(r, "gamevals/rv/gameval_obj.bin", "g")

    def tearDown(self):
        shutil.rmtree(self.root, ignore_errors=True)

    def problems(self):
        return check_world_files.check_world(self.root, "wa")

    def one(self, where, says):
        p = self.problems()
        self.assertEqual(len(p), 1, p)
        self.assertTrue(p[0].startswith(where), p[0])
        self.assertIn(says, p[0])
        return p[0]

    def test_valid_world_passes(self):
        self.assertEqual(self.problems(), [])
        for name in check_world_files.LISTS:
            write(self.root, "pack/wa/" + name, "// wa\n")
        self.assertEqual(check_world_files.main(["--content", self.root]), 0)

    def test_no_revconfig(self):
        os.remove(os.path.join(self.root, "pack/wa/pack_revconfig_wa.ini"))
        self.one("pack/wa/:", "no pack_revconfig_wa.ini")

    # (a) every pack file the sections name exists; index 33 is not read
    def test_pack_file_missing(self):
        os.remove(os.path.join(self.root, "pack/wa/7_models.pack"))
        self.one("pack/wa/pack_revconfig_wa.ini:19:", "index 7's pack file 7_models.pack does not exist")

    # (b) every line parses; no id, no name twice
    def test_bad_line(self):
        write(self.root, "pack/wa/5_maps.pack", MAPS + "12853 = m50_53 file(rv/m50_53)\n")
        self.one("pack/wa/5_maps.pack:4:", "is not a group line")

    def test_table_outside_index_2_and_32(self):
        write(self.root, "pack/wa/5_maps.pack", MAPS + "3 = npc @ npc.pack\n")
        self.one("pack/wa/5_maps.pack:4:", "only index 2 and 32 lines do")

    def test_id_twice(self):
        write(self.root, "pack/wa/5_maps.pack", MAPS + '12850 = m60_60 file("rv/m50_52")\n')
        self.one("pack/wa/5_maps.pack:4:", "group 12850 is stated twice (first at line 1)")

    def test_name_twice(self):
        write(self.root, "pack/wa/5_maps.pack", MAPS + '12999 = m50_50 file("rv/m50_52")\n')
        self.one("pack/wa/5_maps.pack:4:", "m50_50 is stated twice (first at line 1)")

    # (c) every file() names a file under the index's folder, wherever it is
    def test_file_missing(self):
        os.remove(os.path.join(self.root, "maps/wa/m50_50.jm2"))
        os.remove(os.path.join(self.root, "maps/wa/m50_50.jl2"))
        self.one("pack/wa/5_maps.pack:1:", 'm50_50 names file("wa/m50_50"), which is no file under maps/')

    def test_any_worlds_file_passes(self):
        """The folder means nothing: a line may name any world's file."""
        write(self.root, "pack/wa/5_maps.pack", MAPS.replace('file("wa/m50_50")', 'file("rv/m50_52")'))
        self.assertEqual(self.problems(), [])

    def test_prefix_is_not_a_file(self):
        """m50_5 is not m50_50.jm2's stem."""
        write(self.root, "pack/wa/5_maps.pack", MAPS + '1 = m50_5 file("wa/m50_5")\n')
        self.one("pack/wa/5_maps.pack:4:", "no file under maps/")

    def test_file_in_a_subfolder_missing(self):
        write(self.root, "pack/wa/7_models.pack", MODELS.replace("npc/guard_head\")", "npc/gone\")"))
        self.one("pack/wa/7_models.pack:1:", 'file("rv/npc/gone")')

    def test_file_path_with_dotdot(self):
        write(self.root, "pack/wa/5_maps.pack", MAPS.replace("wa/m50_50", "../wa/m50_50"))
        self.one("pack/wa/5_maps.pack:1:", "is not a relative")

    def test_raw_config_needs_its_bin(self):
        os.remove(os.path.join(self.root, "configs/rv/config_2.bin"))
        write(self.root, "configs/rv/config_2.memberpack", "0\n")
        self.one("pack/wa/2_configs.client.pack:3:", "(it reads rv/config_2.bin)")

    def test_raw_config_without_file(self):
        write(self.root, "pack/wa/2_configs.client.pack", CLIENT.replace(' file("rv/config_2")', ""))
        self.one("pack/wa/2_configs.client.pack:3:", "the raw config group config_2 names no file")

    def test_gameval_without_file_is_written(self):
        os.remove(os.path.join(self.root, "gamevals/rv/gameval_obj.bin"))
        self.one("pack/wa/24_gamevals.pack:1:", "(it reads rv/gameval_obj.bin)")

    # (d) every table exists
    def test_table_missing(self):
        os.remove(os.path.join(self.root, "pack/wa/stat.pack"))
        self.one("pack/wa/32_server.pack:3:", "names the table stat.pack, which pack/wa/ does not hold")

    # (e) the client group list agrees
    def test_server_typed_line_not_in_client(self):
        write(self.root, "pack/wa/2_configs.server.pack", SERVER + "10 = obj @ obj.pack\n")
        write(self.root, "pack/wa/obj.pack", "0=obj_0\n")
        self.one("pack/wa/2_configs.server.pack:4:", "obj @ obj.pack (group 10) has no such typed line in "
                                                     "2_configs.client.pack")

    def test_server_typed_line_other_table(self):
        write(self.root, "pack/wa/2_configs.client.pack", CLIENT.replace("9 = npc @ npc.pack", "9 = npc @ loc.pack"))
        self.one("pack/wa/2_configs.server.pack:2:", "npc @ npc.pack (group 9)")

    def test_config_table_named_by_no_server_line(self):
        write(self.root, "pack/wa/enum.pack", "0=enum_0\n")
        self.one("pack/wa/enum.pack:", "the enum id table is named by no typed line of 2_configs.server.pack")

    def test_config_table_named_by_index_32(self):
        """osrs1's hitsplat table is server-only, named by its index 32."""
        write(self.root, "pack/wa/hitsplat.pack", "0=hitsplat_0\n")
        write(self.root, "pack/wa/32_server.pack", SERVER32 + "8 = hitsplat @ hitsplat.pack\n")
        self.assertEqual(self.problems(), [])

    def test_client_ids_against_groups(self):
        write(self.root, "pack/wa/2_configs.client.pack", CLIENT + "11 = config_11 file(\"rv/config_2\")\n")
        p = self.one("pack/wa/2_configs.client.pack:", "group(s) 11 are not groups 2_configs.groups states")
        self.assertNotIn("have no line", p)
        write(self.root, "pack/wa/2_configs.client.pack", CLIENT.replace("6 = loc @ loc.pack\n", ""))
        write(self.root, "pack/wa/2_configs.server.pack", SERVER.replace("6 = loc @ loc.pack\n", ""))
        os.remove(os.path.join(self.root, "pack/wa/loc.pack"))
        self.one("pack/wa/2_configs.client.pack:", "group(s) 6 that 2_configs.groups states have no line")

    # (f) the statements; the retired keys
    def test_statement_missing(self):
        os.remove(os.path.join(self.root, "pack/wa/8_sprites.encoding"))
        self.one("pack/wa/pack_revconfig_wa.ini:13:", "statement 8_sprites.encoding names 8_sprites.encoding, "
                                                      "which is no file")

    def test_statement_twice(self):
        write(self.root, "pack/wa/pack_revconfig_wa.ini",
              INI.replace("8_sprites.encoding = 8_sprites.encoding\n",
                          "8_sprites.encoding = 8_sprites.encoding\n"
                          "8_sprites.encoding = 8_sprites.encoding\n"))
        self.one("pack/wa/pack_revconfig_wa.ini:14:", "statement 8_sprites.encoding is stated twice (first at line 13)")

    def test_retired_sources_statements_and_world(self):
        write(self.root, "pack/wa/pack_revconfig_wa.ini",
              INI.replace("rev = rv\n", "rev = rv\nstatements = ../rv\n") + "\n[world]\nassets = wa\n")
        p = self.problems()
        self.assertEqual(len(p), 2, p)
        self.assertTrue(p[0].startswith("pack/wa/pack_revconfig_wa.ini:9:"), p[0])
        self.assertIn("`statements =` in [sources] is retired", p[0])
        self.assertIn("the [world] section is retired", p[1])

    def test_main_names_every_listed_world(self):
        """Every listed world is checked, a revision's folder too (no
        .revision marker is read)."""
        for name in check_world_files.LISTS:
            write(self.root, "pack/wa/" + name, "// wa\n")
        os.remove(os.path.join(self.root, "maps/rv/m50_52"))
        self.assertEqual(check_world_files.main(["--content", self.root]), 1)
        self.assertEqual(check_world_files.main(["--content", self.root, "wa"]), 1)


class Lists(unittest.TestCase):
    """The lists, the dump lines and the [worlds] list (unchanged rules)."""

    def tree(self):
        root = tempfile.mkdtemp(prefix="check_world_files_")
        write(root, "meta.ini", "[worlds]\nlist = wa\n")
        write(root, "pack/wa/pack_revconfig_wa.ini", "[pack]\n")
        return root

    def test_dump_line_fails_only_when_the_dump_is_not_kept(self):
        root = tempfile.mkdtemp(prefix="check_world_files_")
        write(root, "pack/rv/npc.packsources", "// npc records\nserver/scripts/rv/_unpack/all.npc\n"
                                               "server/scripts/rv/areas/a/configs/a.npc\n")
        self.assertEqual(check_world_files.dump_lines(root)[0][:27], "pack/rv/npc.packsources:2: ")
        self.assertFalse(check_world_files.dump_untracked(root))
        write(root, ".gitignore", "# the raw dumps\nserver/scripts/*/_unpack/\n")
        self.assertTrue(check_world_files.dump_untracked(root))

    def test_world_list(self):
        """meta.ini's [worlds] list against pack/: a world folder it does not
        name and a world it names with no folder are each a problem."""
        root = self.tree()
        self.assertEqual(check_world_files.world_list_problems(root, ["wa"]), [])
        os.makedirs(os.path.join(root, "pack", "wz"))
        self.assertEqual(check_world_files.world_list_problems(root, ["wa"]),
                         ["pack/wz/: a world folder meta.ini's [worlds] list does not name"])
        self.assertEqual(check_world_files.main(["--content", root]), 1)
        write(root, "meta.ini", "[worlds]\nlist = wa wy wz\n")
        self.assertEqual(check_world_files.world_list_problems(root, ["wa", "wy", "wz"]),
                         ["meta.ini [worlds] list names wy, which has no pack/wy/ folder"])
        self.assertEqual(check_world_files.main(["--content", root]), 1)

    def test_lists(self):
        """A world with a pack revconfig has every list checked: a folder line
        fails, naming the converter; lists naming every file pass; a record
        file of the world's own that no <type>.packsources names fails, and
        so does a list missing."""
        root = self.tree()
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
