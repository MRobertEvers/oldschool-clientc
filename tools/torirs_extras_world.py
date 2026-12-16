"""The torirs_extras world, as the Summoning, Curses and QBD/TD tests read it.

docs/PACK_REVCONFIG.md, "The extras world: torirs_extras": the world is one
pack revconfig, torirs plus Summoning, the Queen Black Dragon and the
Tormented Demons, and the Ancient Curses. Its folders:

    configs/torirs_extras/            name tables (<ns>.names), records, index packs
    server/scripts/torirs_extras/     its scripts (summoning/, curses/, rs2012_qbd/,
                                      rs2012_tormented_demons/, its copies of
                                      official scripts its list names)
    <kind>/torirs_extras/<name>       its assets (models, sprites, interfaces, ...)
    pack/torirs_extras/               generated: the pack and its script.packsources

and its pair, build/servcache/torirs_extras/{client,server}
(`make -C src torirsserver-servcache-torirs_extras`), which
manifests/manifest_torirs_extras.ini boots.
"""

from __future__ import annotations

import os
import re
import subprocess
from pathlib import Path

import name_ids


REPO = Path(__file__).resolve().parents[1]
WORLD = "torirs_extras"
DEFAULT_CONTENT = REPO / "OSRS-Content" / "osrs-content"
DEFAULT_PAIR = REPO / "build" / "servcache" / WORLD
DEFAULT_SERVER = REPO / "src" / "build_opt" / "torirsserver"
DEFAULT_CLIENT = REPO / "src" / "torirs"
MANIFEST = REPO / "manifests" / f"manifest_{WORLD}.ini"


def content(path: Path | str | None = None) -> Path:
    """The content root: `path`, else $TORIRSSERVER_CONTENT_DIR, else the submodule."""
    chosen = path or os.environ.get("TORIRSSERVER_CONTENT_DIR") or DEFAULT_CONTENT
    return Path(chosen).resolve()


def configs(root: Path = DEFAULT_CONTENT) -> Path:
    """configs/torirs_extras/: the world's records."""
    return root / "configs" / WORLD


def scripts(root: Path = DEFAULT_CONTENT) -> Path:
    """server/scripts/torirs_extras/."""
    return root / "server" / "scripts" / WORLD


def assets(root: Path, kind: str) -> Path:
    """<kind>/torirs_extras/ (models, sprites, interfaces, scripts, synth, ...)."""
    return root / kind / WORLD


def pack_dir(root: Path = DEFAULT_CONTENT) -> Path:
    """pack/torirs_extras/: its pack revconfig, id tables, pack files and lists."""
    return root / "pack" / WORLD


def table(root: Path, ns: str) -> Path:
    """pack/torirs_extras/<ns>.pack, the world's one id table of `ns` (it
    restates every name the world packs)."""
    return pack_dir(root) / f"{ns}.pack"


def pinned(root: Path, ns: str) -> dict[str, int]:
    """{name: id} of the world's own pinned names (its table's, not the
    revision's): the records the world adds to its client cache."""
    return {name: ident for name, ident, pin, which
            in name_ids.name_ids(str(root), ns, world=str(table(root, ns)))
            if which == name_ids.WORLD and pin}


def ids(root: Path, ns: str) -> dict[str, int]:
    """{name: id} the build gives every name of the world's table, pinned or
    server-only (name_ids.name_ids with the world table read last)."""
    return {name: ident for name, ident, _pinned, which
            in name_ids.name_ids(str(root), ns, world=str(table(root, ns)))
            if which == name_ids.WORLD}


_PACK_LINE = re.compile(r'^(\d+)\s*=\s*(\S+)(?:\s+file\("([^"]+)"\))?')


def _own_lines(root: Path, pack: str):
    """(id, name, file) of each line of the world's pack file
    (pack/torirs_extras/<pack>) that names one of the world's own asset files
    (`file("torirs_extras/...")`). The world's pack file names every group it
    packs; the other lines name other worlds' files."""
    path = pack_dir(root) / pack
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("//", 1)[0].split(";", 1)[0].strip()
        match = _PACK_LINE.match(line)
        if match and match.group(3) and match.group(3).startswith(WORLD + "/"):
            yield int(match.group(1)), match.group(2), match.group(3)


