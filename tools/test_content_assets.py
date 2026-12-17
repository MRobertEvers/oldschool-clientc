#!/usr/bin/env python3
"""tools/content_assets.py against a stand-in cachepack. Hermetic.

    python3 tools/test_content_assets.py
"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "content_assets.py")
sys.path.insert(0, HERE)
import content_layout  # noqa: E402

# Where osrs1's config records go: its dump, named by no list.
OSRS1_NPC_NAMES = content_layout.unpack_dir("osrs1") + "/all.npc"

# A dat2 cache, small: `groups` is {index: {group: (payload, file ids)}}.
# Containers are stored uncompressed (or as `encrypt` asks), the reference
# tables protocol 6, unnamed unless `names` ({index: {group: identifier}})
# names an index (3rd/rscache/src/reference_table.c).
def write_cache(path, groups, encrypt=None, names=None):
    os.makedirs(path)
    sectors = [b"\0" * 520]
    idx = {}

    def store(index, group, data):
        first = len(sectors)
        chunks = [data[i:i + 512] for i in range(0, len(data), 512)] or [b""]
        for part, chunk in enumerate(chunks):
            nxt = len(sectors) + 1 if part + 1 < len(chunks) else 0
            head = (group.to_bytes(2, "big") + part.to_bytes(2, "big") + nxt.to_bytes(3, "big")
                    + bytes([index]))
            sectors.append((head + chunk).ljust(520, b"\0"))
        table = idx.setdefault(index, bytearray())
        table.extend(b"\0" * max(0, (group + 1) * 6 - len(table)))
        table[group * 6:group * 6 + 6] = len(data).to_bytes(3, "big") + first.to_bytes(3, "big")

    def container(payload):
        return b"\0" + len(payload).to_bytes(4, "big") + payload

    for index, table in sorted(groups.items()):
        ids = sorted(table)
        named = (names or {}).get(index)
        ref = bytearray([6]) + (1).to_bytes(4, "big") + bytes([1 if named else 0]) \
            + len(ids).to_bytes(2, "big")
        last = 0
        for g in ids:
            ref += (g - last).to_bytes(2, "big")
            last = g
        if named:
            for g in ids:
                ref += (named.get(g, 0) & 0xFFFFFFFF).to_bytes(4, "big")
        ref += b"\0\0\0\0" * len(ids) * 2                     # crcs, versions
        for g in ids:
            ref += len(table[g][1]).to_bytes(2, "big")
        for g in ids:
            last = 0
            for f in table[g][1]:
                ref += (f - last).to_bytes(2, "big")
                last = f
        store(255, index, container(bytes(ref)))
        for g in ids:
            data = container(table[g][0])
            if encrypt and (index, g) in encrypt:
                data = encrypt[(index, g)](data)
            store(index, g, data)
    with open(os.path.join(path, "main_file_cache.dat2"), "wb") as f:
        f.write(b"".join(sectors))
    for index, table in idx.items():
        with open(os.path.join(path, "main_file_cache.idx%d" % index), "wb") as f:
            f.write(bytes(table))


def xtea_encrypt(raw, key):
    """The inverse of content_assets._xtea_decrypt."""
    key = [k & 0xFFFFFFFF for k in key]
    out = bytearray(raw)
    mask, delta = 0xFFFFFFFF, 0x9E3779B9
    for o in range(5, 5 + (len(raw) - 5) // 8 * 8, 8):
        v0 = int.from_bytes(raw[o:o + 4], "big")
        v1 = int.from_bytes(raw[o + 4:o + 8], "big")
        total = 0
        for _ in range(32):
            v0 = (v0 + ((((v1 << 4) ^ (v1 >> 5)) + v1) ^ (total + key[total & 3]))) & mask
            total = (total + delta) & mask
            v1 = (v1 + ((((v0 << 4) ^ (v0 >> 5)) + v0) ^ (total + key[(total >> 11) & 3]))) & mask
        out[o:o + 4] = v0.to_bytes(4, "big")
        out[o + 4:o + 8] = v1.to_bytes(4, "big")
    return bytes(out)


# Two revisions' caches (docs/PACK_REVCONFIG.md, "First seen"). The key is
# the VALUE, the files the unpack (FAKE_CACHEPACK) writes for a group, with
# the group's file ids; the cache's bytes are not it.
#   sprites (8): osrs1 has 0 "red", 1 "blue" and 2 "red" (a duplicate: one
#     file, sprite_0, two lines). osrs243 has 0 "red" (other bytes in the
#     cache, the same unpacked file: osrs1's), 2 "red" (osrs1's 2, which is
#     osrs1's file sprite_0), 5 and 6 "green" (new; the same value twice in
#     one revision: one file, flower_0), 7, whose "blue" sits beside a
#     pack.meta osrs1's 1 has
#     not (the same member file is not the same group), and 8, osrs1's 1 at
#     another id: its pack.meta differs only in the `//` note naming the id.
#   synth (4): osrs1 has 0 "boom"; osrs243 has 3 "boom" (osrs1's value at
#     another id) and 4 "boom" with other file ids (not the same group).
#   maps (5): osrs1's 0 is encrypted; osrs243's 0 unpacks to the same file.
#   scripts (12): 25 decompiles to the same text in both (243 stores it in
#     other bytes); the tree may curate it (CURATED_25). osrs1's 26 calls 25
#     by its unpack name.
KEY = [1, 2, 3, 4]
REVISION_GROUPS = {
    "osrs1": {8: {0: (b"red", (0,)), 1: (b"blue", (0,)), 2: (b"red", (0,))},
              4: {0: (b"boom", (0, 1))},
              5: {0: (b"terrain-and-locs", (0,))},
              12: {25: (b"cs-25", (0,)), 26: (b"cs-26", (0,))}},
    "osrs243": {8: {0: (b"red, stored anew", (0,)), 2: (b"red", (0,)), 5: (b"green", (0,)),
                    6: (b"green", (0,)), 7: (b"blue", (0,)), 8: (b"blue", (0,))},
                4: {3: (b"boom", (0, 1)), 4: (b"boom", (0, 2))},
                5: {0: (b"terrain-and-locs", (0,))},
                12: {25: (b"cs-25, newer trailer", (0,))}},
}

UNPACKED_25 = "// 25\n[clientscript,script25](int $int0)\n~script26($int0);\n"
CURATED_25 = ("// 25\n[clientscript,closebutton](int $parent_int0)\n"
              "~closebutton_action($parent_int0);\n")

# Writes what `cachepack unpack --rev <rev> --assets` would: each group's files
# under the name the cache gives it, the same bytes every run; the world it
# writes, pack/<rev>/, its index lists naming each raw group's bytes
# (`file("...")`) and its revconfig stating what else it wrote.
FAKE_CACHEPACK = """#!/bin/sh
while [ $# -gt 0 ]; do
  case "$1" in --src) shift; SRC="$1";; --rev) shift; REV="$1";; esac
  shift
