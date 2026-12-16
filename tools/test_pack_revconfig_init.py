#!/usr/bin/env python3
"""tools/pack_revconfig_init.py on a synthetic content tree. Hermetic.

    python3 tools/test_pack_revconfig_init.py

The generator writes a NEW world's (or revision's) pack folder once and
refuses a folder that has its pack revconfig: every file it writes is the
world's own, hand-kept, from then on.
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
    each the bare name) and its file ids. The world states them itself: its
    24_gamevals.pack line's file() and its revconfig's [statements]
    (unpack_revconfig)."""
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


def unpack_revconfig(root, world, statements):
    """pack/<world>/pack_revconfig_<world>.ini as `cachepack unpack` leaves it:
    [sources] and the [statements] of the files it wrote, no
    [dat2_pack:client]."""
    put(root, "pack/%s/pack_revconfig_%s.ini" % (world, world),
        "; The %s tree cachepack unpack wrote.\n[sources]\ncontent = ../..\nrev = %s\n\n"
        "[statements]\n%s" % (world, world, "".join("%s = %s\n" % kv for kv in statements)))


# What the osrs243 unpack states: its statements beside its tables (bare
# names), and the files it wrote elsewhere, each by its path.
OSRS243_STATED = [
    ("2_configs.groups", "2_configs.groups"),
    ("config_18.memberpack", "../../configs/osrs243/config_18.memberpack"),
    ("gameval_10.memberpack", "../../gamevals/osrs243/gameval_10.memberpack"),
    ("all.npc.order", "../../configs/osrs243/all.npc.order"),
]


def body(text):
    """The lines that are not comments or blank."""
    return [l for l in text.split("\n") if l.strip() and not l.lstrip().startswith(";")]


def header_lines(text, n):
    return text.split("\n")[:n]


