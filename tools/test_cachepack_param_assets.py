#!/usr/bin/env python3
"""Exercise typed asset params through the real cachepack encoder and decoder."""
from pathlib import Path
import subprocess
import tempfile
import unittest

import config_text

ROOT = Path(__file__).resolve().parents[1]
PACKER = ROOT / "3rd/rscache/tools/cachepack/cachepack"


def full_key(kind, text):
    """Rank-0 fixture text in the full-key format the packer requires.

    Every block states every key of its type: the keys a fixture block does not
    set are appended as `key=default`. The key list is the packer's own
    (`cachepack keys`), so the fixtures stay the minimal records they read as.
    """
    listed = subprocess.run([str(PACKER), "keys", "--rev", "osrs239", "--types", kind],
                            text=True, capture_output=True, check=True).stdout
    keys = [line.split()[1] for line in listed.splitlines()
            if line.split() and line.split()[0] == kind]
    assert keys, f"cachepack keys printed nothing for {kind}"
    out = []
    stated = None
    for line in text.splitlines():
        if line.startswith("["):
            if stated is not None:
                out.extend(f"{key}=default" for key in keys
                           if not any(config_text.key_matches(key, s) for s in stated))
            stated = []
        elif stated is not None and "=" in line:
            stated.append(line.split("=", 1)[0])
        out.append(line)
    if stated is not None:
        out.extend(f"{key}=default" for key in keys
                   if not any(config_text.key_matches(key, s) for s in stated))
    return "\n".join(out) + "\n"


# Every config type's list: a tree is packed from exactly the files its
# revision's lists name (cachepack's cp_walk_content), nothing walked.
LIST_TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq", "spotanim",
              "varbit", "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable",
              "script")


def lists(rev, named):
    """pack/<rev>/<type>.packsources for every type: `named` maps a type to
    the files its list names; the others name nothing. And the world's pack
    revconfig, which the pack is given: it reads no statement."""
    out = {"pack/%s/%s.packsources" % (rev, t): "".join(f + "\n" for f in named.get(t, ())) or "// nothing\n"
           for t in LIST_TYPES}
    out["pack/%s/pack_revconfig_%s.ini" % (rev, rev)] = \
        "[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n" % rev
    return out


class ParamAssetTest(unittest.TestCase):
    def test_categories_resolve_for_items_and_npcs(self):
        with tempfile.TemporaryDirectory(prefix="cachepack-categories-") as temporary:
            base = Path(temporary)
            source = base / "source"
            for path, text in {
                # The names folder is the revision's, pack/<rev>/ (--rev osrs239).
                "pack/osrs239/category.pack": "42=tone\n",
                "server/scripts/.keep": "",
                "pack/osrs239/obj.pack": "0=instrument\n1=tone\n",
                "configs/osrs239/all.obj": full_key("obj", "[instrument]\nname=Instrument\ncategory=tone\n[tone]\ncategory=19\n"),
                "pack/osrs239/npc.pack": "0=performer\n1=tone\n",
                "configs/osrs239/all.npc": full_key("npc", "[performer]\nname=Performer\ncategory=tone\n[tone]\ncategory=19\n"),
                **lists("osrs239", {"obj": ["configs/osrs239/all.obj"], "npc": ["configs/osrs239/all.npc"]}),
            }.items():
                destination = source / path
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_text(text)
            packed = subprocess.run([str(PACKER), "pack", "--revconfig", str(source / "pack/osrs239/pack_revconfig_osrs239.ini"), "--out", str(base / "cache"),
                "--rev", "osrs239", "--types", "obj,npc"], text=True, capture_output=True)
            self.assertEqual(packed.returncode, 0, packed.stdout + packed.stderr)
            unpacked = subprocess.run([str(PACKER), "unpack", "--cache", str(base / "cache"),
                "--src", str(base / "decoded"), "--rev", "osrs239", "--types", "obj,npc"], text=True, capture_output=True)
            self.assertEqual(unpacked.returncode, 0, unpacked.stdout + unpacked.stderr)
            for kind in ("obj", "npc"):
                text = (base / f"decoded/configs/osrs239/all.{kind}").read_text()
                self.assertIn("category=42", text)
                self.assertIn("category=19", text)

    def test_synth_names_keep_their_namespace_and_wire_integer(self):
        with tempfile.TemporaryDirectory(prefix="cachepack-param-assets-") as temporary:
            base = Path(temporary)
            source = base / "source"
            for path, text in {
                "pack/osrs239/obj.pack": "0=instrument\n1=tone\n",
                "pack/osrs239/param.pack": "0=sound\n1=number\n2=silent\n3=literal\n",
                "pack/osrs239/4_soundeffects.pack": "7=tone\n",
                "configs/osrs239/all.obj": full_key("obj", "[instrument]\nname=Instrument\nparam=sound,tone\nparam=number,42\nparam=silent,null\nparam=literal,19\n[tone]\nname=Item also named tone\n"),
                # [sound] is stated once, whole, in the file the list names for
                # it: a record is never stated twice (no file overrides another).
                "configs/osrs239/all.param": full_key("param", "[number]\ntype=int\n[silent]\ntype=synth\n[literal]\ntype=synth\n"),
                "server/scripts/sound.param": full_key("param", "[sound]\ntype=synth\n"),
                **lists("osrs239", {"obj": ["configs/osrs239/all.obj"],
                                    "param": ["configs/osrs239/all.param", "server/scripts/sound.param"]}),
            }.items():
                destination = source / path
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_text(text)
            packed = subprocess.run([str(PACKER), "pack", "--revconfig", str(source / "pack/osrs239/pack_revconfig_osrs239.ini"), "--out", str(base / "cache"),
                "--rev", "osrs239", "--types", "obj,param"], text=True, capture_output=True)
            self.assertEqual(packed.returncode, 0, packed.stdout + packed.stderr)
            unpacked = subprocess.run([str(PACKER), "unpack", "--cache", str(base / "cache"),
                "--src", str(base / "decoded"), "--rev", "osrs239", "--types", "obj,param"], text=True, capture_output=True)
            self.assertEqual(unpacked.returncode, 0, unpacked.stdout + unpacked.stderr)
            text = (base / "decoded/configs/osrs239/all.obj").read_text()
            # `type=synth` is ScriptVarType 14, character 'P' -- the cache's own
            # (rev 239's param_1239 states typechar 80, typeid 14) -- so the
            # packed params say synth, and the unpack spells each value as a
            # sound: its name where the sound pack names it (the decoded tree
            # has none, so a number), `null` for -1.
            self.assertIn("param=param_0,7\n", text)  # sound 7, never item 1
            self.assertIn("param=param_1,42\n", text)
            self.assertIn("param=param_2,null\n", text)
            self.assertIn("param=param_3,19\n", text)
            params = config_text.param_types(base / "decoded/configs/osrs239/all.param")
            self.assertEqual([params[f"param_{i}"] for i in range(4)],
                             ["synth", "int", "synth", "synth"])


if __name__ == "__main__":
    unittest.main()