done
P="$SRC/pack/$REV"
mkdir -p "$SRC/configs/$REV" "$P" "$SRC/sprites" "$SRC/synth" "$SRC/maps" "$SRC/scripts/_unpack/$REV" \\
  "$SRC/clientscripts"
printf '// 25\\n[clientscript,script25](int $int0)\\n~script26($int0);\\n' > "$SRC/clientscripts/script_25.cs2"
printf '25=script_25\\n' > "$P/12_clientscripts.pack"
printf '[cache]\\nrevision = 1\\n' > "$SRC/meta.ini"
printf '[npc_0]\\nname=npc\\n\\n' > "$SRC/scripts/_unpack/$REV/all.npc"
printf '0=npc_0\\n' > "$P/npc.pack"
printf '// order\\n' > "$SRC/configs/$REV/all.npc.order"
printf 'raw' > "$SRC/configs/$REV/config_2.bin"
printf '0=record_0\\n1=record_1\\n' > "$SRC/configs/$REV/config_2.memberpack"
printf '2=config_2 file("%s/config_2")\\n9=npc\\n' "$REV" > "$P/2_configs.pack"
printf '// npc\\nscripts/_unpack/%s/all.npc\\n' "$REV" > "$P/npc.packsources"
printf '; The %s tree cachepack unpack wrote.\\n[sources]\\ncontent = ../..\\nrev = %s\\n\\n[statements]\\n8_sprites.groups = 8_sprites.groups\\nconfig_2.memberpack = ../../configs/%s/config_2.memberpack\\nall.npc.order = ../../configs/%s/all.npc.order\\n' "$REV" "$REV" "$REV" "$REV" > "$P/pack_revconfig_$REV.ini"
printf 'protocol=6\\n' > "$P/8_sprites.groups"
printf 'm' > "$SRC/maps/m50_50.map"
printf '0=m50_50\\n' > "$P/5_maps.pack"
if [ "$REV" = osrs1 ]; then
  printf '// 26\\n[clientscript,script26]()\\n~script_25(1);\\n' > "$SRC/clientscripts/script_26.cs2"
  printf '26=script_26\\n' >> "$P/12_clientscripts.pack"
  mkdir -p "$SRC/sprites/sprite_0" && printf 'red' > "$SRC/sprites/sprite_0/0.bmp"
  mkdir -p "$SRC/sprites/sprite_1" && printf 'blue' > "$SRC/sprites/sprite_1/0.bmp"
  printf '// Sprite pack 1\\ncount=1\\n' > "$SRC/sprites/sprite_1/pack.meta"
  mkdir -p "$SRC/sprites/sprite_2" && printf 'red' > "$SRC/sprites/sprite_2/0.bmp"
  printf 'boom' > "$SRC/synth/synth_0.synth"
  printf '0=sprite_0\\n1=sprite_1\\n2=sprite_2\\n' > "$P/8_sprites.pack"
  printf '0=synth_0\\n' > "$P/4_soundeffects.pack"
  printf '[{"archive": 5, "group": 0, "key": [1, 2, 3, 4]}]\\n' > "$P/5_maps.xteas.json"