def section(rc, name):
    """The body lines of one `[name]` section of a revconfig."""
    return body(rc.split("[%s]\n" % name, 1)[1].split("\n[", 1)[0])


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pack_revconfig_init.")
        r = self.root
        put(r, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n"
                           "[source]\ndir = /caches/cache.osrs243\n")
        # The revision's own sources, in its folder: there is no pack/ root.
        put(r, "pack/osrs243/2_configs.pack",
            '// header\n9=npc\n16=varp\n18=config_18 file("osrs243/config_18")\n')
        put(r, "pack/osrs243/7_models.pack",
            '0=npc/goblin file("osrs243/npc/goblin")\n1=npc/hans file("osrs1/npc/hans")\n')
        put(r, "pack/osrs243/12_clientscripts.pack",
            '0=tt_init hashcode(687955329)\n'
            '1=hex hashname("[proc,hex]")\n'
            '2=plain\n'
            '3=commented hashname("3338")  // objectId pack\n')
        # The revision's id tables (rscache_nameids.h): pinned lines a client
        # cache holds, bare lines the server's alone (the band).
        put(r, "pack/osrs243/npc.pack", "0=hans\n1=man  // cache: npc_1\n// ours\n27400=td_melee\ntd_server\n")
        put(r, "pack/osrs243/varp.pack", "0=mcannon\nbankpin\n")
        # The gameval groups the unpack carried as bytes: its 24_gamevals.pack
        # lines name them (the namespaces' groups are written from names).
        put(r, "pack/osrs243/24_gamevals.pack",
            '10 = gameval_10 file("osrs243/gameval_10")\n14 = gameval_14 file("osrs243/gameval_14")\n')
        put(r, "pack/osrs243/stat.pack", "// skills\n0=attack\n1=defence\n")
        put(r, "pack/osrs243/category.pack", "5=cooked_meat\n")
        # The raw config group's bytes, and the revision's statements.
        put(r, "configs/osrs243/config_18.bin", "")
        put(r, "configs/osrs243/config_18.memberpack", "0=a\n")
        put(r, "gamevals/osrs243/gameval_10.memberpack", "0=a\n")
        put(r, "configs/osrs243/all.npc.order", "0=a\n")
        unpack_revconfig(r, "osrs243", OSRS243_STATED)
        for f in ("12_clientscripts.groups", "2_configs.groups", "7_models.groups",
                  "8_sprites.encoding", "12_clientscripts.long.vars", "client.crcs"):
            put(r, "pack/osrs243/" + f, "x\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def make_world(self, name):
        """pack/<name>/ as tools/revconfig_new.py new leaves it before the
        generator runs: the revision's id tables and name tables."""
        for f in ("npc.pack", "varp.pack", "stat.pack", "category.pack"):
            put(self.root, "pack/%s/%s" % (name, f), read(self.root, "pack/osrs243/" + f))
        return os.path.join(self.root, "pack", name)

    def test_no_root(self):
        """Nothing at the top of pack/ is read: a pack file or name table there
        is no layout's."""
        put(self.root, "pack/9_textures.pack", "0=t\n")
        put(self.root, "pack/inv.names", "root_inv\n")
        put(self.root, "pack/zzz.pack", "0=z\n")
        # Nor the top of gamevals/: its raw groups are the revision's.
        put(self.root, "gamevals/gamevals.filepack", "17=gameval_17\n")
        init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        self.assertNotIn("gameval_17", read(out, "24_gamevals.pack"))
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertNotIn("9 = ", rc)
        self.assertNotIn("zzz", read(out, "32_server.pack"))
        self.assertFalse(os.path.exists(os.path.join(out, "tables/inv.server.names")))
        # A tree whose meta.ini names no revision has no source folder.
        put(self.root, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "other", None)

    def test_layout(self):
        """The revision's own folder: its source pack files stay as they are;
        the files the generator writes carry the header; [statements] names
        each of the revision's statements by its bare file name."""
        path, stats = init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack", "osrs243")
        self.assertEqual(path, os.path.join(out, "pack_revconfig_osrs243.ini"))
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertEqual(header_lines(rc, 4), [
            "; The osrs243 pack revconfig: what each cache this world builds contains,",
            "; index by index (docs/PACK_REVCONFIG.md). Hand-kept: written once by",
            "; tools/pack_revconfig_init.py when the world was made.", ""])
        self.assertIn("revision = 243", rc)
        self.assertEqual(section(rc, "sources"), ["content = ../..", "rev = osrs243"])
        for gone in ("[world]", "assets =", "statements =", "\nkeys =", "\nbase =", "client =",
                     "configs =", "\nlanes", "[name_hashes]", "Generated", "egenerate"):
            self.assertNotIn(gone, rc)
        # [statements] follows [sources]: (a) the .groups by index, (b) the
        # other statements, (c) the raw config groups' memberpacks, (d) the
        # gameval groups' memberpacks.
        self.assertLess(rc.index("[sources]"), rc.index("[statements]"))
        self.assertLess(rc.index("[statements]"), rc.index("[dat2_pack:client]"))
        self.assertEqual(section(rc, "statements"), [
            "2_configs.groups = 2_configs.groups",
            "7_models.groups = 7_models.groups",
            "12_clientscripts.groups = 12_clientscripts.groups",
            "8_sprites.encoding = 8_sprites.encoding",
            "12_clientscripts.long.vars = 12_clientscripts.long.vars",
            "client.crcs = client.crcs",
            "config_18.memberpack = ../../configs/osrs243/config_18.memberpack",
            "gameval_10.memberpack = ../../gamevals/osrs243/gameval_10.memberpack",
            "all.npc.order = ../../configs/osrs243/all.npc.order"])
        self.assertIn("24 = 24_gamevals.pack", rc)
        self.assertEqual(section(rc, "dat2_pack:server"), [
            "master_index = 255", "2 = 2_configs.server.pack", "32 = 32_server.pack"])
        # The server-only index: the packer's groups, then every
        # `pack/osrs243/<ns>.pack` that is no config type's table, as a name table.
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = names", "4 = inputs",
            "5 = category @ category.pack", "6 = stat @ stat.pack"])
        self.assertEqual(stats["name_tables"], 2)
        # No compiled scripts: no scripts index, no `scripts` group or source.
        self.assertNotIn("scripts =", rc)
        self.assertIsNone(stats["scripts"])

        # Every pack file written starts with the world's header.
        for f in ("2_configs.client.pack", "2_configs.server.pack", "24_gamevals.pack",
                  "32_server.pack"):
            self.assertTrue(read(out, f).startswith(init.pack_header("osrs243")), f)
            self.assertNotIn("Generated", read(out, f))
        self.assertTrue(read(out, "server_revconfig_osrs243.ini").startswith(
            "; The osrs243 server revconfig"))
        self.assertNotIn("Generated", read(out, "server_revconfig_osrs243.ini"))

        # Index 2: a type names its one id table on both lines, and a raw
        # group names its bytes. The source list, 2_configs.pack, is left as it is.
        self.assertIn("2 = 2_configs.client.pack", rc)
        self.assertEqual(read(out, "2_configs.pack"),
                         '// header\n9=npc\n16=varp\n18=config_18 file("osrs243/config_18")\n')
        self.assertEqual(body(read(out, "2_configs.client.pack")), [
            "9 = npc @ npc.pack", "16 = varp @ varp.pack", '18 = config_18 file("osrs243/config_18")'])
        self.assertEqual(body(read(out, "2_configs.server.pack")), [
            "9 = npc @ npc.pack", "16 = varp @ varp.pack"])
        self.assertFalse(os.path.exists(os.path.join(out, "tables")))

        # The revision's own asset pack files are its sources, listed as they are.
        self.assertIn("12 = 12_clientscripts.pack", rc)
        self.assertIn('1=hex hashname("[proc,hex]")', read(out, "12_clientscripts.pack"))
        gv = body(read(out, "24_gamevals.pack"))
        self.assertIn("1 = gameval_npc", gv)
        self.assertIn("12 = gameval_8_sprites", gv)
        self.assertIn('10 = gameval_10 file("osrs243/gameval_10")', gv)
        self.assertIn('14 = gameval_14 file("osrs243/gameval_14")', gv)

    def test_new_world(self):
        """A new world over the revision: the revision's index pack lines as
        they are stated, in the world's own files under its header; raw config
        lines name their bytes; [statements] names the revision's files from
        the world's folder; no [world]."""
        out = self.make_world("torirs")
        put(self.root, "pack/torirs/spawn.packsources", "scripts/a/osrs243/m50_50.spawn\n")
        init.generate(self.root, "torirs", None, wire="osrs243")
        rc = read(out, "pack_revconfig_torirs.ini")
        self.assertEqual(header_lines(rc, 1),
                         ["; The torirs pack revconfig: what each cache this world builds contains,"])
        self.assertEqual(section(rc, "sources"), ["content = ../..", "rev = osrs243"])
        self.assertNotIn("[world]", rc)
        self.assertNotIn("statements =", rc)
        self.assertEqual(section(rc, "statements"), [
            "2_configs.groups = ../osrs243/2_configs.groups",
            "7_models.groups = ../osrs243/7_models.groups",
            "12_clientscripts.groups = ../osrs243/12_clientscripts.groups",
            "8_sprites.encoding = ../osrs243/8_sprites.encoding",
            "12_clientscripts.long.vars = ../osrs243/12_clientscripts.long.vars",
            "client.crcs = ../osrs243/client.crcs",
            "config_18.memberpack = ../../configs/osrs243/config_18.memberpack",
            "gameval_10.memberpack = ../../gamevals/osrs243/gameval_10.memberpack",
            "all.npc.order = ../../configs/osrs243/all.npc.order"])
        self.assertEqual(section(rc, "dat2_pack:client"), [
            "master_index = 255", "2 = 2_configs.client.pack", "7 = 7_models.pack",
            "12 = 12_clientscripts.pack", "24 = 24_gamevals.pack"])
        self.assertEqual(section(rc, "dat2_pack:server"), [
            "master_index = 255", "2 = 2_configs.server.pack", "32 = 32_server.pack",
            "34 = 34_mapspawns.pack"])
        hdr = init.pack_header("torirs")
        self.assertEqual(hdr.split("\n"), [
            "; The torirs world's own pack file: hand-kept, never derived from another",
            "; world's. Each line is one group; a line may name any world's file.",
            "; Written once by tools/pack_revconfig_init.py when the world was made.", "", ""])
        for f in ("2_configs.client.pack", "2_configs.server.pack", "7_models.pack",
                  "12_clientscripts.pack", "24_gamevals.pack", "32_server.pack",
                  "34_mapspawns.pack"):
            self.assertTrue(read(out, f).startswith(hdr), f)
        # The revision's lines, with their file() fields and name hashes.
        self.assertEqual(body(read(out, "7_models.pack")), [
            '0 = npc/goblin file("osrs243/npc/goblin")', '1 = npc/hans file("osrs1/npc/hans")'])
        self.assertEqual(body(read(out, "12_clientscripts.pack")), [
            "0 = tt_init hashcode(687955329)", '1 = hex hashname("[proc,hex]")', "2 = plain",
            '3 = commented hashname("3338")'])
        self.assertEqual(body(read(out, "2_configs.client.pack")), [
            "9 = npc @ npc.pack", "16 = varp @ varp.pack", '18 = config_18 file("osrs243/config_18")'])
        # Its server-only name tables: the world folder's own.
        self.assertEqual(body(read(out, "32_server.pack"))[-2:],
                         ["5 = category @ category.pack", "6 = stat @ stat.pack"])
        self.assertEqual(body(read(out, "34_mapspawns.pack")), ["0 = spawns", "1 = spawn_squares"])
        self.assertIn("wire = osrs243", read(out, "server_revconfig_torirs.ini"))
        # The revision's folder is only read.
        self.assertNotIn("[dat2_pack:client]", read(self.root, "pack/osrs243/pack_revconfig_osrs243.ini"))

    def test_new_world_reads_what_the_revision_states(self):
        """A new world over a made revision takes its statements from the
        revision's revconfig, each path as it states it: a file in any folder
        is found by its statement, never by the revision's name."""
        init.generate(self.root, "osrs243", None)
        put(self.root, "pack/osrs243/pack_revconfig_osrs243.ini",
            read(self.root, "pack/osrs243/pack_revconfig_osrs243.ini").replace(
                "../../configs/osrs243/all.npc.order", "../../orders/npc.order"))
        put(self.root, "pack/osrs243/2_configs.pack",
            '9=npc\n16=varp\n18=config_18 file("elsewhere/c18")\n')
        put(self.root, "configs/elsewhere/c18.bin", "")
        out = self.make_world("torirs")
        init.generate(self.root, "torirs", None)
        rc = read(out, "pack_revconfig_torirs.ini")
        self.assertIn("all.npc.order = ../../orders/npc.order\n", rc)
        self.assertEqual(body(read(out, "2_configs.client.pack"))[-1],
                         '18 = config_18 file("elsewhere/c18")')
        # Its memberpack is the statement named after the line's file:
        # config_18's is not c18's.
        self.assertNotIn("config_18.memberpack", rc)

    def test_raw_config_names_its_file(self):
        """A raw config line with no file() is refused: its bytes are the file
        the line states, not a file found under the revision's name."""
        put(self.root, "pack/osrs243/2_configs.pack", "9=npc\n16=varp\n18=config_18\n")
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None)
        self.assertIn("raw config group config_18 names no file", str(e.exception))
        out = self.make_world("torirs")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "torirs", None)
        self.assertFalse(os.path.exists(os.path.join(out, "pack_revconfig_torirs.ini")))

    def test_pure_world(self):
        """A pure new world: a model the cache lacks is left out, and index 24
        is only the cache's stated gameval groups."""
        out = self.make_world("torirs")
        inventory = {2: {9: {0, 1}, 16: {0}, 18: {0}}, 7: {0: {0}},
                     12: {0: {0}, 1: {0}, 2: {0}, 3: {0}}, 24: {}}
        init.generate(self.root, "torirs", None, pure=True, inventory=inventory)
        self.assertEqual(body(read(out, "7_models.pack")), ['0 = npc/goblin file("osrs243/npc/goblin")'])
        self.assertNotIn("24 =", read(out, "pack_revconfig_torirs.ini"))
        self.assertNotIn("gameval_10.memberpack", read(out, "pack_revconfig_torirs.ini"))

    def test_raw_config_needs_its_bytes(self):
        os.remove(os.path.join(self.root, "configs/osrs243/config_18.bin"))
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None)
        self.assertIn("configs/osrs243/config_18.bin", str(e.exception))
        self.assertFalse(os.path.exists(os.path.join(self.root, "pack/osrs243/2_configs.client.pack")))

    def test_scripts_place(self):
        # The default place is content_layout's, the tree's revision's alike:
        # build/scripts/<name>.
        self.assertFalse(hasattr(init, "scripts_place"))
        self.assertEqual(content_layout.build_scripts("osrs243"), "build/scripts/osrs243")
        # sscompile's output in the default place: a scripts index from its
        # pack file, a `scripts` group, and the source line.
        put(self.root, "build/scripts/osrs243/scripts.pack",
            "; Written by sscompile\n0 = [proc,a]\n4 = [if_button,tanner:tanning_a_1]\n")
        put(self.root, "build/scripts/torirs/scripts.pack", "0 = [proc,a]\n")
        init.generate(self.root, "osrs243", None)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertIn("scripts = ../../build/scripts/osrs243\n", rc)
        self.assertEqual(section(rc, "dat2_pack:server"), [
            "master_index = 255", "2 = 2_configs.server.pack", "32 = 32_server.pack",
            "33 = ../../build/scripts/osrs243/scripts.pack"])
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = names", "4 = inputs",
            "5 = scripts", "6 = category @ category.pack", "7 = stat @ stat.pack"])
        # A new world's default is its own place.
        self.make_world("torirs")
        init.generate(self.root, "torirs", None)
        self.assertIn("scripts = ../../build/scripts/torirs\n",
                      read(self.root, "pack/torirs/pack_revconfig_torirs.ini"))
        # Elsewhere, by --scripts, compiled or not.
        self.make_world("other")
        init.generate(self.root, "other", None, scripts=os.path.join(self.root, "elsewhere"))
        rc = read(self.root, "pack/other/pack_revconfig_other.ini")
        self.assertIn("scripts = ../../elsewhere\n", rc)
        self.assertIn("33 = ../../elsewhere/scripts.pack", rc)

    def test_spawns(self):
        # A .spawn that no list names: no map spawns index (nothing is walked).
        put(self.root, "scripts/areas/osrs243/m50_50.spawn", "==== NPC ====\n")
        path, stats = init.generate(self.root, "osrs243", None)
        rc = read(self.root, "pack/osrs243/pack_revconfig_osrs243.ini")
        self.assertNotIn("spawns =", rc)
        self.assertNotIn("34 =", rc)
        self.assertIsNone(stats["spawns"])
        # Named by the world's spawn.packsources: index 34, server only.
        out = self.make_world("w")
        put(self.root, "pack/w/spawn.packsources", "scripts/areas/osrs243/m50_50.spawn\n")
        init.generate(self.root, "w", None)
        rc = read(out, "pack_revconfig_w.ini")
        self.assertNotIn("spawns =", rc)
        self.assertIn("34 = 34_mapspawns.pack", section(rc, "dat2_pack:server"))
        self.assertNotIn("34 =", rc.split("[dat2_pack:client]")[1].split("[dat2_pack:server]")[0])
        # A server-only name table may not take a map spawns group's name.
        self.make_world("w2")
        put(self.root, "pack/w2/spawns.pack", "0=x\n")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "w2", None)

    def test_hash_matches_rscache(self):
        # hash_djb2 over signed chars (RSCache_ArchiveNameHashDat2).
        self.assertEqual(init.dat2_name_hash(""), 0)
        self.assertEqual(init.dat2_name_hash("a"), 97)
        self.assertEqual(init.dat2_name_hash("ab"), 97 * 31 + 98)
        self.assertEqual(init.dat2_name_hash("\xe9"), -23)

    def test_existing_folder_refused(self):
        """A folder with its pack revconfig is a made world's: hand-kept. A
        second run is refused and touches nothing; there is no force, check
        or world option."""
        out = self.make_world("torirs")
        init.generate(self.root, "torirs", None)
        with open(os.path.join(out, "7_models.pack"), "a") as f:
            f.write("2 = by_hand\n")
        before = {f: read(out, f) for f in os.listdir(out)}
        with self.assertRaises(SystemExit) as e:
            init.generate(self.root, "torirs", None)
        self.assertIn("hand-kept", str(e.exception))
        self.assertEqual({f: read(out, f) for f in os.listdir(out)}, before)
        # The revision's own folder alike.
        init.generate(self.root, "osrs243", None)
        with self.assertRaises(SystemExit):
            init.generate(self.root, "osrs243", None)
        for gone in ("force", "check", "worlds"):
            with self.assertRaises(TypeError):
                init.generate(self.root, "x", None, **{gone: True})
        for flag in ("--force", "--check", "--world=torirs", "--unchanged-stamp=x"):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                init.main(["--content", self.root, "--name", "x", flag])
        self.assertFalse(hasattr(init, "world_asset_files"))
        self.assertFalse(hasattr(init, "WORLD_KIND_DIRS"))

    def test_written_file_there_refused(self):
        """Every file the run would write must be new: one already there is
        named, and nothing is written."""
        out = self.make_world("torirs")
        put(self.root, "pack/torirs/32_server.pack", "0 = mine\n")
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "torirs", None)
        self.assertIn("32_server.pack", str(e.exception))
        self.assertEqual(read(out, "32_server.pack"), "0 = mine\n")
        self.assertFalse(os.path.exists(os.path.join(out, "pack_revconfig_torirs.ini")))
        self.assertFalse(os.path.exists(os.path.join(out, "7_models.pack")))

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
        out = self.make_world("w")
        init.generate(self.root, "w", None, wire="osrs242", client_revconfig=cache_ini)
        self.assertEqual(body(read(out, "server_revconfig_w.ini")),
                         ["[server]", "pack_revconfig = pack_revconfig_w.ini",
                          "wire = osrs242", "[logout]", "[login]", "check_crcs = 0"])
        # A [logout] key the server does not read stops the run.
        put(self.root, "rc/client_revconfig_osrs243.ini", "[logout]\nidle_ticks=5\n")
        self.make_world("w2")
        with self.assertRaises(init.Gap):
            init.generate(self.root, "w2", None, client_revconfig=cache_ini)

    def test_gap_name_with_space(self):
        put(self.root, "pack/osrs243/7_models.pack", "0=npc/goblin extra(1)\n")
        with self.assertRaises(init.Gap) as cm:
            init.generate(self.root, "osrs243", None)
        self.assertIn("7_models.pack:1", str(cm.exception))

    def test_gap_raw_and_named_gameval(self):
        put(self.root, "pack/osrs243/24_gamevals.pack", '1 = gameval_1 file("osrs243/gameval_1")\n')
        with self.assertRaises(init.Gap):
            init.generate(self.root, "osrs243", None)

    def test_gap_raw_gameval_without_file(self):
        put(self.root, "pack/osrs243/24_gamevals.pack", "10 = gameval_10\n")
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None)
        self.assertIn("gameval group 10 (gameval_10)", str(e.exception))

    def test_made_world_refused_unpack_revconfig_written(self):
        """The unpack's revconfig (no [dat2_pack:client]) is written whole;
        a made world's is refused (test_existing_folder_refused)."""
        init.generate(self.root, "osrs243", None)
        rc = read(self.root, "pack/osrs243/pack_revconfig_osrs243.ini")
        self.assertIn("[dat2_pack:client]", rc)
        self.assertNotIn("cachepack unpack wrote", rc)

    def test_pure_client(self):
        """--pure: the client half lists only what the base cache holds. The
        revision's own source pack files are the cache's groups: one the
        cache lacks refuses the layout."""
        put(self.root, "pack/osrs243/npc.pack", "0=hans\n1=man\n2=ours_in_all\n27400=td_melee\ntd_server\n")
        inventory = {
            2: {9: {0, 1}, 16: {0}, 18: {0}},   # npc 2 is the tree's
            7: {0: {0}},                        # model 1 is not the cache's
            12: {0: {0}, 1: {0}, 2: {0}, 3: {0}},
            24: {0: set(), 1: set(), 3: set(), 4: set(), 10: set()},
        }
        put(self.root, "pack/osrs243/varbit.pack", "0=varbit_x\n")
        groups = ((0, "gameval_obj"), (1, "gameval_npc"), (3, "gameval_varp"),
                  (4, "gameval_varbit"), (10, "gameval_10"))
        for g, n in groups:
            stated_gameval(self.root, "osrs243", n, {0: "mcannon" if g == 3 else "x"})
        # Each stated by the world: its line's file() and its member list.
        put(self.root, "pack/osrs243/24_gamevals.pack", "".join(
            '%d = %s file("osrs243/%s")\n' % (g, n, n) for g, n in groups)
            + '14 = gameval_14 file("osrs243/gameval_14")\n')
        unpack_revconfig(self.root, "osrs243", OSRS243_STATED[:2] + [
            ("%s.memberpack" % n, "../../gamevals/osrs243/%s.memberpack" % n)
            for g, n in groups])
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        self.assertIn("7_models.pack:2: group 1 is not in the base cache", str(e.exception))
        put(self.root, "pack/osrs243/7_models.pack", "0=npc/goblin\n")
        init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        out = os.path.join(self.root, "pack/osrs243")
        rc = read(out, "pack_revconfig_osrs243.ini")
        self.assertNotIn("client =", rc)
        self.assertIn("7 = 7_models.pack", rc)
        self.assertIn("9 = npc @ npc.pack", body(read(out, "2_configs.client.pack")))
        self.assertIn("9 = npc @ npc.pack", body(read(out, "2_configs.server.pack")))
        gv = body(read(out, "24_gamevals.pack"))
        self.assertNotIn("14 = gameval_14", gv)
        self.assertIn('10 = gameval_10 file("osrs243/gameval_10")', gv)  # the cache's, stated
        self.assertIn('3 = gameval_varp file("osrs243/gameval_varp")', gv)
        # (d): each stated gameval group's memberpack, by id.
        self.assertEqual([l for l in section(rc, "statements") if l.startswith("gameval_")], [
            "gameval_obj.memberpack = ../../gamevals/osrs243/gameval_obj.memberpack",
            "gameval_npc.memberpack = ../../gamevals/osrs243/gameval_npc.memberpack",
            "gameval_varp.memberpack = ../../gamevals/osrs243/gameval_varp.memberpack",
            "gameval_varbit.memberpack = ../../gamevals/osrs243/gameval_varbit.memberpack",
            "gameval_10.memberpack = ../../gamevals/osrs243/gameval_10.memberpack"])

    def test_pure_gamevals_must_match_the_tree(self):
        """A stated gameval name the tree spells otherwise (its kind stripped)
        refuses the layout, naming both spellings."""
        inventory = {2: {9: {0, 1}, 16: {0}, 18: {0}}, 7: {0: {0}, 1: {0}},
                     12: {0: {0}, 1: {0}, 2: {0}, 3: {0}}, 24: {3: {0}}}
        stated_gameval(self.root, "osrs243", "gameval_varp", {0: "mcannon_cache"})
        put(self.root, "pack/osrs243/24_gamevals.pack", '3 = gameval_varp file("osrs243/gameval_varp")\n')
        unpack_revconfig(self.root, "osrs243", OSRS243_STATED[:2] + [
            ("gameval_varp.memberpack", "../../gamevals/osrs243/gameval_varp.memberpack")])
        with self.assertRaises(init.Gap) as e:
            init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)
        self.assertIn("`mcannon_cache`, the tree `mcannon`", str(e.exception))
        put(self.root, "pack/osrs243/varp.pack", "0=varp_mcannon_cache\nbankpin\n")
        # The tree's kind-carrying name, stripped, agrees.
        init.generate(self.root, "osrs243", None, pure=True, inventory=inventory)

    def test_pure_is_the_labelled_default(self):
        self.assertTrue(init.is_labelled("osrs243"))
        self.assertFalse(init.is_labelled("osrs243_summoning"))
        with self.assertRaises(init.Gap):  # no base cache to hold the client to
            init.generate(self.root, "osrs243", None, pure=True)


