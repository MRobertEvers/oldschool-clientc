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


def stated_gameval(root, rev, name, names):
    """gamevals/<rev>/<name>.bin + .memberpack as tools/pack_revision_statements.py
    writes them: a stored group (an uncompressed container of one file per id,
    each the bare name) and its file ids."""
    import struct
    ids = sorted(names)
    files = [names[i].encode() for i in ids]
    if len(files) == 1:
        payload = files[0]
    else:
        payload = b"".join(files)
        sizes = b"".join(struct.pack(">i", len(f) if k == 0 else len(f) - len(files[k - 1]))
                         for k, f in enumerate(files))
        payload += sizes + b"\x01"
    stored = b"\x00" + struct.pack(">I", len(payload)) + payload + b"\x00\x01"
    path = os.path.join(root, "gamevals", rev, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".bin", "wb") as f:
        f.write(stored)
    put(root, "gamevals/%s/%s.memberpack" % (rev, name),
        "".join("%d=record_%d\n" % (i, i) for i in ids))


def body(text):
    """The lines that are not comments or blank."""
    return [l for l in text.split("\n") if l.strip() and not l.lstrip().startswith(";")]


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pack_revconfig_init.")
        r = self.root
        put(r, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n"
                           "[source]\ndir = /caches/cache.osrs243\n")
        # The revision's own sources, in its folder: there is no pack/ root.
        put(r, "pack/osrs243/2_configs.pack", "// header\n9=npc\n16=varp\n18=config_18\n")
        put(r, "pack/osrs243/7_models.pack", "0=npc/goblin\n1=npc/hans\n")
        put(r, "pack/osrs243/12_clientscripts.pack",
            '0=tt_init hashcode(687955329)\n'
            '1=hex hashname("[proc,hex]")\n'
            '2=plain\n'
            '3=commented hashname("3338")  // objectId pack\n')
        put(r, "configs/all.npc.compack", "0=hans\n1=man  // cache: npc_1\n")
        put(r, "configs/all.varp.compack", "0=mcannon\n")
        # Our names (rscache_nameids.h): td_melee a client cache holds, the
        # rest numbered by the build past the pinned high-water mark.
        put(r, "pack/osrs243/npc.names", "// ours\n27400=td_melee\ntd_server\n")
        put(r, "pack/osrs243/varp.names", "bankpin\n")
        put(r, "ported/lane_a/lane.ini", "; default=on in a comment is not the key\n"
                                         "default=off\n")
        put(r, "ported/lane_a/pack/npc.names", "td_server\nlane_npc\n")
        put(r, "ported/lane_b/lane.ini", "default = on\n")
        put(r, "gamevals/gamevals.filepack", "10=gameval_10\n14=gameval_14\n")
        put(r, "pack/osrs243/stat.pack", "// skills\n0=attack\n1=defence\n")
        put(r, "pack/osrs243/category.pack", "5=cooked_meat\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def test_no_root(self):
        """Nothing at the top of pack/ is read: a pack file or name table there
        is no layout's."""
        put(self.root, "pack/9_textures.pack", "0=t\n")
        put(self.root, "pack/inv.names", "root_inv\n")
        put(self.root, "pack/zzz.pack", "0=z\n")
        init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertNotIn("9 = ", rc)
        self.assertNotIn("zzz", read(out, "32_server.pack"))
        self.assertFalse(os.path.exists(os.path.join(out, "tables/inv.server.names")))
        # A tree whose meta.ini names no revision has no source folder.
        put(self.root, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None, force=True)

    def test_layout(self):
        path, stats = init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        self.assertEqual(path, os.path.join(out, "pack_revconfig_osrs243.ini"))
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("revision = 243", rc)
        self.assertIn("content = ../..", rc)
        self.assertIn("rev = osrs243", rc)
        self.assertNotIn("\nbase =", rc)  # the build's argument, not the file's
        self.assertNotIn("client =", rc)  # the group lines say what the client holds
        # lane_b is default=on, lane_a only says it in a comment.
        self.assertIn("configs = configs ported/lane_b/configs server/scripts", rc)
        self.assertIn("lanes = lane_b", rc)
        self.assertNotIn("[name_hashes]", rc)
        self.assertIn("[dat2_pack:client]", rc)
        self.assertIn("24 = 24_gamevals.pack", rc)
        server = rc.split("[dat2_pack:server]")[1]
        self.assertEqual(body(server), ["master_index = 255", "2 = 2_configs.server.pack",
                                        "32 = 32_server.pack"])
        # The server-only index: the packer's three groups, then every
        # `pack/osrs243/<ns>.pack` that is not an index's pack file, as a name table.
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = lanes", "4 = inputs",
            "5 = category @ category.pack", "6 = stat @ stat.pack"])
        self.assertEqual(stats["lanes"], ["lane_b"])
        self.assertEqual(stats["name_tables"], 2)
        # No compiled scripts: no scripts index, no `scripts` group or source.
        self.assertNotIn("scripts =", rc)
        self.assertIsNone(stats["scripts"])

        # Index 2: types name tables, a raw group names none. The source list,
        # 2_configs.pack, is left as it is.
        self.assertIn("2 = 2_configs.client.pack", rc)
        self.assertEqual(read(out, "2_configs.pack"), "// header\n9=npc\n16=varp\n18=config_18\n")
        self.assertEqual(body(read(out, "2_configs.client.pack")), [
            "9 = npc @ ../../configs/all.npc.compack tables/npc.client.names",
            "16 = varp @ ../../configs/all.varp.compack",
            "18 = config_18"])
        # The server output lists the server-only names too, with the ids the
        # build gives them: the band, 0x01000000 + n per namespace, the
        # lane's without the line the tree already states.
        self.assertEqual(body(read(out, "2_configs.server.pack")), [
            "9 = npc @ ../../configs/all.npc.compack tables/npc.client.names "
            "tables/npc.server.names tables/lane_a.npc.server.names",
            "16 = varp @ ../../configs/all.varp.compack tables/varp.server.names"])
        self.assertEqual(body(read(out, "tables/npc.client.names")), ["27400=td_melee"])
        self.assertEqual(body(read(out, "tables/npc.server.names")), ["16777216=td_server"])
        self.assertEqual(body(read(out, "tables/lane_a.npc.server.names")), ["16777217=lane_npc"])
        self.assertEqual(body(read(out, "tables/varp.server.names")), ["16777216=bankpin"])
        self.assertEqual(stats["restated"], 1)

        # The revision's own asset pack files are its sources, listed as they
        # are: names, ids and name hashes are the tree's lines.
        self.assertIn("12 = 12_clientscripts.pack", rc)
        self.assertIn('1=hex hashname("[proc,hex]")', read(out, "12_clientscripts.pack"))
        self.assertEqual([f for f in os.listdir(out) if f.endswith(".hashes")], [])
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
            "5 = scripts", "6 = category @ category.pack", "7 = stat @ stat.pack"])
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
        put(self.root, "pack/osrs243/spawns.pack", "0=x\n")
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
        put(self.root, "ported/lane_a/pack/varp.names", "6=lane_npc\n")
        path, stats = init.generate(self.root, "osrs243", None, lanes_named=["lane_a"])
        out = os.path.join(self.root, "pack/osrs243")
        self.assertEqual(body(read(out, "tables/lane_a.varp.compack")), ["5=curses_varp"])
        self.assertIn("16 = varp @ ../../configs/all.varp.compack tables/lane_a.varp.compack",
                      body(read(out, "2_configs.client.pack")))
        self.assertEqual(stats["lane_compack"], 1)
        # Not built in: not read.
        path, stats = init.generate(self.root, "osrs243", None, force=True)
        self.assertNotIn("lane_a.varp.compack", read(out, "2_configs.client.pack"))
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

    def test_server_revconfig(self):
        """server_revconfig_<name>.ini beside the pack revconfig: the pack
        revconfig by its name, the wire (the name unless --wire), the [logout]
        clocks the client's revconfig states and the CRC check off."""
        cache_ini = os.path.join(self.root, "rc", "client_revconfig_osrs243.ini")
        put(self.root, "rc/client_revconfig_osrs243.ini",
            "[features]\nx=1\n[logout]\n; a comment\nno_connection_ticks=500 ; five minutes\n"
            "no_response_ticks = 420\n[lowmem]\nlogin_flag=1\n")
        init.generate(self.root, "osrs243", None, client_revconfig=cache_ini)
        out = os.path.join(self.root, "pack/osrs243")
        self.assertEqual(body(read(out, "server_revconfig_osrs243.ini")),
                         ["[server]", "pack_revconfig = pack_revconfig_osrs243.ini",
                          "wire = osrs243", "[logout]", "no_connection_ticks = 500",
                          "no_response_ticks = 420", "[login]", "check_crcs = 0"])
        # Not reached from the pack revconfig, so not in the layout hash.
        self.assertNotIn("server_revconfig", read(out, "pack_revconfig_osrs243.ini"))
        # A client revconfig with no [logout] states none; --wire is kept.
        put(self.root, "rc/client_revconfig_osrs243.ini", "[features]\nx=1\n")
        init.generate(self.root, "osrs243", None, force=True, wire="osrs242",
                      client_revconfig=cache_ini)
        self.assertEqual(body(read(out, "server_revconfig_osrs243.ini")),
                         ["[server]", "pack_revconfig = pack_revconfig_osrs243.ini",
                          "wire = osrs242", "[logout]", "[login]", "check_crcs = 0"])
        # A [logout] key the server does not read stops the run.
        put(self.root, "rc/client_revconfig_osrs243.ini", "[logout]\nidle_ticks=5\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None, force=True, client_revconfig=cache_ini)

    def test_existing_needs_force(self):
        init.generate(self.root, "osrs243", None)
        with self.assertRaises(SystemExit):
            init.generate(self.root, "osrs243", None)
        init.generate(self.root, "osrs243", None, force=True)

    def test_gap_conflicting_ledgers(self):
        # Two pins of one name must agree (a lane may pin a name the root
        # numbers, never re-pin one the root pins).
        put(self.root, "pack/osrs243/npc.names", "27400=td_melee\n27401=td_server\n")
        put(self.root, "ported/lane_a/pack/npc.names", "27999=td_server\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None)
        self.assertIn("`td_server` is pinned at 27401 and at 27999", str(cm.exception))

    def test_gap_name_with_space(self):
        put(self.root, "pack/osrs243/7_models.pack", "0=npc/goblin extra(1)\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None)
        self.assertIn("7_models.pack:1", str(cm.exception))

    def test_gap_raw_and_named_gameval(self):
        put(self.root, "gamevals/gamevals.filepack", "1=gameval_1\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None)


    def test_pure_client(self):
        """--pure: the client half lists only what the base cache holds; the
        rest stays the server's, pinned, and is a lane candidate. The
        revision's own source pack files are the cache's groups: one the
        cache lacks refuses the layout."""
        put(self.root, "configs/all.npc.compack", "0=hans\n1=man\n2=ours_in_all\n")
        inventory = {
            2: {9: {0, 1}, 16: {0}, 18: {0}},   # npc 2 is the tree's
            7: {0: {0}},                        # model 1 is not the cache's
            12: {0: {0}, 1: {0}, 2: {0}, 3: {0}},
            24: {0: set(), 1: set(), 3: set(), 4: set(), 10: set()},
        }
        put(self.root, "configs/all.varbit.compack", "0=varbit_x\n")
        for g, n in ((0, "gameval_obj"), (1, "gameval_npc"), (4, "gameval_varbit"),
                     (10, "gameval_10")):
            stated_gameval(self.root, "osrs243", n, {0: "x"})
        stated_gameval(self.root, "osrs243", "gameval_varp", {0: "mcannon"})
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        self.assertIn("7_models.pack:2: group 1 is not in the base cache", str(e.exception))
        put(self.root, "pack/osrs243/7_models.pack", "0=npc/goblin\n")
        _, stats = init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertNotIn("client =", rc)
        self.assertNotIn("[pure]", rc)
        self.assertIn("7 = 7_models.pack", rc)
        configs = body(read(out, "2_configs.client.pack"))
        self.assertIn("9 = npc @ tables/npc.cache.compack", configs)
        self.assertEqual(body(read(out, "tables/npc.cache.compack")), ["0=hans", "1=man"])
        self.assertEqual(body(read(out, "tables/npc.tree.compack")), ["2=ours_in_all"])
        server = body(read(out, "2_configs.server.pack"))
        npc = [l for l in server if l.startswith("9 = npc @")][0].split("@")[1].split()
        # Every name is still the server's, client table first.
        self.assertEqual(npc[0], "tables/npc.cache.compack")
        self.assertIn("tables/npc.tree.compack", npc)
        self.assertIn("tables/npc.client.names", npc)
        gv = body(read(out, "24_gamevals.pack"))
        self.assertNotIn("14 = gameval_14", gv)
        self.assertIn("10 = osrs243/gameval_10", gv)  # the cache's, stated
        self.assertIn("3 = osrs243/gameval_varp", gv)
        self.assertFalse(os.path.exists(os.path.join(out, "lane_candidates.txt")))

    def test_pure_gamevals_must_match_the_tree(self):
        """A stated gameval name the tree spells otherwise (its kind stripped)
        refuses the layout, naming both spellings."""
        inventory = {2: {9: {0, 1}, 16: {0}, 18: {0}}, 7: {0: {0}, 1: {0}},
                     12: {0: {0}, 1: {0}, 2: {0}, 3: {0}}, 24: {3: {0}}}
        stated_gameval(self.root, "osrs243", "gameval_varp", {0: "mcannon_cache"})
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        self.assertIn("`mcannon_cache`, the tree `mcannon`", str(e.exception))
        put(self.root, "configs/all.varp.compack", "0=varp_mcannon_cache\n")
        init.generate(self.root, "osrs243", None, pure=True, inventory=inventory,
                      force=True)  # the tree's kind-carrying name, stripped, agrees

    def test_world(self):
        """--world-client configs/torirs: the world's records are named by its
        own .names tables after the revision's, a record it states in place of
        the cache's is except()ed, and its own files are file("torirs/...")."""
        put(self.root, "configs/torirs/.revision", "torirs\n")
        put(self.root, "configs/torirs/npc.names", "// ours\n1=man\n5=ours\n")
        put(self.root, "configs/torirs/ours.npc", "[man]\nname=Ours\n\n[ours]\nname=O\n")
        put(self.root, "scripts/torirs/plain.cs2", "[proc,plain]\n")
        inventory = {2: {9: {0, 1}, 16: {0}, 18: {0}}, 7: {0: {0}},
                     12: {0: {0}, 1: {0}, 2: {0}, 3: {0}}, 24: {}}
        init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                      world_roots=["configs/torirs"])
        out = os.path.join(self.root, "pack/torirs")
        rc = read(out, "pack_revconfig_torirs.ini")
        self.assertIn("configs = configs ported/lane_b/configs configs/torirs server/scripts", rc)
        self.assertIn("statements = ../osrs243", rc)
        self.assertNotIn("client =", rc)
        configs = body(read(out, "2_configs.client.pack"))
        self.assertIn('9 = npc @ ../../configs/all.npc.compack except("man") '
                      '../../configs/torirs/npc.names', configs)
        # A world restates the revision's pack files (pack/osrs243/), the
        # model the cache lacks left out, its own files file()d.
        self.assertIn('2 = plain file("torirs/plain")', body(read(out, "12_clientscripts.pack")))
        self.assertEqual(body(read(out, "7_models.pack")), ["0 = npc/goblin"])
        self.assertIn("pack/osrs243/7_models.pack", read(out, "7_models.pack"))
        # A world file no group of the cache is named for is an error, not left out.
        put(self.root, "scripts/torirs/nothing.cs2", "[proc,nothing]\n")
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                          world_roots=["configs/torirs"], force=True)
        self.assertIn("scripts/torirs/nothing", str(e.exception))
        # A record the world states that its tables do not name, likewise.
        os.remove(os.path.join(self.root, "scripts/torirs/nothing.cs2"))
        put(self.root, "configs/torirs/ours.npc", "[man]\nname=Ours\n\n[ours]\nname=O\n\n[stray]\nname=S\n")
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                          world_roots=["configs/torirs"], force=True)
        self.assertIn("stray", str(e.exception))

    def test_spawns_behind_a_link(self):
        """A lane mirrors the tree with directory links: a .spawn behind one is
        still the tree's, and its map spawns index is still written."""
        real = os.path.join(self.root, "elsewhere", "areas")
        put(self.root, "elsewhere/areas/m50_50.spawn", "==== NPC ====\nman 3200 3200 0\n")
        os.makedirs(os.path.join(self.root, "server", "scripts"), exist_ok=True)
        os.symlink(real, os.path.join(self.root, "server", "scripts", "areas"))
        self.assertTrue(init.has_spawns(self.root))

    def test_world_maps(self):
        """A world's own copy of a map square (maps/torirs/m50_50.*, what the
        editor saves on a world) is the cache group's file("torirs/m50_50")."""
        put(self.root, "configs/torirs/.revision", "torirs\n")
        put(self.root, "pack/osrs243/5_maps.pack", "12850=m50_50\n12851=m50_51\n")
        put(self.root, "maps/torirs/m50_50.jm2", "==== MAP ====\n")
        put(self.root, "maps/torirs/m50_50.filepack", "0=m50_50.jm2\n")
        inventory = {2: {9: {0, 1}, 16: {0}, 18: {0}}, 5: {12850: {0}, 12851: {0}}, 7: {0: {0}},
                     12: {0: {0}, 1: {0}, 2: {0}, 3: {0}}, 24: {}}
        init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                      world_roots=["configs/torirs"])
        maps = body(read(os.path.join(self.root, "pack/torirs"), "5_maps.pack"))
        self.assertIn('12850 = m50_50 file("torirs/m50_50")', maps)
        self.assertIn("12851 = m50_51", maps)
        # A square the cache lacks: its group is (x << 8) | z, in id order.
        put(self.root, "maps/torirs/m50_49.jm2", "==== MAP ====\n")
        init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                      world_roots=["configs/torirs"], force=True)
        maps = body(read(os.path.join(self.root, "pack/torirs"), "5_maps.pack"))
        self.assertEqual(maps[:3], ['12849 = m50_49 file("torirs/m50_49")',
                                    '12850 = m50_50 file("torirs/m50_50")', "12851 = m50_51"])

    def test_world_server_names(self):
        """A world's own server-only name (an unpinned line of its table) is
        the server's alone: a generated server table states it with the
        band's next id after every tree name, and the client line does not
        list it. A client type's table must pin every line."""
        put(self.root, "configs/torirs/.revision", "torirs\n")
        put(self.root, "configs/torirs/npc.names", "5=ours\n")
        put(self.root, "configs/torirs/ours.npc", "[ours]\nname=O\n")
        put(self.root, "configs/torirs/varp.names", "// the world's varps\nvarp_torirs_quest\n")
        inventory = {2: {9: {0, 1}, 16: {0}, 18: {0}}, 7: {0: {0}},
                     12: {0: {0}, 1: {0}, 2: {0}, 3: {0}}, 24: {}}
        init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                      world_roots=["configs/torirs"])
        out = os.path.join(self.root, "pack/torirs")
        client = [l for l in body(read(out, "2_configs.client.pack")) if l.startswith("16 = varp")]
        self.assertEqual(len(client), 1)
        self.assertNotIn("torirs", client[0])
        server = [l for l in body(read(out, "2_configs.server.pack")) if l.startswith("16 = varp")]
        self.assertIn("tables/torirs.varp.server.names", server[0])
        self.assertNotIn("configs/torirs/varp.names", server[0])
        # bankpin is the tree's first server-only varp; the world's comes after.
        self.assertEqual(body(read(out, "tables/torirs.varp.server.names")),
                         ["%d=varp_torirs_quest" % (0x01000000 + 1)])
        self.assertEqual(body(read(out, "tables/varp.server.names")), ["%d=bankpin" % 0x01000000])
        # The world's pins-only npc table is still the client's table as it is.
        self.assertIn("../../configs/torirs/npc.names", [l for l in body(read(out, "2_configs.client.pack"))
                                                         if l.startswith("9 = npc")][0])
        put(self.root, "configs/torirs/npc.names", "5=ours\nserver_npc\n")
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "torirs", None, pure=True, inventory=inventory,
                          world_roots=["configs/torirs"], force=True)
        self.assertIn("npc record ships", str(e.exception))

    def test_pure_is_the_labelled_default(self):
        self.assertTrue(init.is_labelled("osrs243"))
        self.assertFalse(init.is_labelled("osrs243_summoning"))
        with self.assertRaises(init.Gap):  # no base cache to hold the client to
            init.generate(self.root, "osrs243", None, pure=True)