else
  mkdir -p "$SRC/sprites/red_icon" "$SRC/sprites/red_icon_2" "$SRC/sprites/flower_0" \\
    "$SRC/sprites/flower_1" "$SRC/sprites/blue_7"
  printf 'red' > "$SRC/sprites/red_icon/0.bmp"
  printf 'red' > "$SRC/sprites/red_icon_2/0.bmp"
  printf 'blue' > "$SRC/sprites/blue_7/0.bmp"
  printf 'count=2\\n' > "$SRC/sprites/blue_7/pack.meta"
  mkdir -p "$SRC/sprites/blue_8" && printf 'blue' > "$SRC/sprites/blue_8/0.bmp"
  printf '// Sprite pack 8\\ncount=1\\n' > "$SRC/sprites/blue_8/pack.meta"
  printf 'green' > "$SRC/sprites/flower_0/0.bmp"
  printf 'green' > "$SRC/sprites/flower_1/0.bmp"
  printf 'boom' > "$SRC/synth/thunder.synth"
  printf 'boom' > "$SRC/synth/thunder_2.synth"
  printf '0=red_icon\\n2=red_icon_2\\n5=flower_0\\n6=flower_1\\n7=blue_7\\n8=blue_8\\n' > "$P/8_sprites.pack"
  printf '3=thunder\\n4=thunder_2\\n' > "$P/4_soundeffects.pack"