class Revision(unittest.TestCase):
    """The revision mode: a cache content_assets.py filed into the shared
    folders (pack/osrs1/ holds its pack files, its config group list, meta.ini
    and the unpack's revconfig stating what else it wrote) and world.ini
    naming the server half."""

    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pack_revconfig_init_rev.")
        r = self.root
        # The tree around it: none of this is the revision's world.
        put(r, "meta.ini", "[cache]\nepoch = 2\nrevision = 243\nrev_name = osrs243\n")
        put(r, "pack/osrs243/2_configs.pack", "9=npc\n")
        put(r, "pack/osrs243/stat.pack", "0=attack_243\n")
        put(r, "pack/osrs243/npc.pack", "0=hans\n")
        put(r, "build/scripts/osrs243/scripts.pack", "0 = [proc,a]\n")
        put(r, "scripts/x/osrs243/m.spawn", "==== NPC ====\n")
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
        put(r, p + "6_musictracks.groups", "x\n")
        put(r, p + "5_maps.groups", "x\n")
        put(r, p + "2_configs.pack", '9=npc\n16=varp\n18=config_18 file("osrs1/config_18")\n32=hitsplat\n')
        put(r, p + "npc.pack", "0=npc_0\n")
        put(r, p + "varp.pack", "0=varp_0\n")
        put(r, "configs/osrs1/config_18.bin", "")
        put(r, "configs/osrs1/config_18.memberpack", "0=a\n")
        put(r, "configs/osrs1/all.npc.order", "0=a\n")
        unpack_revconfig(r, "osrs1", [
            ("5_maps.groups", "5_maps.groups"), ("6_musictracks.groups", "6_musictracks.groups"),
            ("5_maps.xteas.json", "5_maps.xteas.json"),
            ("config_18.memberpack", "../../configs/osrs1/config_18.memberpack"),
            ("all.npc.order", "../../configs/osrs1/all.npc.order")])
        put(r, p + "world.ini", "[sources]\nregisters = .\nids = engine_ids.ini\n"
                                "scripts = build/scripts/osrs1\n"
                                "[names]\nstat = pack/osrs1/stat.pack\n")
        put(r, p + "spawn.packsources", "// spawns\nscripts/t/osrs1/t.spawn\n")
        put(r, p + "engine_ids.ini", "inv = inv_93\n")
        put(r, p + "stat.pack", "0=attack\n")
        put(r, "build/scripts/osrs1/scripts.pack", "0 = [login,_]\n")

    def tearDown(self):
        shutil.rmtree(self.root)

    def gen(self, **kw):
        return init.generate_revision(self.root, "osrs1", **kw)

    def test_layout(self):
        path, stats = self.gen()
        out = os.path.join(self.root, "pack", "osrs1")
        self.assertEqual(path, os.path.join(out, "pack_revconfig_osrs1.ini"))
        rc = read(out, "pack_revconfig_osrs1.ini")
        self.assertEqual(header_lines(rc, 3), [
            "; The osrs1 pack revconfig: what each cache this world builds contains,",
            "; index by index (docs/PACK_REVCONFIG.md). Hand-kept: written once by",
            "; tools/pack_revconfig_init.py when the world was made."])
        self.assertIn("revision = 1\n", rc)
        # [sources]: content, rev, names, registers, server_keys, ids, scripts;
        # no keys (the map keys are a statement).
        self.assertEqual(section(rc, "sources"), [
            "content = ../..", "rev = osrs1", "names = revision", "registers = ../..",
            "server_keys = optional", "ids = engine_ids.ini",
            "scripts = ../../build/scripts/osrs1"])
        for gone in ("\nkeys =", "statements =", "[world]", "configs =", "\nbase =", "client =",
                     "\nspawns =", "[name_hashes]", "Generated", "egenerate"):
            self.assertNotIn(gone, rc)
        self.assertEqual(section(rc, "statements"), [
            "5_maps.groups = 5_maps.groups", "6_musictracks.groups = 6_musictracks.groups",
            "5_maps.xteas.json = 5_maps.xteas.json",
            "config_18.memberpack = ../../configs/osrs1/config_18.memberpack",
            "all.npc.order = ../../configs/osrs1/all.npc.order"])
        self.assertEqual(section(rc, "dat2_pack:client"), [
            "master_index = 255", "2 = 2_configs.client.pack", "5 = 5_maps.pack",
            "6 = 6_musictracks.pack", "15 = 15_musicpatches.pack"])
        self.assertEqual(section(rc, "dat2_pack:server"), [
            "master_index = 255", "2 = 2_configs.server.pack", "32 = 32_server.pack",
            "33 = ../../build/scripts/osrs1/scripts.pack", "34 = 34_mapspawns.pack"])
        self.assertEqual(body(read(out, "2_configs.client.pack")), [
            "9 = npc @ npc.pack", "16 = varp @ varp.pack", '18 = config_18 file("osrs1/config_18")'])
        self.assertEqual(stats["absent"], ["hitsplat"])
        # The unpack's list is the world's index-2 source, left as it is.
        self.assertEqual(read(out, "2_configs.pack"),
                         '9=npc\n16=varp\n18=config_18 file("osrs1/config_18")\n32=hitsplat\n')
        for f in ("2_configs.client.pack", "2_configs.server.pack", "32_server.pack", "34_mapspawns.pack"):
            self.assertTrue(read(out, f).startswith(init.pack_header("osrs1")), f)
        # The index pack files are content_assets.py's, left as they are.
        self.assertEqual(read(out, "5_maps.pack"),
                         '// files: maps/\n0=m50_50 file("osrs1/m50_50")\n')
        self.assertEqual(body(read(out, "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = names", "4 = inputs",
            "5 = scripts", "6 = engine_ids", "7 = stat @ stat.pack"])

    def test_nothing_unnamed(self):
        # Without world.ini (and without a spawn list) the world packs no
        # scripts, tables, spawns or ids, whatever the tree holds.
        os.remove(os.path.join(self.root, "pack/osrs1/world.ini"))
        os.remove(os.path.join(self.root, "pack/osrs1/spawn.packsources"))
        path, stats = self.gen()
        rc = read(os.path.dirname(path), "pack_revconfig_osrs1.ini")
        for line in ("\nids =", "\nspawns =", "\nscripts =", "34 =", "33 =", "registers"):
            self.assertNotIn(line, rc)
        self.assertEqual(body(read(os.path.dirname(path), "32_server.pack")), [
            "0 = stamp", "1 = client_ids", "2 = fields", "3 = names", "4 = inputs"])

    def test_spawn_folders_refused(self):
        # The retired forms: a world.ini [spawns] section, a folder line.
        with open(os.path.join(self.root, "pack/osrs1/world.ini"), "a") as f:
            f.write("[spawns]\nscripts/t/osrs1\n")
        with self.assertRaises(init.Gap) as caught:
            self.gen()
        self.assertIn("[spawns] names spawn folders", str(caught.exception))
        self.assertIn("write one list line per file", str(caught.exception))
        put(self.root, "pack/osrs1/world.ini", "[sources]\nregisters = .\n")
        put(self.root, "pack/osrs1/spawn.packsources", "scripts/t/osrs1/\n")
        with self.assertRaises(init.Gap) as caught:
            self.gen()
        self.assertIn('spawn.packsources:1: "scripts/t/osrs1/" names a folder',
                      str(caught.exception).replace(os.sep, "/"))

    def test_configs_roots_refused(self):
        # The retired form: world.ini [sources] configs (the lists name the files).
        put(self.root, "pack/osrs1/world.ini", "[sources]\nregisters = .\n"
                                               "configs = scripts/t/osrs1\n")
        with self.assertRaises(init.Gap) as caught:
            self.gen()
        self.assertIn("[sources] configs is gone", str(caught.exception))

    def test_needs_the_unpack_statements(self):
        """Without the unpack's revconfig nothing says where its member lists
        and orders are: refused, nothing written."""
        os.remove(os.path.join(self.root, "pack/osrs1/pack_revconfig_osrs1.ini"))
        with self.assertRaises(init.Gap) as e:
            self.gen()
        self.assertIn("cachepack unpack states there what it wrote", str(e.exception))
        self.assertFalse(os.path.exists(os.path.join(self.root, "pack/osrs1/2_configs.client.pack")))

    def test_raw_config_needs_its_bytes(self):
        os.remove(os.path.join(self.root, "configs/osrs1/config_18.bin"))
        with self.assertRaises(init.Gap) as e:
            self.gen()
        self.assertIn("configs/osrs1/config_18.bin", str(e.exception))

    def test_tree_output_unchanged_by_revision(self):
        path, stats = init.generate(self.root, "osrs243", "/caches/cache.osrs243")
        rc = read(os.path.dirname(path), "pack_revconfig_osrs243.ini")
        self.assertNotIn("osrs1", rc)

    def test_existing_refused(self):
        """Written once: a revision whose folder has its revconfig is refused,
        and nothing of it is touched."""
        path, _ = self.gen()
        out = os.path.dirname(path)
        with open(os.path.join(out, "2_configs.client.pack"), "a") as fh:
            fh.write("99 = by_hand\n")
        before = {f: read(out, f) for f in os.listdir(out)}
        with self.assertRaises(SystemExit):
            self.gen()
        self.assertEqual({f: read(out, f) for f in os.listdir(out)}, before)
        for gone in ("force", "check"):
            with self.assertRaises(TypeError):
                self.gen(**{gone: True})


if __name__ == "__main__":
    unittest.main()