class Revision(unittest.TestCase):
    """The revision mode: a cache content_assets.py filed into the shared
    folders (pack/osrs1/ holds its pack files and meta.ini, configs/osrs1/ its
    records) and world.ini naming the server half."""

    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pack_revconfig_init_rev.")
        r = self.root
        # The tree around it: none of this is the revision's world.
        put(r, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n")
        put(r, "pack/osrs243/2_configs.pack", "9=npc\n")
        put(r, "pack/osrs243/stat.pack", "0=attack_243\n")
        put(r, "configs/all.npc.compack", "0=hans\n")
        put(r, "server/scripts/build/scripts.pack", "0 = [proc,a]\n")
        put(r, "server/scripts/x/configs/m.spawn", "==== NPC ====\n")
        put(r, "ported/lane_b/lane.ini", "default=on\n")
        put(r, "fields/npc.ini", "")
        p = "pack/osrs1/"
        put(r, p + "meta.ini", "[cache]\nepoch = 2\nrevision = 1\nrev_name = osrs1\n"
                               "[source]\ndir = cache.osrs1\n")
        put(r, p + "5_maps.pack", '// files: maps/\n0=m50_50 file("osrs1/m50_50")\n')
        put(r, p + "15_musicpatches.pack", '// files: patches/\n0=patch_0 file("p")\n')
        # The cache's own name hashes on the lines, as content_assets.py writes them.
        put(r, p + "6_musictracks.pack", '// files: songs/\n'
                                         '0=song_0 hashname("scape main") file("scape_main")\n'
                                         '1=song_1 hashcode(-7) file("osrs1/song_1")\n')
        put(r, p + "5_maps.xteas.json", "[]\n")
        put(r, "configs/osrs1/groups.pack", "9=npc\n16=varp\n18=config_18\n32=hitsplat\n")
        put(r, "configs/osrs1/all.npc.compack", "0=npc_0\n")
        put(r, "configs/osrs1/all.varp.compack", "0=varp_0\n")
        put(r, "configs/osrs1/config_18.bin", "")
        put(r, p + "world.ini", "[sources]\nregisters = .\nids = engine_ids.ini\n"
                                "scripts = server/scripts/osrs1/build\n"
                                "[names]\nstat = server/scripts/osrs1/stat.pack\n"
                                "[spawns]\nserver/scripts/osrs1/t/configs/t.spawn\n")
        put(r, p + "engine_ids.ini", "inv = inv_93\n")
        put(r, "server/scripts/osrs1/stat.pack", "0=attack\n")
        put(r, "server/scripts/osrs1/build/scripts.pack", "0 = [login,_]\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def gen(self, **kw):
        return init.generate_revision(self.root, "osrs1", **kw)

    def test_layout(self):
        path, stats = self.gen()
        out = os.path.join(self.root, "pack/osrs1")
        self.assertEqual(path, os.path.join(out, "pack_revconfig_osrs1.ini"))
        rc = read(out, "pack_revconfig_osrs1.ini")
        self.assertIn("revision = 1\n", rc)
        self.assertIn("\ncontent = ../..\n", rc)
        self.assertIn("\nrev = osrs1\n", rc)
        self.assertIn("\nconfigs = configs/osrs1\n", rc)
        self.assertNotIn("\nlanes =", rc)  # none: no line
        self.assertNotIn("\nbase =", rc)  # torirspack build --base
        self.assertNotIn("client =", rc)
        # Its names are pack/osrs1/ and configs/osrs1/, not the tree's.
        self.assertIn("\nnames = revision\n", rc)
        self.assertIn("\nscripts = ../../server/scripts/osrs1/build\n", rc)
        self.assertIn("\nspawns = server/scripts/osrs1/t/configs/t.spawn\n", rc)
        self.assertIn("\nregisters = ../..\n", rc)
        self.assertIn("\nkeys = 5_maps.xteas.json\n", rc)
        self.assertIn("\nids = engine_ids.ini\n", rc)
        client = rc.split("[dat2_pack:client]")[1].split("[dat2_pack:server]")[0]
        self.assertEqual(body(client), ["master_index = 255", "2 = 2_configs.pack",
                                        "5 = 5_maps.pack", "6 = 6_musictracks.pack",
                                        "15 = 15_musicpatches.pack"])
        # The cache's name hashes are on the pack lines: no [name_hashes].
        self.assertNotIn("[name_hashes]", rc)
        server = rc.split("[dat2_pack:server]")[1]
        self.assertEqual(body(server), [
            "master_index = 255", "2 = 2_configs.server.pack", "32 = 32_server.pack",
            "33 = ../../server/scripts/osrs1/build/scripts.pack", "34 = 34_mapspawns.pack"])
        self.assertEqual(body(read(out, "2_configs.pack")), [
            "9 = npc @ ../../configs/osrs1/all.npc.compack",
            "16 = varp @ ../../configs/osrs1/all.varp.compack",
            "18 = config_18"])
        self.assertEqual(stats["absent"], ["hitsplat"])
        # The index pack files are content_assets.py's, left as they are.
        self.assertEqual(read(out, "5_maps.pack"),
                         '// files: maps/\n0=m50_50 file("osrs1/m50_50")\n')
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = lanes", "4 = inputs",
            "5 = scripts", "6 = engine_ids", "7 = stat @ ../../server/scripts/osrs1/stat.pack"])

    def test_nothing_unnamed(self):
        # Without world.ini the world packs no scripts, tables, spawns or ids,
        # whatever the tree holds.
        os.remove(os.path.join(self.root, "pack/osrs1/world.ini"))
        path, stats = self.gen()
        rc = read(os.path.dirname(path), "pack_revconfig_osrs1.ini")
        for line in ("\nids =", "\nspawns =", "\nscripts =", "34 =", "33 =", "registers"):
            self.assertNotIn(line, rc)
        self.assertEqual(body(read(os.path.dirname(path), "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = lanes", "4 = inputs"])

    def test_tree_output_unchanged_by_revision(self):
        path, stats = init.generate(self.root, "osrs243", "/caches/cache.osrs243")
        rc = read(os.path.dirname(path), "pack_revconfig_osrs243.ini")
        self.assertNotIn("osrs1", rc)
        self.assertEqual(stats["lanes"], ["lane_b"])

    def test_regenerate_is_stable(self):
        _, first = self.gen()
        _, again = self.gen(force=True)
        self.assertEqual(again["unchanged"], first["files"])

    def test_check_writes_nothing(self):
        """--check: the committed layout against what a regeneration writes;
        a hand edit is named, and nothing is written."""
        path, first = self.gen()
        _, ok = self.gen(check=True)
        self.assertEqual(ok["differ"], [])
        with open(path, "a") as fh:
            fh.write("; edited\n")
        _, stale = self.gen(check=True)
        self.assertEqual(stale["differ"], [os.path.basename(path)])
        with open(path) as fh:
            self.assertTrue(fh.read().endswith("; edited\n"))


if __name__ == "__main__":
    unittest.main()