fi
mkdir -p "$SRC/gamevals/$REV"
printf 'gv' > "$SRC/gamevals/$REV/gameval_10.bin"
printf '0=record_0\\n' > "$SRC/gamevals/$REV/gameval_10.memberpack"
printf '10 = gameval_10 file("%s/gameval_10")\\n' "$REV" > "$P/24_gamevals.pack"
printf 'gameval_10.memberpack = ../../gamevals/%s/gameval_10.memberpack\\n' "$REV" >> "$P/pack_revconfig_$REV.ini"
"""


class ContentAssets(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="content_assets.")
        self.caches = {}
        for rev, groups in REVISION_GROUPS.items():
            self.caches[rev] = os.path.join(self.root, "cache." + rev)
            encrypt = {(5, 0): lambda d: xtea_encrypt(d, KEY)} if rev == "osrs1" else None
            write_cache(self.caches[rev], groups, encrypt)
        self.content = os.path.join(self.root, "content")
        os.makedirs(self.content)
        # The tree's own revision (pack/osrs243/, tools/name_ids.py tree_pack).
        with open(os.path.join(self.content, "meta.ini"), "w") as f:
            f.write("[cache]\nrev_name = osrs243\n")
        # Left at the top by an old unpack: never the pool, never named.
        os.makedirs(os.path.join(self.content, "sprites", "side_icon"))
        with open(os.path.join(self.content, "sprites", "side_icon", "0.bmp"), "w") as f:
            f.write("red")
        self.cachepack = os.path.join(self.root, "cachepack")
        with open(self.cachepack, "w") as f:
            f.write(FAKE_CACHEPACK)
        os.chmod(self.cachepack, 0o755)

    def tearDown(self):
        shutil.rmtree(self.root)

    def run_tool(self, rev="osrs1", *extra):
        return subprocess.run(
            [sys.executable, TOOL, "--rev", rev, "--cache", self.caches[rev], "--content",
             self.content, "--cachepack", self.cachepack,
             "--earlier-cache", "osrs1=" + self.caches["osrs1"]] + list(extra),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def read(self, rel):
        with open(os.path.join(self.content, rel)) as f:
            return f.read()

    def snapshot(self):
        out = {}
        for d, _, files in os.walk(self.content):
            for name in files:
                with open(os.path.join(d, name), "rb") as f:
                    out[os.path.join(d, name)] = f.read()
        return out

    def exists(self, rel):
        return os.path.exists(os.path.join(self.content, rel))

    def test_first_revision(self):
        first = self.run_tool()
        self.assertEqual(first.returncode, 0, first.stdout)
        # Nothing earlier: every group is the revision's own, under its name;
        # the top-level copy with the same bytes is not looked at.
        self.assertEqual(self.read("pack/osrs1/8_sprites.pack"),
                         '// files: sprites/\n0=sprite_0 file("osrs1/sprite_0")\n'
                         '1=sprite_1 file("osrs1/sprite_1")\n2=sprite_2 file("osrs1/sprite_0")\n')
        # Two groups of one revision with one value: one file, two lines.
        self.assertFalse(self.exists("sprites/osrs1/sprite_2"))
        self.assertEqual(self.read("sprites/osrs1/sprite_0/0.bmp"), "red")
        self.assertEqual(self.read("pack/osrs1/5_maps.pack"),
                         '// files: maps/\n0=m50_50 file("osrs1/m50_50")\n')
        for rel in (OSRS1_NPC_NAMES, "configs/osrs1/all.npc.order", "configs/osrs1/config_2.bin",
                    "configs/osrs1/config_2.memberpack", "gamevals/osrs1/gameval_10.bin",
                    "gamevals/osrs1/gameval_10.memberpack", "pack/osrs1/24_gamevals.pack",
                    "maps/osrs1/m50_50.map", "pack/osrs1/5_maps.xteas.json", "pack/osrs1/meta.ini",
                    "pack/osrs1/8_sprites.groups", "pack/osrs1/assets.manifest"):
            self.assertTrue(self.exists(rel), rel)
        # Only the files the unpack's world states, where it wrote them: no
        # group list under the revision's name.
        self.assertFalse(self.exists("configs/osrs1/groups.pack"))
        # The world's own files, the unpack's until the world is made: its
        # config group list (each raw line naming its bytes), its revconfig's
        # statements, its lists. In no manifest.
        self.assertEqual(self.read("pack/osrs1/2_configs.pack"),
                         '2=config_2 file("osrs1/config_2")\n9=npc\n')
        self.assertIn("config_2.memberpack = ../../configs/osrs1/config_2.memberpack",
                      self.read("pack/osrs1/pack_revconfig_osrs1.ini"))
        self.assertTrue(self.exists("pack/osrs1/npc.packsources"))
        manifest = self.read("pack/osrs1/assets.manifest")
        for rel in ("pack/osrs1/2_configs.pack", "pack/osrs1/pack_revconfig_osrs1.ini",
                    "pack/osrs1/npc.packsources"):
            self.assertNotIn("  " + rel + "\n", manifest)
        self.assertIn("  configs/osrs1/config_2.memberpack\n", manifest)
        # No folder is marked: a world's revision is its inis'.
        marked = [d for d, _, files in os.walk(self.content) if ".revision" in files]
        self.assertEqual(marked, [])

    def test_dedupe_against_the_earlier_revision(self):
        self.assertEqual(self.run_tool().returncode, 0)
        new = self.run_tool("osrs243")
        self.assertEqual(new.returncode, 0, new.stdout)
        # A value osrs1's unpack has is osrs1's file, named in place, whatever
        # bytes 243's cache stores it as: its own id's file first, else the
        # lowest id with that value; a value new in 243 is written once per
        # group to <kind>/osrs243/; the same files with other file ids, or a
        # shared member file beside one osrs1 has not, are another group.
        self.assertEqual(self.read("pack/osrs243/8_sprites.pack"),
                         '0=red_icon file("osrs1/sprite_0")\n2=red_icon_2 file("osrs1/sprite_0")\n'
                         '5=flower_0 file("osrs243/flower_0")\n'
                         '6=flower_1 file("osrs243/flower_0")\n7=blue_7 file("osrs243/blue_7")\n'
                         '8=blue_8 file("osrs1/sprite_1")\n')
        self.assertFalse(self.exists("sprites/osrs243/flower_1"))
        self.assertEqual(self.read("pack/osrs243/4_soundeffects.pack"),
                         '3=thunder file("osrs1/synth_0")\n4=thunder_2 file("osrs243/thunder_2")\n')
        # The encrypted square is known by its unpacked file, as any group.
        self.assertEqual(self.read("pack/osrs243/5_maps.pack"), '0=m50_50 file("osrs1/m50_50")\n')
        self.assertFalse(self.exists("sprites/osrs243/red_icon"))
        self.assertFalse(self.exists("maps/osrs243"))
        self.assertEqual(self.read("sprites/osrs243/flower_0/0.bmp"), "green")
        self.assertEqual(self.read("pack/osrs243/12_clientscripts.pack"),
                         '25=script_25 file("osrs1/script_25")\n')
        # The tree's own revision: no dump, no configs, no manifest,
        # and nothing written at the top of <kind>/.
        for rel in (content_layout.unpack_dir("osrs243"), "configs/osrs243", "pack/osrs243/assets.manifest",
                    "pack/osrs243/meta.ini", "sprites/flower_0", "synth/thunder_2.synth",
                    "gamevals/osrs243", "pack/osrs243/24_gamevals.pack", "pack/osrs243/2_configs.pack",
                    "pack/osrs243/pack_revconfig_osrs243.ini", "pack/osrs243/npc.packsources"):
            self.assertFalse(self.exists(rel), rel)

    def test_made_world_keeps_its_own_files(self):
        """Once the generator has made the world, its own files are hand-kept:
        a re-unpack writes none of them, and stops when the world's revconfig
        does not state a file the unpack states."""
        self.assertEqual(self.run_tool().returncode, 0)
        made = ("; made\n[sources]\nrev = osrs1\n[statements]\n8_sprites.groups = 8_sprites.groups\n"
                "config_2.memberpack = ../../configs/osrs1/config_2.memberpack\n"
                "all.npc.order = ../../configs/osrs1/all.npc.order\n"
                "gameval_10.memberpack = ../../gamevals/osrs1/gameval_10.memberpack\n"
                "[dat2_pack:client]\n2 = 2_configs.client.pack\n")
        own = {"pack/osrs1/pack_revconfig_osrs1.ini": made,
               "pack/osrs1/2_configs.pack": "2 = config_2 file(\"osrs1/config_2\") // mine\n",
               "pack/osrs1/npc.packsources": "// mine\n",
               # Its id table (each world's own) and its records' stated orders.
               "pack/osrs1/npc.pack": "0=hans\n",
               "configs/osrs1/all.npc.order": "// mine\n0=2 1\n"}
        for rel, text in own.items():
            with open(os.path.join(self.content, rel), "w") as f:
                f.write(text)
        again = self.run_tool()
        self.assertEqual(again.returncode, 0, again.stdout)
        for rel, text in own.items():
            self.assertEqual(self.read(rel), text)
        # A statement moved elsewhere: not the file this files.
        with open(os.path.join(self.content, "pack/osrs1/pack_revconfig_osrs1.ini"), "w") as f:
            f.write(made.replace("../../configs/osrs1/all.npc.order", "../../orders/npc.order"))
        refused = self.run_tool()
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("does not state 1 file(s) the unpack states, first: "
                      "all.npc.order = ../../configs/osrs1/all.npc.order", refused.stdout)

    def test_earlier_files_are_its_unpack(self):
        self.assertEqual(self.run_tool().returncode, 0)
        with open(os.path.join(self.content, "sprites/osrs1/sprite_0/0.bmp"), "w") as f:
            f.write("edited")
        refused = self.run_tool("osrs243")
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("sprites/osrs1/sprite_0/0.bmp is not what osrs1's unpack wrote", refused.stdout)

    def test_earlier_without_manifest_is_unpacked(self):
        # An earlier revision with no manifest (one that was the tree's own)
        # is compared by a fresh unpack named by its pack folder, not by its
        # files' curated text.
        self.assertEqual(self.run_tool().returncode, 0)
        os.remove(os.path.join(self.content, "pack/osrs1/assets.manifest"))
        with open(os.path.join(self.content, "sprites/osrs1/sprite_0/0.bmp"), "w") as f:
            f.write("curated")
        new = self.run_tool("osrs243")
        self.assertEqual(new.returncode, 0, new.stdout)
        self.assertTrue(self.read("pack/osrs243/8_sprites.pack").startswith(
            '0=red_icon file("osrs1/sprite_0")\n'))
        self.assertEqual([n for n in os.listdir(self.root) if ".earlier." in n], [])

    def test_reunpack_reproduces(self):
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(self.run_tool("osrs243").returncode, 0)
        names = os.path.join(self.root, "names243")
        shutil.copytree(os.path.join(self.content, "pack", "osrs243"), names)
        before = self.snapshot()
        again = self.run_tool("osrs243", "--names", names)
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertEqual(before, self.snapshot())

    def curate_243_script(self, text=CURATED_25):
        """243's tree as a refile left it before the rule kept curated text:
        its own copy of script 25, de-obfuscated, named by its own line."""
        os.makedirs(os.path.join(self.content, "clientscripts/osrs243"), exist_ok=True)
        with open(os.path.join(self.content, "clientscripts/osrs243/closebutton.cs2"), "w") as f:
            f.write(text)
        names = os.path.join(self.root, "names243")
        shutil.rmtree(names, ignore_errors=True)
        shutil.copytree(os.path.join(self.content, "pack", "osrs243"), names)
        with open(os.path.join(names, "12_clientscripts.pack"), "w") as f:
            f.write('25=closebutton file("osrs243/closebutton")\n')
        return names

    def test_shared_file_keeps_curated_text(self):
        # An earlier file and a later revision's curated file with the same
        # value: the shared file keeps the curated text, the later line names
        # it, its own copy goes, and what each revision packs is unchanged:
        # osrs1's manifest still holds its unpack, the value both lines name.
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(self.run_tool("osrs243").returncode, 0)
        manifest = self.read("pack/osrs1/assets.manifest")
        osrs1_lines = self.read("pack/osrs1/12_clientscripts.pack")
        names = self.curate_243_script()
        run = self.run_tool("osrs243", "--names", names)
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertIn("its curated text goes to clientscripts/osrs1/script_25", run.stdout)
        self.assertEqual(self.read("clientscripts/osrs1/script_25.cs2"), CURATED_25)
        self.assertFalse(self.exists("clientscripts/osrs243/closebutton.cs2"))
        self.assertEqual(self.read("pack/osrs243/12_clientscripts.pack"),
                         '25=closebutton file("osrs1/script_25")\n')
        self.assertEqual(self.read("pack/osrs1/12_clientscripts.pack"), osrs1_lines)
        self.assertEqual(self.read("pack/osrs1/assets.manifest"), manifest)
        import hashlib
        self.assertIn("%s  clientscripts/osrs1/script_25.cs2" % hashlib.sha256(
            CURATED_25.encode()).hexdigest(), self.read("pack/osrs1/assets.curated"))
        # Reproduced: osrs1 checks and re-unpacks to the same tree (its
        # curated text kept), and so does 243 against it.
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)
        before = self.snapshot()
        again = self.run_tool("osrs1", "--stems", os.path.join(self.content, "pack", "osrs1"))
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertIn("unchanged", again.stdout)
        shutil.rmtree(names)
        shutil.copytree(os.path.join(self.content, "pack", "osrs243"), names)
        again = self.run_tool("osrs243", "--names", names)
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertIn("unchanged", again.stdout)
        self.assertEqual(before, self.snapshot())
        # A hand edit that is not recorded still stops the run.
        with open(os.path.join(self.content, "clientscripts/osrs1/script_25.cs2"), "a") as f:
            f.write("// more\n")
        self.assertNotEqual(self.run_tool("osrs243", "--names", names).returncode, 0)

    def test_curated_both_sides_differently_kept_apart(self):
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(self.run_tool("osrs243").returncode, 0)
        with open(os.path.join(self.content, "clientscripts/osrs1/script_25.cs2"), "w") as f:
            f.write(UNPACKED_25.replace("$int0", "$button_int0"))
        refused = self.run_tool()
        self.assertNotEqual(refused.returncode, 0)
        recorded = self.run_tool("osrs1", "--curate")
        self.assertEqual(recorded.returncode, 0, recorded.stdout)
        self.assertIn("button_int0", self.read("clientscripts/osrs1/script_25.cs2"))
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)
        names = self.curate_243_script()
        run = self.run_tool("osrs243", "--names", names)
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertIn("kept apart", run.stdout)
        self.assertEqual(self.read("clientscripts/osrs243/closebutton.cs2"), CURATED_25)
        self.assertIn("button_int0", self.read("clientscripts/osrs1/script_25.cs2"))
        self.assertEqual(self.read("pack/osrs243/12_clientscripts.pack"),
                         '25=closebutton file("osrs243/closebutton")\n')

    def test_duplicate_within_a_revision_keeps_curated_text(self):
        # 243's 5 and 6 are one value; the tree kept them as two files and
        # curated the second. One file, the first's, with the curated text.
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(self.run_tool("osrs243").returncode, 0)
        names = os.path.join(self.root, "names243")
        shutil.copytree(os.path.join(self.content, "pack", "osrs243"), names)
        with open(os.path.join(names, "8_sprites.pack")) as f:
            lines = f.read().replace('6=flower_1 file("osrs243/flower_0")',
                                     '6=flower_1 file("osrs243/flower_1")')
        with open(os.path.join(names, "8_sprites.pack"), "w") as f:
            f.write(lines)
        os.makedirs(os.path.join(self.content, "sprites/osrs243/flower_1"))
        with open(os.path.join(self.content, "sprites/osrs243/flower_1/0.bmp"), "w") as f:
            f.write("green, retouched")
        run = self.run_tool("osrs243", "--names", names)
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertIn('6=flower_1 file("osrs243/flower_0")', self.read("pack/osrs243/8_sprites.pack"))
        self.assertEqual(self.read("sprites/osrs243/flower_0/0.bmp"), "green, retouched")
        self.assertFalse(self.exists("sprites/osrs243/flower_1"))

    def test_tree_text_is_kept(self):
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(self.run_tool("osrs243").returncode, 0)
        with open(os.path.join(self.content, "synth/osrs243/thunder_2.synth"), "w") as f:
            f.write("authored")
        again = self.run_tool("osrs243")
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertIn("were kept", again.stdout)
        self.assertEqual(self.read("synth/osrs243/thunder_2.synth"), "authored")

    def test_newer_cache_of_the_same_revision(self):
        self.assertEqual(self.run_tool().returncode, 0)
        self.assertEqual(self.run_tool("osrs243").returncode, 0)
        for rel in ("synth/osrs243/thunder_2.synth", "sprites/osrs243/flower_0/0.bmp"):
            with open(os.path.join(self.content, rel), "w") as f:
                f.write("authored")
        # The week's cache: group 4 of synth changed, nothing else did.
        groups = {i: dict(t) for i, t in REVISION_GROUPS["osrs243"].items()}
        groups[4][4] = (b"boom, louder", (0, 2))
        newer = os.path.join(self.root, "cache.osrs243.newer")
        write_cache(newer, groups)
        run = subprocess.run(
            [sys.executable, TOOL, "--rev", "osrs243", "--cache", newer, "--content", self.content,
             "--cachepack", self.cachepack, "--earlier-cache", "osrs1=" + self.caches["osrs1"],
             "--changed-from", self.caches["osrs243"]],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual(self.read("synth/osrs243/thunder_2.synth"), "boom")      # changed: the cache's
        self.assertEqual(self.read("sprites/osrs243/flower_0/0.bmp"), "authored")  # unchanged: the tree's

    def test_needs_the_earlier_cache(self):
        missing = subprocess.run(
            [sys.executable, TOOL, "--rev", "osrs243", "--cache", self.caches["osrs243"],
             "--content", self.content, "--cachepack", self.cachepack,
             "--earlier-cache", "osrs1=" + os.path.join(self.root, "nowhere")],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertNotEqual(missing.returncode, 0)
        self.assertIn("no cache for osrs1", missing.stdout)

    def test_second_run_changes_nothing(self):
        self.assertEqual(self.run_tool().returncode, 0)
        old = 1_000_000_000
        for d, _, files in os.walk(self.content):
            for name in files:
                os.utime(os.path.join(d, name), (old, old))
        again = self.run_tool()
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertIn("unchanged", again.stdout)
        for d, _, files in os.walk(self.content):
            for name in files:
                self.assertEqual(os.stat(os.path.join(d, name)).st_mtime, old, name)
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)

    def test_refuses_edited(self):
        self.assertEqual(self.run_tool().returncode, 0)
        member = "configs/osrs1/config_2.memberpack"
        with open(os.path.join(self.content, member), "a") as f:
            f.write("2=edited\n")
        refused = self.run_tool()
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("edited   " + member, refused.stdout)
        self.assertNotEqual(self.run_tool("osrs1", "--check").returncode, 0)
        forced = self.run_tool("osrs1", "--force")
        self.assertEqual(forced.returncode, 0, forced.stdout)
        self.assertEqual(self.read(member), "0=record_0\n1=record_1\n")

    def test_unrecorded_files(self):
        """The dump (never committed) and the world's own files (its id tables,
        its stated orders) are written but in no manifest: a clean clone has
        no dump, and --check passes there. An older manifest that listed them
        is not read: the run neither refuses an edit of one nor removes it."""
        self.assertEqual(self.run_tool().returncode, 0)
        manifest = self.read("pack/osrs1/assets.manifest")
        for rel in (OSRS1_NPC_NAMES, "pack/osrs1/npc.pack", "configs/osrs1/all.npc.order"):
            self.assertTrue(self.exists(rel), rel)
            self.assertNotIn("  " + rel + "\n", manifest)
        shutil.rmtree(os.path.join(self.content, content_layout.unpack_dir("osrs1")))
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)
        import hashlib
        with open(os.path.join(self.content, "pack/osrs1/assets.manifest"), "a") as f:
            f.write("%s  %s\n" % (hashlib.sha256(b"old dump").hexdigest(), OSRS1_NPC_NAMES))
        again = self.run_tool()
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertEqual(self.read(OSRS1_NPC_NAMES), "[npc_0]\nname=npc\n\n")
        self.assertEqual(self.read("pack/osrs1/assets.manifest"), manifest)

    def test_clientscripts_take_the_tree_names(self):
        """A clientscript whose cache name hash the tree's line for the same id
        carries takes the tree's name, and the revision's clientscripts that
        call it by its unpack name call it by that name (the asset kind is
        clientscripts/, not scripts/)."""
        shutil.rmtree(self.caches["osrs1"])
        write_cache(self.caches["osrs1"], REVISION_GROUPS["osrs1"],
                    {(5, 0): lambda d: xtea_encrypt(d, KEY)},
                    {12: {25: ca_djb2("[clientscript,closebutton]")}})
        os.makedirs(os.path.join(self.content, "pack/osrs243"))
        with open(os.path.join(self.content, "pack/osrs243/12_clientscripts.pack"), "w") as f:
            f.write('25=closebutton hashname("[clientscript,closebutton]")\n')
        run = self.run_tool()
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual(self.read("pack/osrs1/12_clientscripts.pack"),
                         '// files: clientscripts/\n'
                         '25=closebutton hashname("[clientscript,closebutton]") '
                         'file("osrs1/script_25")\n26=script_26 file("osrs1/script_26")\n')
        self.assertIn("~closebutton(1);", self.read("clientscripts/osrs1/script_26.cs2"))
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)

    def test_reunpack_of_a_revision_of_its_own_reproduces(self):
        """A revision of its own re-unpacks to its committed tree with no seed,
        with --names of its pack folder (--force too) and with --stems: its
        lines' names are derived from its unpack and never fed back into it,
        and with no seed its pack folder keeps where each group is filed."""
        shutil.rmtree(self.caches["osrs1"])
        write_cache(self.caches["osrs1"], REVISION_GROUPS["osrs1"],
                    {(5, 0): lambda d: xtea_encrypt(d, KEY)},
                    {12: {25: ca_djb2("[clientscript,closebutton]")}})
        os.makedirs(os.path.join(self.content, "pack/osrs243"))
        with open(os.path.join(self.content, "pack/osrs243/12_clientscripts.pack"), "w") as f:
            f.write('25=closebutton hashname("[clientscript,closebutton]")\n')
        self.assertEqual(self.run_tool().returncode, 0)
        # An older run filed sprite 1 under another stem; the tree keeps it.
        os.rename(os.path.join(self.content, "sprites/osrs1/sprite_1"),
                  os.path.join(self.content, "sprites/osrs1/blue_icon"))
        import hashlib
        pack = self.read("pack/osrs1/8_sprites.pack").replace('file("osrs1/sprite_1")',
                                                             'file("osrs1/blue_icon")')
        with open(os.path.join(self.content, "pack/osrs1/8_sprites.pack"), "w") as f:
            f.write(pack)
        manifest = self.read("pack/osrs1/assets.manifest").replace(
            "sprites/osrs1/sprite_1/", "sprites/osrs1/blue_icon/")
        lines = [l for l in manifest.splitlines(True) if not l.endswith("  pack/osrs1/8_sprites.pack\n")]
        lines.append("%s  pack/osrs1/8_sprites.pack\n" % hashlib.sha256(pack.encode()).hexdigest())
        with open(os.path.join(self.content, "pack/osrs1/assets.manifest"), "w") as f:
            f.write(lines[0] + "".join(sorted(lines[1:], key=lambda l: l.split("  ", 1)[1])))
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)
        before = self.snapshot()
        names = os.path.join(self.root, "names1")
        shutil.copytree(os.path.join(self.content, "pack", "osrs1"), names)
        for extra in ((), ("--names", names), ("--names", names, "--force"),
                      ("--stems", names)):
            again = self.run_tool("osrs1", *extra)
            self.assertEqual(again.returncode, 0, again.stdout)
            self.assertIn("osrs1 unchanged", again.stdout, extra)
            self.assertNotIn("name their group otherwise", again.stdout, extra)
            self.assertEqual(before, self.snapshot(), extra)
        # A --names line the unpack does not give is listed.
        with open(os.path.join(names, "12_clientscripts.pack"), "w") as f:
            f.write("25=my_button\n")
        listed = self.run_tool("osrs1", "--names", names)
        self.assertEqual(listed.returncode, 0, listed.stdout)
        self.assertIn("12_clientscripts.pack 25: closebutton, not my_button", listed.stdout)

    def test_force_keeps_recorded_curated_text(self):
        """--force rewrites a file that is neither the unpack's nor recorded;
        text pack/<rev>/assets.curated records stays, and so does its record."""
        self.assertEqual(self.run_tool().returncode, 0)
        script = "clientscripts/osrs1/script_25.cs2"
        with open(os.path.join(self.content, script), "w") as f:
            f.write(CURATED_25)
        self.assertEqual(self.run_tool("osrs1", "--curate").returncode, 0)
        curated = self.read("pack/osrs1/assets.curated")
        with open(os.path.join(self.content, "sprites/osrs1/sprite_0/0.bmp"), "w") as f:
            f.write("edited")
        forced = self.run_tool("osrs1", "--force")
        self.assertEqual(forced.returncode, 0, forced.stdout)
        self.assertEqual(self.read("sprites/osrs1/sprite_0/0.bmp"), "red")
        self.assertEqual(self.read(script), CURATED_25)
        self.assertEqual(self.read("pack/osrs1/assets.curated"), curated)
        self.assertEqual(self.run_tool("osrs1", "--check").returncode, 0)


def ca_djb2(name):
    sys.path.insert(0, os.path.dirname(TOOL))
    import content_assets
    return content_assets.djb2(name)


class GroupKeys(unittest.TestCase):
    def test_keys_and_xtea(self):
        sys.path.insert(0, os.path.dirname(TOOL))
        import content_assets as ca
        root = tempfile.mkdtemp(prefix="content_assets.")
        try:
            cache = os.path.join(root, "c")
            write_cache(cache, {4: {0: (b"x" * 600, (0, 1)), 1: (b"x" * 600, (0, 2))},
                                5: {0: (b"plain bytes here!", (0,))}},
                        {(5, 0): lambda d: xtea_encrypt(d, KEY)})
            keys = ca.group_keys(cache, 4)
            self.assertEqual(keys[0][0], keys[1][0])      # the same payload,
            self.assertNotEqual(keys[0], keys[1])         # other file ids
            import hashlib
            plain = hashlib.sha256(b"plain bytes here!").hexdigest()
            self.assertNotEqual(ca.group_keys(cache, 5)[0][0], plain)   # still encrypted
            self.assertEqual(ca.group_keys(cache, 5, xteas={0: KEY})[0][0], plain)
            self.assertEqual(ca.reference_tables(cache)[4][1], (0, (0, 2)))
        finally:
            shutil.rmtree(root)


class HashField(unittest.TestCase):
    def test_hash_field(self):
        sys.path.insert(0, os.path.dirname(TOOL))
        import content_assets as ca
        self.assertEqual(ca.hash_field("m50_50", "osrs1/m50_50", ca.djb2("m50_50")), ("", None))
        self.assertEqual(ca.hash_field("song_0", "scape_main", ca.djb2("scape main")),
                         (' hashname("scape main")', None))
        self.assertEqual(ca.hash_field("sprite_7", "osrs1/sprite_7", 12345),
                         (" hashcode(12345)", None))
        # The tree's name for the same id gives the group its own name back.
        self.assertEqual(ca.hash_field("font_495", "osrs1/font_495", ca.djb2("p12_full"),
                                       ["p12_full"]), ("", "p12_full"))
        self.assertEqual(ca.djb2("a"), 97)
        self.assertEqual(ca.djb2("scape main"), (lambda h: h - (1 << 32) if h >= 1 << 31 else h)(
            sum(ord(c) * 31 ** i for i, c in enumerate(reversed("scape main"))) & 0xFFFFFFFF))


if __name__ == "__main__":
    unittest.main()