def pack_rows(root: Path, pack: str) -> dict[int, str]:
    """{archive id: name} of the lines of the world's pack file
    (pack/torirs_extras/<pack>) that name its own files
    (`id = name file("torirs_extras/<name>")`)."""
    return {ident: name for ident, name, _file in _own_lines(root, pack)}


def pack_files(root: Path, pack: str) -> dict[int, str]:
    """{archive id: file stem} of the same lines: the `file("...")` path
    (relative to the kind's folder)."""
    return {ident: file for ident, _name, file in _own_lines(root, pack)}


def script_sources(root: Path = DEFAULT_CONTENT) -> dict[str, str]:
    """pack/torirs_extras/script.packsources' arrows: {official script: the
    world's copy}, both relative to the content root."""
    arrows: dict[str, str] = {}
    for raw in (pack_dir(root) / "script.packsources").read_text(encoding="utf-8").splitlines():
        line = raw.split("//", 1)[0].strip()
        if "->" in line:
            official, copy = (part.strip() for part in line.split("->", 1))
            arrows[official] = copy
    return arrows


def compiled_script(root: Path, rel: str) -> Path:
    """The file the world compiles for server/scripts/<rel>: its own copy when
    script.packsources names one, else the official script."""
    official = f"server/scripts/{rel}"
    return root / script_sources(root).get(official, official)


def records(root: Path, kind: str) -> dict[str, str]:
    """{name: body} of every `[name]` block in configs/torirs_extras/*.<kind>."""
    out: dict[str, str] = {}
    header = re.compile(r"^\[([^\]]+)\]\s*$", re.MULTILINE)
    for path in sorted(configs(root).glob(f"*.{kind}")):
        text = path.read_text(encoding="utf-8", errors="replace")
        heads = list(header.finditer(text))
        for index, match in enumerate(heads):
            end = heads[index + 1].start() if index + 1 < len(heads) else len(text)
            out[match.group(1)] = text[match.end():end]
    return out


def pair(path: Path | str | None = None) -> tuple[Path, Path]:
    """(client, server) of a torirs_extras pair directory; raises when either
    half is missing."""
    base = Path(path or DEFAULT_PAIR).resolve()
    client, server = base / "client", base / "server"
    for half in (client, server):
        if not (half / "main_file_cache.dat2").is_file():
            raise FileNotFoundError(
                f"{half}: no cache; build the pair with "
                f"`make -C src torirsserver-servcache-{WORLD}` or pass --pair")
    return client, server


def stamp_check(torirspack: Path, client: Path, server: Path) -> None:
    """`torirspack stamp-check`: the two halves are one build."""
    result = subprocess.run([str(torirspack), "stamp-check", str(client), str(server)],
                            capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"{client} and {server} are not one build: "
                           f"{(result.stdout + result.stderr).strip()}")


def server_env(pair_dir: Path | str | None, root: Path, saves: Path) -> dict[str, str]:
    """The environment a torirsserver run on the world's pair needs (its
    scripts are in the server cache; every run gets its own saves)."""
    client, server = pair(pair_dir)
    env = dict(os.environ)
    env.update({
        "TORIRSSERVER_CACHE": str(client),
        "TORIRSSERVER_SERVER_CACHE": str(server),
        "TORIRSSERVER_CONTENT": str(root),
        "TORIRSSERVER_SAVES": str(saves),
    })
    env.pop("TORIRSSERVER_SCRIPTS", None)
    return env


def client_env(pair_dir: Path | str | None, root: Path) -> dict[str, str]:
    """The environment an embedded-server client run on the world's pair
    needs: plugins off, the window hidden, the pair's server half named, and
    no welcome screen in front of a seeded save (seed_save): a run logs
    straight in to the game."""
    client, server = pair(pair_dir)
    env = dict(os.environ)
    env.update({
        "TORIRS_PLUGINS": "0",
        "TORIRS_WINDOW_HIDDEN": "1",
        "TORIRSSERVER_SKIP_WELCOME": "1",
        "TORIRSSERVER_CACHE": str(client),
        "TORIRSSERVER_SERVER_CACHE": str(server),
        "TORIRSSERVER_CONTENT": str(root),
    })
    env.pop("TORIRSSERVER_SCRIPTS", None)
    return env


