#!/usr/bin/env python3
"""tools/pack_revconfig_init.py on a synthetic content tree. Hermetic.

    python3 tools/test_pack_revconfig_init.py
"""

import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack_revconfig_init as init  # noqa: E402


def put(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def read(root, rel):
    with open(os.path.join(root, rel)) as f:
        return f.read()


def body(text):
    """The lines that are not comments or blank."""
    return [l for l in text.split("\n") if l.strip() and not l.lstrip().startswith(";")]


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pack_revconfig_init.")
        r = self.root
        put(r, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n"
                           "[source]\ndir = /caches/cache.osrs243\n")
        put(r, "pack/2_configs.pack", "// header\n9=npc\n16=varp\n18=config_18\n")
        put(r, "pack/7_models.pack", "0=npc/goblin\n1=npc/hans\n")
        put(r, "pack/12_clientscripts.pack",
            '0=tt_init hashcode(687955329)\n'
            '1=hex hashname("[proc,hex]")\n'
            '2=plain\n'
            '3=commented hashname("3338")  // objectId pack\n')
        put(r, "configs/all.npc.compack", "0=hans\n1=man  // cache: npc_1\n")
        put(r, "configs/all.varp.compack", "0=mcannon\n")
        put(r, "pack/npc.alloc", "// ledger\n27400=td_melee\n27401=td_server\n")
        put(r, "pack/npc.client", "td_melee\nhans\n")
        put(r, "pack/varp.alloc", "6400=bankpin\n")
        put(r, "ported/lane_a/lane.ini", "; default=on in a comment is not the key\n"
                                         "default=off\n")
        put(r, "ported/lane_a/pack/npc.alloc", "27401=td_server\n20000=lane_npc\n")
        put(r, "ported/lane_b/lane.ini", "default = on\n")
        put(r, "gamevals/gamevals.filepack", "10=gameval_10\n14=gameval_14\n")
        put(r, "pack/stat.pack", "// skills\n0=attack\n1=defence\n")
        put(r, "pack/category.pack", "5=cooked_meat\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def test_layout(self):
        path, stats = init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        self.assertEqual(path, os.path.join(out, "pack_revconfig_osrs243.ini"))
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("revision = 243", rc)
        self.assertIn("content = ../..", rc)
        self.assertIn("rev = osrs243", rc)
        self.assertIn("base = /caches/cache.osrs243", rc)
        # lane_b is default=on, lane_a only says it in a comment.
        self.assertIn("configs = configs ported/lane_b/configs server/scripts", rc)
        self.assertIn("lanes = lane_b", rc)
        self.assertIn("12 = 12_clientscripts.hashes", rc)
        self.assertIn("[dat2_pack:client]", rc)
        self.assertIn("24 = 24_gamevals.pack", rc)
        server = rc.split("[dat2_pack:server]")[1]
        self.assertEqual(body(server), ["master_index = 255", "2 = 2_configs.server.pack",
                                        "32 = 32_server.pack"])
        # The server-only index: the packer's three groups, then every
        # `pack/<ns>.pack` that is not an index's pack file, as a name table.
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = lanes", "4 = inputs",
            "5 = category @ ../category.pack", "6 = stat @ ../stat.pack"])
        self.assertEqual(stats["lanes"], ["lane_b"])
        self.assertEqual(stats["name_tables"], 2)
        # No compiled scripts: no scripts index, no `scripts` group or source.
        self.assertNotIn("scripts =", rc)
        self.assertIsNone(stats["scripts"])

        # Index 2: types name tables, a raw group names none.
        self.assertEqual(body(read(out, "2_configs.pack")), [
            "9 = npc @ ../../configs/all.npc.compack tables/npc.client.alloc",
            "16 = varp @ ../../configs/all.varp.compack",
            "18 = config_18"])
        # The server output lists the server-only ledgers too: varp's whole,
        # unchanged; the lane's without the line pack/npc.alloc already states.
        self.assertEqual(body(read(out, "2_configs.server.pack")), [
            "9 = npc @ ../../configs/all.npc.compack tables/npc.client.alloc "
            "tables/npc.server.alloc tables/lane_a.npc.server.alloc",
            "16 = varp @ ../../configs/all.varp.compack ../varp.alloc"])
        self.assertEqual(body(read(out, "tables/npc.client.alloc")), ["27400=td_melee"])
        self.assertEqual(body(read(out, "tables/npc.server.alloc")), ["27401=td_server"])
        self.assertEqual(body(read(out, "tables/lane_a.npc.server.alloc")), ["20000=lane_npc"])
        self.assertEqual(stats["restated"], 1)

        # Names keep their ids; name hashes leave the pack line.
        self.assertEqual(body(read(out, "12_clientscripts.pack")),
                         ["0 = tt_init", "1 = hex", "2 = plain", "3 = commented"])
        self.assertEqual(body(read(out, "12_clientscripts.hashes")), [
            "0 = 687955329", "1 = %d" % init.dat2_name_hash("[proc,hex]"),
            "3 = %d" % init.dat2_name_hash("3338")])
        self.assertFalse(os.path.exists(os.path.join(out, "7_models.hashes")))
        gv = body(read(out, "24_gamevals.pack"))
        self.assertIn("1 = gameval_npc", gv)
        self.assertIn("12 = gameval_8_sprites", gv)
        self.assertIn("10 = gameval_10", gv)

    def test_scripts(self):
        # sscompile's output in the default place: a scripts index from its
        # pack file, a `scripts` group, and the source line.
        put(self.root, "server/scripts/build/scripts.pack",
            "; Written by sscompile\n0 = [proc,a]\n4 = [if_button,tanner:tanning_a_1]\n")
        path, stats = init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("scripts = ../../server/scripts/build\n", rc)
        server = rc.split("[dat2_pack:server]")[1]
        self.assertEqual(body(server), ["master_index = 255", "2 = 2_configs.server.pack",
                                        "32 = 32_server.pack",
                                        "33 = ../../server/scripts/build/scripts.pack"])
        self.assertNotIn("33 =", rc.split("[dat2_pack:client]")[1].split("[dat2_pack:server]")[0])
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = lanes", "4 = inputs",
            "5 = scripts", "6 = category @ ../category.pack", "7 = stat @ ../stat.pack"])
        # Elsewhere, by --scripts.
        other = os.path.join(self.root, "elsewhere")
        put(self.root, "elsewhere/scripts.pack", "0 = [proc,a]\n")
        path, stats = init.generate(self.root, "osrs243", None, force=True, scripts=other)
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("scripts = ../../elsewhere\n", rc)
        self.assertIn("33 = ../../elsewhere/scripts.pack", rc)

    def test_spawns(self):
        # No .spawn under server/scripts: no map spawns index, no source line.
        put(self.root, "server/scripts/areas/x.rs2", "")
        path, stats = init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertNotIn("spawns =", rc)
        self.assertNotIn("34 =", rc)
        self.assertIsNone(stats["spawns"])
        # One, however deep: index 34 from its own pack file, server only,
        # and `[sources] spawns` relative to the content root.
        put(self.root, "server/scripts/areas/world/configs/m50_50.spawn", "==== NPC ====\n")
        path, stats = init.generate(self.root, "osrs243", None, force=True)
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("\nspawns = server/scripts\n", rc)
        server = rc.split("[dat2_pack:server]")[1]
        self.assertIn("34 = 34_mapspawns.pack", body(server))
        self.assertNotIn("34 =", rc.split("[dat2_pack:client]")[1].split("[dat2_pack:server]")[0])
        self.assertEqual(body(read(out, "34_mapspawns.pack")), ["0 = spawns", "1 = spawn_squares"])
        # A server-only name table may not take a map spawns group's name.
        put(self.root, "pack/spawns.pack", "0=x\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None, force=True)

    def test_lanes_named(self):
        # --lane: named lanes first, in the order given, then the default=on
        # ones by name (cachepack's rule); each lane's configs is a root.
        put(self.root, "ported/lane_c/lane.ini", "default=off\n")
        path, stats = init.generate(self.root, "osrs243", None, lanes_named=["lane_c", "lane_a"])
        rc = read(os.path.join(self.root, "pack/osrs243"), "pack_revconfig_osrs243.ini")
        self.assertIn("lanes = lane_c lane_a lane_b\n", rc)
        self.assertIn("configs = configs ported/lane_c/configs ported/lane_a/configs "
                      "ported/lane_b/configs server/scripts", rc)
        self.assertEqual(stats["lanes"], ["lane_c", "lane_a", "lane_b"])
        # A default=on lane named explicitly is not repeated.
        path, stats = init.generate(self.root, "osrs243", None, force=True,
                                    lanes_named=["lane_b"])
        self.assertEqual(stats["lanes"], ["lane_b"])
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None, force=True, lanes_named=["nope"])
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None, force=True,
                          lanes_named=["lane_a", "lane_a"])

    def test_lane_member_index(self):
        # An included lane's member index: a snapshot of the base's ids (kept
        # as the base names them) plus its own, which become a pinned client
        # table. A name its ledger allocates stays the ledger's.
        put(self.root, "ported/lane_a/configs/all.varp.compack",
            "0=old_name_of_mcannon\n5=curses_varp\n6=lane_npc\n")
        put(self.root, "ported/lane_a/pack/varp.alloc", "6=lane_npc\n")
        path, stats = init.generate(self.root, "osrs243", None, lanes_named=["lane_a"])
        out = os.path.join(self.root, "pack/osrs243")
        self.assertEqual(body(read(out, "tables/lane_a.varp.compack")), ["5=curses_varp"])
        self.assertIn("16 = varp @ ../../configs/all.varp.compack tables/lane_a.varp.compack",
                      body(read(out, "2_configs.pack")))
        self.assertEqual(stats["lane_compack"], 1)
        # Not built in: not read.
        path, stats = init.generate(self.root, "osrs243", None, force=True)
        self.assertNotIn("lane_a.varp.compack", read(out, "2_configs.pack"))
        # An added name the base holds at another id is an error.
        put(self.root, "ported/lane_a/configs/all.varp.compack", "7=mcannon\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None, force=True, lanes_named=["lane_a"])
        self.assertIn("mcannon is 7 here and 0", str(cm.exception))

    def test_lane_member_index_shared(self):
        # Two included lanes carrying the same added record (curses and
        # summoning both hold varbit 20411): the first lane's table has it,
        # the second's skips it, as cachepack's layering does. The same name
        # at another id in the later lane is an error.
        put(self.root, "ported/lane_a/configs/all.varp.compack", "5=shared_varp\n")
        put(self.root, "ported/lane_b/configs/all.varp.compack", "5=shared_varp\n8=b_varp\n")
        path, stats = init.generate(self.root, "osrs243", None, lanes_named=["lane_a", "lane_b"])
        out = os.path.join(self.root, "pack/osrs243")
        self.assertEqual(body(read(out, "tables/lane_a.varp.compack")), ["5=shared_varp"])
        self.assertEqual(body(read(out, "tables/lane_b.varp.compack")), ["8=b_varp"])
        self.assertEqual(stats["lane_compack"], 2)
        put(self.root, "ported/lane_b/configs/all.varp.compack", "9=shared_varp\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None, force=True, lanes_named=["lane_a", "lane_b"])
        self.assertIn("shared_varp is 9 here and 5", str(cm.exception))

    def test_hash_matches_rscache(self):
        # hash_djb2 over signed chars (RSCache_ArchiveNameHashDat2).
        self.assertEqual(init.dat2_name_hash(""), 0)
        self.assertEqual(init.dat2_name_hash("a"), 97)
        self.assertEqual(init.dat2_name_hash("ab"), 97 * 31 + 98)
        self.assertEqual(init.dat2_name_hash("\xe9"), -23)

    def test_regenerate_keeps_unchanged_files(self):
        """A regeneration with nothing changed rewrites nothing: the files keep
        their mtimes, so a builder that judges the tree by time (the script
        pack's staleness check) does not see an edit. A changed file is
        rewritten, and only it."""
        _, first = init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        old = 1_000_000_000
        paths = [os.path.join(d, f) for d, _, fs in os.walk(out) for f in fs]
        for p in paths:
            os.utime(p, (old, old))
        _, again = init.generate(self.root, "osrs243", None, force=True)
        self.assertEqual(again["unchanged"], first["files"])
        self.assertEqual([p for p in paths if os.stat(p).st_mtime != old], [])
        put(self.root, "gamevals/gamevals.filepack", "10=gameval_10\n14=gameval_14\n16=gameval_16\n")
        _, edited = init.generate(self.root, "osrs243", None, force=True)
        self.assertEqual(edited["unchanged"], first["files"] - 1)
        self.assertEqual([os.path.relpath(p, out) for p in paths if os.stat(p).st_mtime != old],
                         ["24_gamevals.pack"])
        self.assertIn("16 = gameval_16", read(out, "24_gamevals.pack"))

    def test_existing_needs_force(self):
        init.generate(self.root, "osrs243", None)
        with self.assertRaises(SystemExit):
            init.generate(self.root, "osrs243", None)
        init.generate(self.root, "osrs243", None, force=True)

    def test_gap_conflicting_ledgers(self):
        put(self.root, "ported/lane_a/pack/npc.alloc", "27999=td_server\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None)
        self.assertIn("td_server is 27999 here and 27401", str(cm.exception))

    def test_gap_name_with_space(self):
        put(self.root, "pack/7_models.pack", "0=npc/goblin extra(1)\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None)
        self.assertIn("7_models.pack:1", str(cm.exception))

    def test_gap_raw_and_named_gameval(self):
        put(self.root, "gamevals/gamevals.filepack", "1=gameval_1\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None)


    def test_pure_client(self):
        """--pure: the client half lists only what the base cache holds; the
        rest stays the server's, pinned, and is a lane candidate."""
        put(self.root, "configs/all.npc.compack", "0=hans\n1=man\n2=ours_in_all\n")
        inventory = {
            2: {9: {0, 1}, 16: {0}, 18: {0}},   # npc 2 is the tree's
            7: {0: {0}},                        # model 1 is the tree's
            12: {0: {0}, 1: {0}, 2: {0}, 3: {0}},
            24: {0: set(), 1: set(), 3: set(), 4: set(), 10: set()},
        }
        _, stats = init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("client = pure", rc)
        self.assertEqual(body(read(out, "7_models.pack")), ["0 = npc/goblin"])
        configs = body(read(out, "2_configs.pack"))
        self.assertIn("9 = npc @ tables/npc.cache.compack", configs)
        self.assertEqual(body(read(out, "tables/npc.cache.compack")), ["0=hans", "1=man"])
        self.assertEqual(body(read(out, "tables/npc.tree.compack")), ["2=ours_in_all"])
        server = body(read(out, "2_configs.server.pack"))
        npc = [l for l in server if l.startswith("9 = npc @")][0].split("@")[1].split()
        # Every name is still the server's, client table first.
        self.assertEqual(npc[0], "tables/npc.cache.compack")
        self.assertIn("tables/npc.tree.compack", npc)
        self.assertIn("tables/npc.client.alloc", npc)
        gv = body(read(out, "24_gamevals.pack"))
        self.assertNotIn("14 = gameval_14", gv)
        self.assertIn("10 = gameval_10", gv)
        cands = body(read(out, "lane_candidates.txt"))
        self.assertIn("record npc 2 ours_in_all", cands)
        self.assertIn("record npc 27400 td_melee", cands)
        self.assertIn("group 7 1 npc/hans", cands)
        self.assertIn("group 24 14 gameval_14", cands)
        self.assertNotIn("record npc 27401 td_server", cands)  # never the client's
        self.assertEqual(stats["candidates"], len(cands))

    def test_pure_is_the_labelled_default(self):
        self.assertTrue(init.is_labelled("osrs243"))
        self.assertFalse(init.is_labelled("osrs243_summoning"))
        with self.assertRaises(init.Gap):  # no base cache to hold the client to
            init.generate(self.root, "osrs243", None, pure=True)


if __name__ == "__main__":
    unittest.main()
