#!/usr/bin/env python3
"""Fail-loud contract checks for the torirs_extras world's rev-727 QBD audio bridge.

The bridge is the world's: its index packs (configs/torirs_extras/
{4_soundeffects,6_musictracks,14_musicsamples,15_musicpatches}.pack), its
assets (synth/, songs/, samples/, patches/torirs_extras/) and, with --pair,
the client half of a torirs_extras pair, decoded with audioprobe.
"""

from __future__ import annotations

import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

import config_text

sys.path.insert(0, str(Path(__file__).resolve().parent))
import torirs_extras_world as world  # noqa: E402


# The C runtime is always this repository's; the content tree is whichever one
# is being baked (TORIRSSERVER_CONTENT_DIR, else the submodule).
REPO = Path(__file__).resolve().parents[1]
DEFAULT_AUDIOPROBE = REPO / "3rd/rscache/tools/audioprobe/audioprobe"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit(f"rs2012 audio bridge: {message}")


def parse_pack(root: Path, name: str) -> dict[int, str]:
    """The world's rs2012 rows of one index pack: {archive id: asset path
    relative to the kind's folder}. The world's packs carry the curses' and
    summoning's rows too; the bridge is the rs2012 ones."""
    path = world.pack_dir(root) / name
    require(path.is_file(), f"missing {path}")
    rows = {ident: stem for ident, stem in world.pack_files(root, name).items()
            if stem.startswith(f"{world.WORLD}/rs2012_")}
    require(len(set(rows.values())) == len(rows), f"{path}: duplicate payload")
    return rows


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def asset_for(root: Path, kind: str, logical: str, extension: str) -> Path:
    return root / kind / f"{logical}.{extension}"


def verify_tree(root: Path) -> None:
    synths = parse_pack(root, "4_soundeffects.pack")
    songs = parse_pack(root, "6_musictracks.pack")
    samples = parse_pack(root, "14_musicsamples.pack")
    patches = parse_pack(root, "15_musicpatches.pack")

    require(len(synths) == 29, f"expected 29 synth archives, got {len(synths)}")
    require(set(songs) == {1118, 1119}, f"song ids drifted: {sorted(songs)}")
    require(patches == {1157: f"{world.WORLD}/rs2012_patch_1157"},
            f"patch closure drifted: {patches}")
    require(len(samples) == 107, f"expected setup + 106 samples, got {len(samples)}")
    require(samples.get(16000) == f"{world.WORLD}/rs2012_sample_setup_727",
            "foreign setup is not index 14:16000")
    require(samples.get(17000) == f"{world.WORLD}/rs2012_sample_6249",
            "colliding source sample 6249 is not remapped to 17000")
    require(6249 not in samples, "unsafe index-14 archive 6249 mapping survived")
    require(16029 not in synths, "misclassified index-4 source 6249 survived")

    roots = {
        "4_soundeffects.pack": ("synth", "synth"),
        "6_musictracks.pack": ("songs", "jmid"),
        "14_musicsamples.pack": ("samples", "sample"),
        "15_musicpatches.pack": ("patches", "patch"),
    }
    for pack_name, rows in (("4_soundeffects.pack", synths),
                            ("6_musictracks.pack", songs),
                            ("14_musicsamples.pack", samples),
                            ("15_musicpatches.pack", patches)):
        kind, extension = roots[pack_name]
        for ident, logical in rows.items():
            path = asset_for(root, kind, logical, extension)
            require(path.is_file() and path.stat().st_size > 0,
                    f"{pack_name} archive {ident} has no non-empty payload: {path}")

    fixed = {
        world.assets(root, "songs") / "rs2012_song_1118.jmid":
            (40, "08a2ec4740fb55fc178bfdb72baf70236a27c2692f7d9a340231f275213d4253"),
        world.assets(root, "songs") / "rs2012_song_1119.jmid":
            (29, "436117f6ba1ddc55d0e5567ffb36f2bcfc2768cfc60754602accc753cdedc0ab"),
        world.assets(root, "patches") / "rs2012_patch_1157.patch":
            (290, "640ae787ce97e68bf81b2d3d16aeb8829dc5aab72619a7492bdf9ae70e0b04e7"),
        world.assets(root, "samples") / "rs2012_sample_setup_727.sample":
            (3208, "877ed15883f5909d931b68764d07c034a72fada3efb25288ec40d1913036353e"),
    }
    for path, (size, sha256) in fixed.items():
        require(path.stat().st_size == size, f"unexpected size for {path}")
        require(digest(path) == sha256, f"SHA-256 mismatch for {path}")

    # The world's rs2012 records: the QBD's and the Tormented Demons' files.
    seq_ids: list[int] = []
    for line in (line for path in world.listed(root, "seq", "rs2012")
                 for line in config_text.read_lines(path)):
        if line.startswith("sound="):
            seq_ids.append(int(line.split(",", 2)[1]))
    require(len(seq_ids) == 184, f"expected 184 sequence sound events, got {len(seq_ids)}")
    require(sum(ident in samples for ident in seq_ids) == 177,
            "sequence recorded-sample event count is not 177")
    require(sum(ident in synths for ident in seq_ids) == 7,
            "sequence synth event count is not 7")
    require(all(ident in samples or ident in synths for ident in seq_ids),
            "sequence contains an unresolved sound id")

    loc_ids: list[int] = []
    for line in (line for path in world.listed(root, "loc", "rs2012")
                 for line in config_text.read_lines(path)):
        if line.startswith("soundid=") or line.startswith("soundrandom"):
            loc_ids.append(int(line.split("=", 1)[1]))
    require(len(loc_ids) == 103 and len(set(loc_ids)) == 72,
            f"loc sound closure drifted: {len(loc_ids)} refs/{len(set(loc_ids))} ids")
    require(len(set(loc_ids) & set(samples)) == 52,
            "loc recorded-sample closure is not 52 ids")
    require(all(ident in samples or ident in synths for ident in loc_ids),
            "loc contains an unresolved sound id")