def no_cheat_manifest(manifest: Path | str = MANIFEST, as_world: str | None = None) -> Path:
    """A copy of `manifest` without its `[net:boot] cheat=` line, for a run
    that must send no cheat: the client sends the manifest's cheat whenever
    TORIRS_NET_CHEAT is unset or empty (app_tick.c), and the world's manifest
    levels Prayer and Summoning to 99. The copy is build/manifests/<stem>_nocheat.ini,
    one folder deeper than manifests/, so its `../` paths gain one `../`.

    `as_world` (e.g. "torirs") also points the copy's client revconfigs and
    pair at that world: torirs has no play manifest of its own, and a client
    refuses a cache built from another pack revconfig than its client
    revconfig names."""
    source = Path(manifest).resolve()
    suffix = f"_{as_world}" if as_world else ""
    out = REPO / "build" / "manifests" / f"{source.stem}{suffix}_nocheat.ini"
    lines = []
    for raw in source.read_text(encoding="utf-8").splitlines():
        key, sep, value = raw.partition("=")
        if sep and key.strip() == "cheat":
            continue
        if sep and value.strip().startswith("../"):
            value = "../" + value.strip()
            if as_world:
                value = value.replace(f"revconfig/{WORLD}/client_revconfig_{WORLD}",
                                      f"revconfig/{as_world}/client_revconfig_{as_world}")
                value = value.replace(f"servcache/{WORLD}", f"servcache/{as_world}")
            raw = f"{key}={value}"
        lines.append(raw)
    out.parent.mkdir(parents=True, exist_ok=True)
    text = "\n".join(lines) + "\n"
    if not out.exists() or out.read_text(encoding="utf-8") != text:
        out.write_text(text, encoding="utf-8")
    return out


FIXTURE_SAVE = REPO / "test" / "quests" / "fixtures" / "fresh_lumbridge.ini"


def manifest_user(manifest: Path | str = MANIFEST) -> str:
    """The account a manifest's embedded login uses ([net:boot] user)."""
    section, user = "", ""
    for raw in Path(manifest).read_text(encoding="utf-8").splitlines():
        line = raw.split(";", 1)[0].strip()
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
        elif section == "net:boot" and line.startswith("user") and "=" in line:
            if line.split("=", 1)[0].strip() == "user":
                user = line.split("=", 1)[1].strip()
    if not user:
        raise ValueError(f"{manifest}: [net:boot] names no user")
    return user


def save_path(saves: Path | str, manifest: Path | str = MANIFEST) -> Path:
    """The save file the manifest's account writes in `saves`."""
    return Path(saves) / f"{manifest_user(manifest)}.ini"


# The server's home tile (torirs_server_boot.c DEFAULT_HOME_X/Z), where a
# fresh account used to log in: the Obelisk tests' screen coordinates were
# taken standing here.
HOME = (3222, 3218)


def seed_save(saves: Path | str, manifest: Path | str = MANIFEST,
              at: tuple[int, int] | None = None) -> Path:
    """Give the manifest's account a tutorial-graduate save beside Hans
    (test/quests/fixtures/fresh_lumbridge.ini), or on the tile `at` (x, z),
    so a client run logs in to the game and not to Tutorial Island's
    display-name box. Nothing else is given: a test gives what it spends
    (cheats, `::give`). Returns the path; an existing save is left as it is."""
    path = save_path(saves, manifest)
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists():
        text = FIXTURE_SAVE.read_text(encoding="utf-8")
        text = re.sub(r"(?m)^name = .*$", f"name = {path.stem}", text, count=1)
        if at is not None:
            text = re.sub(r"(?m)^x = .*$", f"x = {at[0]}", text, count=1)
            text = re.sub(r"(?m)^z = .*$", f"z = {at[1]}", text, count=1)
        path.write_text(text, encoding="utf-8")
    return path
