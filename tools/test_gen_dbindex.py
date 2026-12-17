#!/usr/bin/env python3
"""Mutation test for tools/gen_dbindex.py."""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


REPO = Path(__file__).resolve().parents[1]
SOURCE = REPO / "OSRS-Content/osrs-content"
GENERATOR = REPO / "tools/gen_dbindex.py"
sys.path.insert(0, str(REPO / "tools"))
import name_ids  # noqa: E402  (tools/name_ids.py)
import home_blocks  # noqa: E402  (tools/home_blocks.py)
import content_layout  # noqa: E402  (tools/content_layout.py)


def run(content: Path, mode: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(GENERATOR), "--content", str(content), mode],
        cwd=REPO,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )


def main() -> int:
    checks = 0
    with tempfile.TemporaryDirectory(prefix="summoning-dbindex-") as raw_tmp:
        content = Path(raw_tmp) / "content"
        rev = name_ids.tree_rev(str(SOURCE))
        # The revision's rows and tables, as one file each that its lists name
        # (the tree's are its homes, docs/ORGANIZE.md; the generator reads the
        # lists, not where the files are).
        home_rel = content_layout.folder("dbtest", rev)
        home = content / home_rel
        home.mkdir(parents=True)
        (content / "pack" / rev).mkdir(parents=True)
        for kind in ("dbrow", "dbtable"):
            with open(home / f"all.{kind}", "wb") as joined:
                for rel in home_blocks.listed(str(SOURCE), rev, kind):
                    data = (SOURCE / rel).read_bytes()
                    joined.write(data if data.endswith(b"\n") or not data else data + b"\n")
            (content / "pack" / rev / f"{kind}.packsources").write_text(
                f"// test\n{home_rel}/all.{kind}\n", encoding="utf-8")
        # A row names what it references (`data=icon,invis_rod`), so the
        # generator reads every name source cachepack spells values from:
        # each type's id table (the server-only rows' bare names among the
        # dbrow table's), the stat and category tables, and the interface
        # names a component value is spelled with.
        for ns in name_ids.namespaces(str(SOURCE)):
            shutil.copy2(name_ids.table_path(str(SOURCE), ns), content / "pack" / rev / f"{ns}.pack")
        (content / "meta.ini").write_text(
            f"[cache]\nrev_name = {rev}\n\n[worlds]\nlist = {rev} testworld\n", encoding="utf-8")
        for name in ("stat.pack", "category.pack", "3_interfaces.pack"):
            shutil.copy2(Path(name_ids.tree_pack(str(SOURCE))) / name, content / "pack" / rev / name)
        # The interfaces as the tree files them: each in the folder of the
        # revision it was first seen in, where its pack line's file() says.
        for compack in (SOURCE / "interfaces").glob("**/*.compack"):
            dst = content / compack.relative_to(SOURCE)
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(compack, dst)
        # The tree's indexes only (dbindex/<rev>/): a world's own
        # (dbindex/<world>/) are tested below with a world of the test's own.
        shutil.copytree(Path(name_ids.tree_asset_dir(str(SOURCE), "dbindex")), content / "dbindex" / rev)
        tree = content / "dbindex" / rev
        total = len(list(tree.glob("dbindex_*.dbi")))

        clean = run(content, "--check")
        checks += 1
        if clean.returncode != 0 or f"verified {total} index files; stale=0" not in clean.stdout:
            print(clean.stdout, end="")
            print("test_gen_dbindex: pristine regeneration did not match", file=sys.stderr)
            return 1

        target = tree / "dbindex_212.dbi"
        text = target.read_text(encoding="utf-8")
        needle = "index=0:0:9656,9657,9658"
        checks += 1
        if needle not in text:
            print("test_gen_dbindex: mutation fixture disappeared", file=sys.stderr)
            return 1
        target.write_text(text.replace(needle, "index=0:0:9658,9657", 1), encoding="utf-8")

        stale = run(content, "--check")
        checks += 1
        if stale.returncode == 0 or f"1 stale of {total} index files" not in stale.stdout:
            print(stale.stdout, end="")
            print("test_gen_dbindex: omitted/misordered rows were not rejected", file=sys.stderr)
            return 1

        repaired = run(content, "--write")
        checks += 1
        if repaired.returncode != 0 or f"rewrote {total} index files; stale=1" not in repaired.stdout:
            print(repaired.stdout, end="")
            print("test_gen_dbindex: repair failed", file=sys.stderr)
            return 1

        source_files = sorted(Path(name_ids.tree_asset_dir(str(SOURCE), "dbindex")).glob("*.dbi"))
        checks += len(source_files)
        for source in source_files:
            candidate = tree / source.name
            if source.read_bytes() != candidate.read_bytes():
                print(f"test_gen_dbindex: repair not byte-identical: {source.name}", file=sys.stderr)
                return 1

        final = run(content, "--check")
        checks += 1
        if final.returncode != 0:
            print(final.stdout, end="")
            print("test_gen_dbindex: repaired tree is still stale", file=sys.stderr)
            return 1

        # An authored client row the revision's list names, pinned in the tree's
        # id table (pack/<rev>/dbrow.pack), must become visible to DB_FIND.
        pack = content / "pack" / rev
        with open(pack / "dbrow.pack", "a", encoding="utf-8") as names_file:
            names_file.write("70000=summoning_test_subsection\n"
                             "70001=summoning_test_empty\n")
        authored_rel = content_layout.home("authored", rev, "test.dbrow")
        authored = content / authored_rel
        with open(pack / "dbrow.packsources", "a", encoding="utf-8") as listing:
            listing.write(authored_rel + "\n")
        authored.parent.mkdir(parents=True)
        authored.write_text(
            "[summoning_test_subsection]\n"
            "table=skill_guide_subsections\n"
            "data=skill,25\n"
            "data=id,1\n"
            "data=header,Familiars\n"
            "data=membersonly,true\n"
            # A row with no column data in the full-key config format: every
            # key is stated, `data=default` (the column block absent). It is a
            # member of its table and has no indexed value -- a marker must
            # never parse as a column value.
            "\n"
            "[summoning_test_empty]\n"
            "table=skill_guide_subsections\n"
            "data=default\n",
            encoding="utf-8",
        )
        overlay_stale = run(content, "--check")
        checks += 1
        if overlay_stale.returncode == 0 or f"1 stale of {total} index files" not in overlay_stale.stdout:
            print(overlay_stale.stdout, end="")
            print("test_gen_dbindex: authored row did not stale its index", file=sys.stderr)
            return 1
        overlay_write = run(content, "--write")
        checks += 1
        if overlay_write.returncode != 0:
            print(overlay_write.stdout, end="")
            print("test_gen_dbindex: authored row regeneration failed", file=sys.stderr)
            return 1
        guide_index = (tree / "dbindex_212.dbi").read_text(encoding="utf-8")
        checks += 2
        if "index=0:0:" not in guide_index or "70000" not in guide_index:
            print("test_gen_dbindex: authored row missing from master index", file=sys.stderr)
            return 1
        if "index=0:25:70000" not in guide_index:
            print("test_gen_dbindex: authored skill key missing from column index", file=sys.stderr)
            return 1
        # Anchored on whole lines: the file's header comment names `[master]`.
        master_block = guide_index.split("\n[master]\n", 1)[1].split("\n[", 1)[0]
        column_0_block = guide_index.split("\n[column_0]\n", 1)[1].split("\n[", 1)[0]
        checks += 2
        if "70001" not in master_block:
            print("test_gen_dbindex: full-key empty row missing from master index", file=sys.stderr)
            return 1
        if "70001" in column_0_block:
            print("test_gen_dbindex: full-key empty row's markers indexed as a value",
                  file=sys.stderr)
            return 1

        # A world's rows (a file its list adds, pinned in its own
        # pack/<world>/dbrow.pack; its revision from its pack revconfig) index in
        # the world's own file and never in the tree's:
        # dbindex/<world>/dbindex_212.{dbi,compack}.
        tree_212 = (tree / "dbindex_212.dbi").read_bytes()
        world_rel = content_layout.home("dbtest", "testworld", "testworld.dbrow")
        (content / world_rel).parent.mkdir(parents=True)
        (content / world_rel).write_text(
            "[testworld_subsection]\n"
            "table=skill_guide_subsections\n"
            "data=skill,26\n"
            "data=id,0\n"
            "data=header,Overview\n"
            "data=membersonly,true\n", encoding="utf-8")
        (content / "pack/testworld").mkdir()
        (content / "pack/testworld/dbrow.pack").write_text(
            (pack / "dbrow.pack").read_text(encoding="utf-8") + "70100=testworld_subsection\n", encoding="utf-8")
        (content / "pack/testworld/dbrow.packsources").write_text(
            (pack / "dbrow.packsources").read_text(encoding="utf-8") + world_rel + "\n",
            encoding="utf-8")
        (content / "pack/testworld/pack_revconfig_testworld.ini").write_text(
            "[sources]\ncontent = ../..\nrev = %s\n" % rev, encoding="utf-8")
        # The world's index-21 lines: hand-kept, each naming the revision's
        # file until --write names the world's own.
        geo_lines = (f"; The testworld world's own pack file.\n\n"
                     f'211 = dbindex_211 file("{rev}/dbindex_211")\n'
                     f'212 = dbindex_212 hashcode(5) file("{rev}/dbindex_212")  // kept\n')
        index_pack = content / "pack/testworld/21_dbtableindex.pack"
        index_pack.write_text(geo_lines, encoding="utf-8")
        world_stale = run(content, "--check")
        checks += 1
        if world_stale.returncode == 0 or "testworld/dbindex_212.dbi" not in world_stale.stdout:
            print(world_stale.stdout, end="")
            print("test_gen_dbindex: a world's row did not ask for its own index", file=sys.stderr)
            return 1
        world_write = run(content, "--write")
        checks += 1
        if world_write.returncode != 0 or run(content, "--check").returncode != 0:
            print(world_write.stdout, end="")
            print("test_gen_dbindex: a world's index did not regenerate", file=sys.stderr)
            return 1
        world_index = (content / "dbindex/testworld/dbindex_212.dbi").read_text(encoding="utf-8")
        checks += 4
        if "index=0:26:70100" not in world_index or "index=0:25:70000" not in world_index:
            print("test_gen_dbindex: the world's index lacks its row or the tree's", file=sys.stderr)
            return 1
        if (tree / "dbindex_212.dbi").read_bytes() != tree_212:
            print("test_gen_dbindex: a world's row changed the tree's index", file=sys.stderr)
            return 1
        if not (content / "dbindex/testworld/dbindex_212.compack").is_file():
            print("test_gen_dbindex: the world's index has no .compack", file=sys.stderr)
            return 1
        if len(list((content / "dbindex/testworld").glob("*.dbi"))) != 1:
            print("test_gen_dbindex: the world wrote an index for a table it adds nothing to",
                  file=sys.stderr)
            return 1
        checks += 1
        if index_pack.read_text(encoding="utf-8") != geo_lines.replace(
                f'file("{rev}/dbindex_212")', 'file("testworld/dbindex_212")'):
            print(index_pack.read_text(encoding="utf-8"), end="")
            print("test_gen_dbindex: the world's line does not name its own index (or other bytes moved)",
                  file=sys.stderr)
            return 1
        # A line naming the revision's file while the world has its own is stale.
        index_pack.write_text(geo_lines, encoding="utf-8")
        checks += 1
        if run(content, "--check").returncode == 0:
            print("test_gen_dbindex: a line naming the revision's file passed --check", file=sys.stderr)
            return 1
        run(content, "--write")
        # A group with no line fails: the line is the world's to write.
        index_pack.write_text(geo_lines.replace(f'212 = dbindex_212 hashcode(5) file("{rev}/dbindex_212")  // kept\n',
                                                ""), encoding="utf-8")
        no_line = run(content, "--write")
        checks += 1
        if no_line.returncode == 0 or "no line for dbindex_212" not in no_line.stdout:
            print(no_line.stdout, end="")
            print("test_gen_dbindex: a group with no line did not fail", file=sys.stderr)
            return 1
        index_pack.write_text(geo_lines.replace(f'file("{rev}/dbindex_212")', 'file("testworld/dbindex_212")'),
                              encoding="utf-8")
        # A world that adds nothing any more has no index of its own.
        (content / world_rel).unlink()
        (content / "pack/testworld/dbrow.packsources").write_text(
            (pack / "dbrow.packsources").read_text(encoding="utf-8"), encoding="utf-8")
        run(content, "--write")
        checks += 1
        if (content / "dbindex/testworld/dbindex_212.dbi").exists():
            print("test_gen_dbindex: a world's stale index was kept", file=sys.stderr)
            return 1
        checks += 1
        if index_pack.read_text(encoding="utf-8") != geo_lines:
            print(index_pack.read_text(encoding="utf-8"), end="")
            print("test_gen_dbindex: the world's line does not name the revision's index again",
                  file=sys.stderr)
            return 1

    if checks == 0:
        print("test_gen_dbindex: zero checks", file=sys.stderr)
        return 1
    print(f"test_gen_dbindex: {checks} checks, 0 errors")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