def verify_authority(tree: Path) -> None:
    session = world.file(tree, "rs2012_qbd_session.rs2").read_text()
    awoken = session.index("midi_song(1119);")
    combat = session.index("if ($expected = 1) midi_song(1118);")
    require(awoken < combat, "QBD music dispatch order is not 1119 then 1118")
    require("[proc,rs2012_qbd_clear_state]\nmidi_song(-1);" in session,
            "QBD music is not stopped on shared leave/death/logout cleanup")

    sound_runtime = (REPO / "src/engine/dat2/task_dat2_sound_load.c").read_text()
    music_runtime = (REPO / "src/engine/dat2/task_dat2_music_load.c").read_text()
    # A high sound id that is no synth decodes as a rev-727 recorded sample
    # with the foreign setup (a worker decode); a QBD song's samples choose
    # that setup instead of OSRS archive 0.
    require("RS2012_SAMPLE_SETUP_ID 16000" in sound_runtime and
            "CoopSampleDecode_In(CacheProvider_Profile(&task->bc->base), RS2012_SAMPLE_SETUP_ID"
            in sound_runtime,
            "recorded-effect runtime fallback is missing")
    require("RS2012_SAMPLE_SETUP_ID 16000" in music_runtime and
            "return task->rs2012_audio ? RS2012_SAMPLE_SETUP_ID : 0;" in music_runtime,
            "QBD music runtime setup selection is missing")


def probe(audioprobe: Path, cache: Path, revision: str, *arguments: str) -> str:
    completed = subprocess.run(
        [str(audioprobe), str(cache), revision, *arguments],
        capture_output=True,
        text=True,
        check=False,
    )
    detail = (completed.stdout + completed.stderr).strip()
    require(
        completed.returncode == 0,
        f"audioprobe {' '.join(arguments)} failed with status "
        f"{completed.returncode}: {detail}",
    )
    return completed.stdout


def verify_composed_cache(cache: Path, audioprobe: Path, revision: str,
                          tree: Path) -> None:
    """Decode the exact foreign closure after cachepack has composed it."""

    require(cache.is_dir(), f"composed cache does not exist: {cache}")
    require((cache / "main_file_cache.dat2").is_file(),
            f"composed cache has no dat2 file: {cache}")
    require(audioprobe.is_file(), f"audioprobe does not exist: {audioprobe}")

    samples = parse_pack(tree, "14_musicsamples.pack")
    sample_ids = sorted(set(samples) - {16000})
    require(len(sample_ids) == 106,
            f"expected 106 recorded samples to probe, got {len(sample_ids)}")
    for sample_id in sample_ids:
        output = probe(
            audioprobe,
            cache,
            revision,
            "--sample-with-setup",
            "16000",
            str(sample_id),
        )
        require(f"music sample {sample_id}:" in output,
                f"audioprobe did not report decoded sample {sample_id}")

    expected_songs = {
        1118: ("40 packed bytes -> 70 MIDI bytes", "patch 1157: 2 notes"),
        1119: ("29 packed bytes -> 61 MIDI bytes", "patch 1157: 1 notes"),
    }
    for song_id, markers in expected_songs.items():
        output = probe(audioprobe, cache, revision, "--song", str(song_id))
        for marker in markers:
            require(marker in output,
                    f"song {song_id} decode output lacks {marker!r}")

    patch_output = probe(audioprobe, cache, revision, "--patch", "1157")
    require("patch 1157: 290/290 bytes consumed, 3 voiced notes" in patch_output,
            "patch 1157 was not decoded completely")
    for sample_id in (15645, 15646, 15647):
        require(f"sample {sample_id} (music)" in patch_output,
                f"patch 1157 does not retain music sample {sample_id}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--content", type=Path, default=None,
                        help="content root (default: $TORIRSSERVER_CONTENT_DIR, else the submodule)")
    parser.add_argument("--pair", type=Path, default=None,
                        help="also decode the closure from this torirs_extras pair's client "
                             f"(e.g. {world.DEFAULT_PAIR.relative_to(REPO)})")
    parser.add_argument("--audioprobe", type=Path, default=DEFAULT_AUDIOPROBE,
                        help="audioprobe binary used with --pair")
    parser.add_argument("--revision", default="osrs243",
                        help="cache profile passed to audioprobe (default: osrs243)")
    args = parser.parse_args()

    tree = world.content(args.content)
    require(tree.is_dir(), f"no content tree at {tree}")
    require((world.pack_dir(tree) / f"pack_revconfig_{world.WORLD}.ini").is_file(),
            f"{tree} has no {world.WORLD} world")

    verify_tree(tree)
    verify_authority(tree)
    checks = ["world source"]
    if args.pair is not None:
        client, _server = world.pair(args.pair)
        verify_composed_cache(client, args.audioprobe.resolve(), args.revision, tree)
        checks.append("pair client: 106/106 samples, songs 1118/1119, patch 1157 decoded")
    print(
        "rs2012 audio bridge: PASS "
        f"({'; '.join(checks)}; assets: 29 synths, 106 samples + setup, "
        "2 songs, 1 patch)"
    )


if __name__ == "__main__":
    main()
