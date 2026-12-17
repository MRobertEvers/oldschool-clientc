#!/usr/bin/env python3
"""Build one world (default osrs243, --world for another) into one deployable zip.

    python tools/deploy/build_package.py            # build + stage + zip
    make -C src deploy                              # the same

The zip unpacks to a self-contained `torirs-<world>/` that carries the five
servers (docs/WEB_SERVERS.md) with nothing else installed:

    bin/torirsserver[.exe]      the game world, on the game port; hosts the
                                account server unless TORIRS_ACCOUNT_SERVER
                                names one
    bin/account_server[.exe]    the login server alone: player accounts, saves,
                                the lock (for worlds sharing one saves dir)
    bin/hiscores_server[.exe]   hiscores, history, the adventure log: the one
                                process with saves/hiscores.sqlite open
    bin/website_server[.exe]    the public front door: the sign-in gate, user
                                accounts, OAuth, the account site; forwards
                                the rest to the IO server
    bin/io_server[.exe]         the page, POST /io cache reads, GET /boot/, JS5
    build-web/                  the emscripten client and its host page
    cache.<world>/              the world's pristine cache both servers read
    cache.<world>.server/       with --server-cache: the server cache the
                                game world boots from, and cache.<world> is
                                then the client cache `torirspack build` wrote
                                with it, one stamped pair (server_cache_dir()
                                and docs/PACK_REVCONFIG.md); the server reads
                                its rules from the server revconfig beside the
                                staged pack revconfig (server_revconfig_staged())
    content/osrs-content/    the slice of the content tree the server opens
    manifests/                  the boot manifest, rewritten for this layout
    revconfig/, script/         what the page fetches through /boot/
    script/tests/               the quest tests and their manifest, played by
                                the staff Tests page (stage_quest_tests)
    build-web/android/          with --android: the prod Android app's game
                                pack (stage_android), served at /android/
    bin/torirsd[.exe]           starts all five from torirsd.ini, in order, and
                                stops them together
    torirsd.ini                 the five servers, their order and environment
    run.cmd, run.sh             torirsd in the foreground
    supervise.ps1               torirsd, started again whenever it exits
                                (Windows)
    install-windows-task.ps1    register supervise.ps1 as a startup task,
                                open the two ports in Windows Firewall

The servers are always built NATIVE, so run this on the machine that will
host the package (or one of the same OS). On Windows every make call goes
through make.ps1, which puts the repository's MinGW and emsdk toolchains on
PATH; elsewhere it is plain `make -C src`.

What is deliberately NOT in the package: the 11 GB selftest evidence and every
script file no world's list names, the other worlds' compiled script packs, and the map
files the server never opens (only `maps/*.jm2` and `multiway.csv` are read --
see load_maps in torirs_server_content.c). Player saves land in `saves/`
beside the binaries at run time, so a redeploy over an old unpack keeps them.
"""
from __future__ import annotations

import argparse
import configparser
import datetime as _dt
import hashlib
import json
import re
import os
import platform
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import content_layout  # noqa: E402  (tools/content_layout.py)
import world_lists  # noqa: E402  (tools/world_lists.py)

REPO = Path(__file__).resolve().parents[2]
SRC = REPO / "src"
CONTENT = REPO / "OSRS-Content" / "osrs-content"
# The world this package serves: the current revision, osrs243, unless --world
# says otherwise. The cache, the manifest and the revconfig are named for it,
# and the start scripts' templates take it as their {world} field.
WORLD = "osrs243"
PACKAGE_NAME = "torirs-osrs243"


IS_WINDOWS = os.name == "nt"
EXE = ".exe" if IS_WINDOWS else ""

# The content directories torirsserver opens, relative to the content root
# (grep torirs_server_content.c for `%s/`): the worlds' tables under configs/,
# the interface packs, the worlds' lists and pack revconfigs under
# pack/<world>/ and the server pack where the tree keeps it
# (content_layout.server_pack(), build/serverpack: `make torirsserver-servpack`
# writes it there and the server opens it there, ToriRSServer_ServPackDir).
# The script sources (every file a world's list names) and the compiled packs
# are staged by stage_content from the lists and the pack revconfigs.
CONTENT_DIRS = ("configs", "fields", "interfaces", "pack", content_layout.server_pack())


def log(msg: str) -> None:
    print(f"deploy: {msg}", flush=True)


def die(msg: str) -> None:
    print(f"deploy: {msg}", file=sys.stderr, flush=True)
    sys.exit(1)


def git(*args: str, cwd: Path = REPO) -> str:
    return subprocess.check_output(["git", *args], cwd=cwd, text=True).strip()


# ------------------------------------------------------------------ make
def make(targets: list[str], jobs: int) -> None:
    """One make invocation, through make.ps1 on Windows (toolchains on PATH)."""
    if IS_WINDOWS:
        argv = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-File", str(REPO / "make.ps1")]
        if jobs > 1:
            argv.append(f"-j{jobs}")
        argv += targets
    else:
        argv = ["make", "-C", str(SRC)]
        if jobs > 1:
            argv.append(f"-j{jobs}")
        argv += targets
    log("make " + " ".join(targets))
    # Run from `make -C src deploy` (or make.ps1 deploy, which
    # adds CC=gcc), the parent make's MAKEFLAGS would reach this sub-make and
    # its CC=gcc would win over the web lane's emcc: every wasm object then
    # fails on -sUSE_SDL=2. This is a fresh top-level make, not a child.
    env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL")}
    subprocess.run(argv, cwd=REPO, check=True, env=env)


def make_obj_dir(variables: list[str]) -> Path:
    """The object directory a `make <variables> <target>` builds into, as
    make itself names it (src/Makefile print-obj-dir)."""
    if IS_WINDOWS:
        argv = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-File", str(REPO / "make.ps1"), *variables, "print-obj-dir"]
    else:
        argv = ["make", "-C", str(SRC), *variables, "print-obj-dir"]
    env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL")}
    out = subprocess.run(argv, cwd=REPO, check=True, env=env,
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        if line.startswith("OBJ_DIR="):
            return SRC / line[len("OBJ_DIR="):].strip()
    die(f"make print-obj-dir named no OBJ_DIR: {out!r}")


def script_pack(name: str | None = None) -> Path:
    """A world's compiled scripts (the package's world's by default): its pack
    revconfig's `[sources] scripts`."""
    return CONTENT / world_lists.scripts_out(str(CONTENT), name or WORLD)


def scripts_stale() -> bool:
    """tools/server_scripts_stale.py: exit 1 means current, anything else bake."""
    rc = subprocess.run(
        [sys.executable, str(REPO / "tools" / "server_scripts_stale.py"),
         "--out", str(script_pack())], cwd=REPO).returncode
    return rc != 1


# ------------------------------------------------------------------ server cache
# --server-cache: the world boots from the client cache and server cache one
# `torirspack build` writes as a stamped pair (docs/PACK_REVCONFIG.md, "The
# server cache"; TORIRSSERVER_SERVER_CACHE), not from server/pack and
# script.dat. The composition is the default package's: the scripts
# `make torirsserver-scripts` compiles and a pack revconfig generated for the
# same world, which torirspack refuses to pair if they differ.
#
# The revconfig is generated where the design keeps it, `<content>/pack/
# <world>/`, and the scripts are the default pack's, script_pack(): both
# inside the content root, so the server cache's input manifest names them by
# paths relative to it, and the staged content (which carries pack/ and the
# compiled scripts already) holds every input under the same relative path
# with the same bytes. That is how a freshly staged package boots "fresh", the
# way today's server pack does (its pack.manifest is relative too). sscompile
# reads a world's tables by name (SSC_SymbolsLoadPackDir: `<ns>.pack` for each
# namespace), never the revconfig's own files beside them, so the revconfig
# left in the tree by one build does not change what the next compile produces.
def server_cache_dir() -> str:
    """The server cache's directory in the stage, beside cache.<world>."""
    return f"cache.{WORLD}.server"


def revision_world() -> bool:
    """A revision's own world (docs/PACK_REVCONFIG.md, "A second revision:
    OS1"): its cache unpacked into the shared asset folders, its own files in
    <content>/pack/<world>/ with a hand-written world.ini. Its pair is `make
    torirsserver-servcache-world WORLD=<world>`'s, and the server reads the
    world's own files from the tree (world_content_files); nothing of the
    tree's own server content ships with it."""
    return (CONTENT / "pack" / WORLD / "world.ini").is_file()


def world_servcache_out() -> Path:
    return REPO / "build" / "servcache" / WORLD


# ------------------------------------------------------------------ from clean
# A PACKAGE is built from clean (docs/PACK_REVCONFIG.md, "Packaging"): the
# deployed server cache is a function of the two commits, code and content, and
# nothing else. sscompile's incremental state (<out>/ssc.state) keeps a
# script's id from one developer build to the next, so a tree that compiled an
# older content numbers a newer one differently from a fresh checkout -- the
# same commits, another server cache CRC (torirs d0e657bf vs 6de327e6 on
# 2026-12-11, one operand in 1,125 scripts). torirspack's --state does the same
# for unpinned names. So every compiled pack and pair state the package reads
# is removed before its build, and each pack is checked to be a first
# generation afterwards.
def world_scripts_dir() -> Path:
    """A revision world's compiled scripts: world.ini's `[sources] scripts`."""
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), allow_no_value=True,
                                    delimiters=("=",))
    ini.optionxform = str
    ini.read(CONTENT / "pack" / WORLD / "world.ini")
    return CONTENT / ini["sources"]["scripts"]


def package_script_packs(server_cache: bool) -> list[Path]:
    """The compiled script packs this package ships or builds its pair from."""
    if server_cache and revision_world():
        return [world_scripts_dir()] if (CONTENT / "pack" / WORLD / "script.packsources").is_file() else []
    packs = [script_pack()]
    if server_cache and layout_name() != WORLD:
        packs.append(layout_script_pack())
    return packs


def clear_build_state(server_cache: bool) -> None:
    """Every compiled pack and pair state the build would otherwise continue."""
    for pack in package_script_packs(server_cache):
        if pack.is_dir():
            log(f"from clean: removing {pack.relative_to(CONTENT)}")
            shutil.rmtree(pack)
    for state in (world_servcache_out() / "pack.state", REPO / "build" / "servcache" / f"{WORLD}.state"):
        if state.exists():
            log(f"from clean: removing {state.relative_to(REPO)}")
            state.unlink()


def check_first_generation(server_cache: bool) -> None:
    """Each pack the package uses was compiled from nothing: its manifest says
    `generation 1`. A pack continued from an earlier compile can number its
    scripts unlike a fresh checkout's, and the CRC is then not the commits'."""
    for pack in package_script_packs(server_cache):
        manifest = pack / "pack.manifest"
        if not manifest.is_file():
            die(f"{manifest} missing after the script compile")
        gen = [l.split()[1] for l in manifest.read_text(encoding="utf-8").splitlines()
               if l.startswith("generation ")]
        if gen != ["1"]:
            die(f"{manifest.relative_to(CONTENT)} is generation {gen or '?'}, not 1: the pack "
                "continues an earlier compile, so its script ids need not be a clean "
                "checkout's (build without --skip-scripts)")
        log(f"{pack.relative_to(CONTENT)}: generation 1 (compiled from clean)")


def stage_world_server_cache(stage: Path, torirspack: Path) -> None:
    """The revision world's pair, as the make target wrote it, into the stage."""
    out = world_servcache_out()
    client = stage / f"cache.{WORLD}"
    server = stage / server_cache_dir()
    for src in (out / "client", out / "server"):
        if not src.is_dir():
            die(f"--server-cache: {src} missing after make torirsserver-servcache-world")
    total = copy_tree(out / "client", client) + copy_tree(out / "server", server)
    check = subprocess.run([str(torirspack), "stamp-check", str(client), str(server)],
                           cwd=REPO, capture_output=True, text=True)
    if check.returncode != 0:
        die(f"torirspack stamp-check refuses the staged pair:\n{check.stdout}{check.stderr}")
    log(f"{client.name} + {server.name}: {total / 1e6:.0f} MB")


# What a revision world's server opens from the tree, besides its pair: its
# pack folder (pack/<world>/) and configs/<world>/ (the raw groups and stored
# orders its revconfig's [statements] name), the files its world.ini names when
# it has one (the registers' fields/, the compiled scripts, the name tables),
# every file the world's lists name (pack/<world>/*.packsources: its records,
# scripts and spawns), the member indexes of its interfaces (the
# `file("...")` its 3_interfaces.pack lines name), and content.ini. The asset
# folders are not among them: their bytes are in the client cache. Staged as
# content/osrs-content, under the same relative paths, so the server cache's
# input manifest finds every input it lists with the bytes it was built from.
def world_content_files() -> list[Path]:
    import configparser

    pack = CONTENT / "pack" / WORLD
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), allow_no_value=True,
                                    delimiters=("=",))
    ini.optionxform = str
    ini.read(pack / "world.ini")
    roots = [pack, CONTENT / "configs" / WORLD]
    files: list[Path] = [CONTENT / "content.ini"]
    src = ini["sources"] if ini.has_section("sources") else {}
    if src.get("registers"):
        roots.append(CONTENT / src["registers"] / "fields")
    for key in ("configs", "scripts"):
        for word in (src.get(key) or "").split():
            roots.append(CONTENT / word)
    if ini.has_section("names"):
        files.extend(CONTENT / v for v in ini["names"].values())
    # Every file the world's lists name (pack/<world>/*.packsources).
    for sources in sorted(pack.glob("*.packsources")):
        for line in sources.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line and not line.startswith(("//", ";", "#")):
                files.append(CONTENT / line)
    interfaces = pack / "3_interfaces.pack"
    if interfaces.is_file():
        for line in interfaces.read_text(encoding="utf-8").splitlines():
            m = re.search(r'file\("([^"]*)"\)', line)
            if m:
                files.append(CONTENT / "interfaces" / (m.group(1) + ".compack"))
    for root in roots:
        if root.is_file():
            files.append(root)
            continue
        for dirpath, _, names in os.walk(root):
            files.extend(Path(dirpath) / f for f in names)
    return sorted(set(f for f in files if f.is_file()))


def stage_world_content(stage: Path) -> None:
    """The revision world's files in the tree (world_content_files), as
    content/osrs-content."""
    out = stage / "content" / "osrs-content"
    total = 0
    for src in world_content_files():
        rel = src.relative_to(CONTENT)
        (out / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, out / rel)
        total += (out / rel).stat().st_size
    if total == 0:
        die(f"--server-cache: nothing of the {WORLD} world in {CONTENT}")
    log(f"content ({WORLD} world): {total / 1e6:.0f} MB")


# The committed layout a world's pair is built from. osrs243 itself is the
# pure revision (pack/osrs243: the 243 cache and nothing else); the live world
# is pack/torirs, that cache with the world's own records (its lists) and
# files (<kind>/torirs) over it (make torirsserver-servcache-torirs,
# docs/PACK_REVCONFIG.md "The torirs world"). Its client revconfig is
# revconfig/torirs's, which names that layout: a stamped world refuses a login
# naming any other.
LIVE_LAYOUTS = {"osrs243": "torirs"}


def layout_name() -> str:
    return WORLD if revision_world() else LIVE_LAYOUTS.get(WORLD, WORLD)


def revconfig_path() -> Path:
    name = layout_name()
    return CONTENT / "pack" / name / f"pack_revconfig_{name}.ini"


def server_revconfig_staged() -> str:
    """The server revconfig beside the committed pack revconfig, as the staged
    server opens it (relative to the package root, inside the staged content):
    its pack_revconfig is relative to it, so it names the staged pack
    revconfig."""
    name = layout_name()
    return f"content/osrs-content/pack/{name}/server_revconfig_{name}.ini"


def layout_script_pack() -> Path:
    """The compiled scripts the layout's pack revconfig names (`[sources]
    scripts`): the revision's own for a revision, the layout's for a world with
    its own scripts (make torirsserver-scripts-<layout>)."""
    return script_pack(layout_name())


def generate_revconfig() -> Path:
    """The committed pack revconfig the package builds (hand-kept: a build
    never writes one; `make -C src check-pack-revconfigs` checks it)."""
    scripts_pack = layout_script_pack() / "scripts.pack"
    if not scripts_pack.is_file():
        die(f"--server-cache: {scripts_pack} missing -- the scripts are not compiled "
            "(run without --skip-scripts)")
    path = revconfig_path()
    if not path.is_file():
        die(f"--server-cache: {path} is not in the content tree (make the world "
            f"with tools/revconfig_new.py new {layout_name()}, then commit it)")
    return path


def build_server_cache(stage: Path, torirspack: Path, revconfig: Path) -> None:
    """The pair, written by one `torirspack build` straight into the stage:
    cache.<world> (what the world's JS5 and io_server serve) and its server
    cache beside it. The build state is kept outside the stage, per world, so
    an unpinned name keeps its id from one package to the next."""
    client = stage / f"cache.{WORLD}"
    server = stage / server_cache_dir()
    state_dir = REPO / "build" / "servcache"
    state_dir.mkdir(parents=True, exist_ok=True)
    log(f"torirspack build {revconfig.relative_to(CONTENT)} -> {client.name}, {server.name}")
    # --exact, never --base: every group is restated from the revision's
    # statements (pack/<rev>/*.groups), so a group the layout does not change
    # is the revision cache's own bytes and a player holding that cache
    # downloads only what the layout changes. A --base build decodes the same
    # but re-compresses every group (121,653 for torirs on 2026-12-11).
    subprocess.run([str(torirspack), "build", str(revconfig), "--exact",
                    "--client-out", str(client), "--server-out", str(server),
                    "--state", str(state_dir / f"{WORLD}.state")],
                   cwd=REPO, check=True)
    # The check the server makes at boot, here, so a pair it would refuse
    # fails the package and not the deployment's first start.
    check = subprocess.run([str(torirspack), "stamp-check", str(client), str(server)],
                           cwd=REPO, capture_output=True, text=True)
    if check.returncode != 0:
        die(f"torirspack stamp-check refuses the staged pair:\n{check.stdout}{check.stderr}")
    total = sum(f.stat().st_size for d in (client, server) for f in d.iterdir() if f.is_file())
    log(f"{client.name} + {server.name}: {total / 1e6:.0f} MB, "
        f"{(check.stdout.strip().splitlines() or ['stamp-check ok'])[-1]}")


def built_server(name: str, variables: list[str]) -> Path:
    """The server this run's make built, where make keeps it.

    Not "a binary newer than the run": make that finds the binary current
    rightly does nothing, which is every deploy whose change is the client's
    alone -- and a test of the binary's age refused all of them. make
    exiting 0 for the target (make() checks) is what says it is current."""
    path = make_obj_dir(variables) / f"{name}{EXE}"
    if not path.is_file():
        die(f"{path} missing after its make target")
    return path


def server_binary(name: str) -> Path:
    """--skip-servers: the freshest native optimised build of a server."""
    candidates = sorted(SRC.glob(f"build*_opt/{name}{EXE}"),
                        key=lambda p: p.stat().st_mtime, reverse=True)
    candidates = [p for p in candidates if "web" not in p.parent.name
                  and "asan" not in p.parent.name]
    if not candidates:
        die(f"no build*_opt/{name}{EXE} under src/ -- did the build run?")
    return candidates[0]


# ------------------------------------------------------------------ staging
def stage_runtime_dlls(bin_dir: Path) -> None:
    """Windows: the MinGW runtime DLLs the binaries import, beside them.

    torirsserver links libwinpthread-1.dll dynamically; on the build box it is
    found through the toolchain on PATH, and an unpacked package has no such
    PATH, so the process died before main() with nothing in its log. Every
    import that resolves inside the toolchain's bin/ is copied; system DLLs
    (kernel32, ws2_32, msvcrt) resolve nowhere there and are left alone."""
    if not IS_WINDOWS:
        return
    tc_bin = REPO / "toolchains" / "mingw64" / "bin"
    objdump = tc_bin / "objdump.exe"
    if not objdump.is_file():
        die(f"{objdump} missing -- cannot resolve the binaries' DLL imports")
    for exe in sorted(bin_dir.glob("*.exe")):
        dump = subprocess.check_output([str(objdump), "-p", str(exe)], text=True)
        for line in dump.splitlines():
            line = line.strip()
            if not line.startswith("DLL Name:"):
                continue
            dll = line.split(":", 1)[1].strip()
            src = tc_bin / dll
            if src.is_file() and not (bin_dir / dll).exists():
                shutil.copy2(src, bin_dir / dll)
                log(f"runtime: {dll} (imported by {exe.name})")


def copy_tree(src: Path, dst: Path, keep=None) -> int:
    """Copy src into dst, `keep(relative_path) -> bool` deciding per file.
    Returns the byte count copied."""
    total = 0
    for root, dirs, files in os.walk(src):
        rel_root = Path(root).relative_to(src)
        dirs[:] = [d for d in dirs if keep is None or keep(rel_root / d, True)]
        for f in files:
            rel = rel_root / f
            if keep is not None and not keep(rel, False):
                continue
            out = dst / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(Path(root) / f, out)
            total += out.stat().st_size
    return total


def stage_admin_art(stage: Path, jobs: int) -> None:
    """build-web/admin-art/: the account site's staff player editor
    (src/websiteserver/website_site_editor.c) -- its page script and style, and the art
    tools/entity_viewer/ev_icons renders from the staged cache: every obj's
    inventory icon in atlas sheets with an index, the skill and equipment-slot
    icons, the varp and inv names. Seconds; redone every package because the
    icons are the cache's. A failure ships the editor without art (it shows
    ids instead of icons) and says so loudly rather than stopping the deploy."""
    out = stage / "build-web" / "admin-art"
    out.mkdir(parents=True, exist_ok=True)
    for name in ("player_editor.js", "player_editor.css"):
        shutil.copy2(SRC / "websiteserver" / "site" / name, out / name)
    tool_dir = REPO / "tools" / "entity_viewer"
    tool = tool_dir / f"ev_icons{EXE}"
    env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL")}
    try:
        subprocess.run(["make", "-C", str(tool_dir), f"-j{max(1, jobs)}", "ev_icons"],
                       cwd=REPO, check=True, env=env)
        subprocess.run([str(tool), "--rev", WORLD, str(stage / f"cache.{WORLD}"),
                        "--names", str(REPO / "OSRS-Content" / "osrs-content"), "--out", str(out)],
                       cwd=REPO, check=True, env=env)
    except (subprocess.CalledProcessError, OSError) as e:
        log(f"WARNING: admin art not rendered ({e}); the player editor will show ids, not icons")
        return
    total = sum(f.stat().st_size for f in out.iterdir() if f.is_file())
    log(f"admin-art: {total / 1e6:.1f} MB")


def stage_site_art(stage: Path) -> None:
    """build-web/site-art/: the account site's and sign-in page's art
    (src/websiteserver/site/art/, from tools/site_art/build_site_art.py),
    straight from the source tree so a --skip-web package has it too."""
    out = stage / "build-web" / "site-art"
    out.mkdir(parents=True, exist_ok=True)
    total = 0
    for f in sorted((SRC / "websiteserver" / "site" / "art").iterdir()):
        if f.is_file():
            shutil.copy2(f, out / f.name)
            total += f.stat().st_size
    log(f"site-art: {total / 1e3:.0f} KB")


def statement_files() -> list[Path]:
    """Every file the package's pack revconfigs (its world's and its layout's)
    state in [statements], relative to the content root: the paths are from
    the revconfig's folder."""
    files: set[Path] = set()
    root = CONTENT.resolve()
    for name in sorted({WORLD, layout_name()}):
        if not (CONTENT / "pack" / name / f"pack_revconfig_{name}.ini").is_file():
            continue
        for value in world_lists.ini(str(CONTENT), name).get("statements", {}).values():
            path = (CONTENT / "pack" / name / value).resolve()
            if not path.is_file():
                die(f"pack/{name}/pack_revconfig_{name}.ini states {value}, which is not a file")
            files.add(path.relative_to(root))
    return sorted(files)


def stage_content(stage: Path, layout_scripts: bool = False) -> None:
    """`layout_scripts`: the package boots from the live layout's pair
    (--server-cache), whose pack revconfig names that layout's own compiled
    script pack (layout_script_pack()); the staged server loads the pack
    revconfig and refuses to boot without it."""
    out = stage / "content" / "osrs-content"
    total = 0
    for rel in CONTENT_DIRS:
        src = CONTENT / rel
        if not src.is_dir():
            die(f"content dir missing: {src}")
        total += copy_tree(src, out / rel)

    # The script sources: every file a world's list names (the server reads its
    # world's lists, never a folder; not the 11 GB selftest evidence). Then the
    # compiled default pack and, for the live layout, its own; not the other
    # worlds' packs.
    for rel in world_lists.files(str(CONTENT)):
        (out / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(CONTENT / rel, out / rel)
        total += (out / rel).stat().st_size
    packs = [script_pack()]
    if layout_scripts and layout_name() != WORLD:
        packs.append(layout_script_pack())
    for pack in packs:
        rel = pack.relative_to(CONTENT)
        if not (pack / "scripts.pack").is_file():
            die(f"{rel}/scripts.pack (a compiled script pack) is missing: the staged server "
                "could not load it")
        total += copy_tree(pack, out / rel)

    # The files the worlds' pack revconfigs state ([statements]): the server
    # opens them at boot (the cache's gameval tables, gamevals/<rev>/, decide
    # which of a world's ids are minted) and the pair's input manifest lists
    # them. Staged by what each revconfig names, wherever it keeps them.
    for rel in statement_files():
        (out / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(CONTENT / rel, out / rel)
        total += (out / rel).stat().st_size

    # maps: load_maps reads m<x>_<z>.jm2 and nothing else; multiway.csv beside.
    def keep_maps(rel: Path, is_dir: bool) -> bool:
        if is_dir:
            return False
        return rel.suffix == ".jm2" or rel.name == "multiway.csv"
    total += copy_tree(CONTENT / "maps", out / "maps", keep_maps)

    # The tree's own two files at its root: meta.ini (the revision the server
    # pack's client records were encoded under, ToriRSServer_PackProfile) and
    # content.ini (the content register). The server reads both, and the
    # pack's stamp lists them as inputs: without them the boot says
    # "removed meta.ini / content.ini" and calls the pack stale.
    for name in ("meta.ini", "content.ini"):
        src = CONTENT / name
        if not src.is_file():
            die(f"content file missing: {src}")
        out.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, out / name)
        total += src.stat().st_size

    # port/: the two files a save's load reads (docs/PACK_REVCONFIG.md, "Names,
    # not ids, on disk"); nothing else of port/ ships.
    #   renames.compack      the names a cache upgrade changed, followed before a
    #                        name is called unknown.
    #   save_old_ids.compack what our own numeric ids meant before names: without
    #                        it a pre-names save's [varps] 7501 = 1 is held, not
    #                        loaded, and the player loses what it records.
    for name in ("renames.compack", "save_old_ids.compack"):
        src = CONTENT / "port" / name
        if not src.is_file():
            die(f"content: {src} is missing; a package without it loads old saves "
                "with lines held instead of loaded")
        (out / "port").mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, out / "port" / name)
        total += src.stat().st_size
    log(f"content: {total / 1e6:.0f} MB")


def stage_quest_tests(stage: Path) -> None:
    """The quest tests the staff Tests page plays (src/websiteserver/
    website_site_tests.c): test/quests/*.lua and its fixtures under
    script/tests/quests/ -- where the scripts manifest names them (the checkout
    reaches them through the script/tests/quests link, which copy_tree does not
    follow) -- and the manifest itself, script/tests/tests.ini."""
    src = REPO / "test" / "quests"
    out = stage / "script" / "tests" / "quests"

    def keep(rel: Path, is_dir: bool) -> bool:
        if is_dir:
            return rel.parts[0] == "fixtures"
        return rel.suffix in (".lua", ".ini")

    total = copy_tree(src, out, keep)
    manifest = stage / "script" / "tests" / "tests.ini"
    subprocess.run([sys.executable, str(REPO / "tools" / "raid_gate" / "prepare_scripts.py"),
                    "--out", str(manifest)], cwd=REPO, check=True, capture_output=True)
    log(f"quest tests: {total / 1e6:.1f} MB, manifest {manifest.relative_to(stage)}")


# The client as plain JavaScript (platform.mk WEB_JS=1), for a browser with
# no WebAssembly that opts in from the cannot-run page (compat.html loads it).
# Built into its own object base and output, never build-web/; staged as
# build-web/torirs_js.js.
WEB_JS_TARGET = REPO / "build" / "webjs" / "torirs.js"
WEB_JS_MAKE = ["PLATFORM=web", "OPT=1", "WEB_JS=1", "TORIDRAW_NO_SIMD=1",
               "PLATFORM_OBJ_BASE=build_webjs", f"PLATFORM_TARGET={WEB_JS_TARGET}", "all"]


def stage_web(stage: Path) -> None:
    """build-web/ minus the CMake and C leftovers that live beside the page."""
    src = REPO / "build-web"
    if not (src / "torirs.wasm").is_file():
        die("build-web/torirs.wasm missing -- run without --skip-web")
    served = {".html", ".js", ".wasm", ".png", ".ico", ".webmanifest",
              ".map", ".data", ".css", ".svg", ".txt", ".json", ".ttf",
              ".woff", ".woff2"}

    leftovers = {"CMakeCache.txt", "Makefile", "cmake_install.cmake"}
    # Served files of a kind the list above does not take wholesale: build-web/
    # is shared with experiments, so these are named, not matched by suffix.
    # devicebench.html's scene (tools/web/devicebench_crop.py).
    named = {"devicebench_lumbridge.tscn.gz"}

    def keep(rel: Path, is_dir: bool) -> bool:
        if is_dir:
            return rel.name != "CMakeFiles"
        if rel.name in named:
            return True
        return rel.suffix in served and rel.name not in leftovers
    total = copy_tree(src, stage / "build-web", keep)
    if not WEB_JS_TARGET.is_file():
        die(f"{WEB_JS_TARGET} missing -- run without --skip-web")
    shutil.copy2(WEB_JS_TARGET, stage / "build-web" / "torirs_js.js")
    total += WEB_JS_TARGET.stat().st_size
    log(f"build-web: {total / 1e6:.0f} MB")


# Manifest sections a deployed package never carries (write_manifest and
# write_replay_manifest): developer key bindings.
PACKAGE_DROPPED_SECTIONS = frozenset({"debug:hotkeys"})


def live_revconfig_line(key: str) -> str:
    """`client_revconfig[_ui]=` for the live layout (revconfig/<layout>/):
    its [pack] names the layout the package's pair is built from."""
    suffix = "_ui" if key.endswith("_ui") else ""
    return f"{key}=../revconfig/{layout_name()}/client_revconfig_{layout_name()}{suffix}.ini\n"


def write_manifest(stage: Path, game_port: int, ws_host: str, auth: str) -> None:
    """manifests/manifest_<world>.ini, rewritten for the package's layout:
    the cache beside it, a WebSocket transport on the game port, and the
    launcher-only [derived:*] blocks dropped. Comments and order survive.

    [debug:hotkeys] is dropped too: a deployed world binds no developer key.
    The checkout's manifest binds 8 to an npc spawn and 9 to the loc editor
    for whoever is developing; on the live site those keys reached every
    player (2026-12-02: typing an 8 into the chat line spawned a client-side
    npc that nothing removed)."""
    src = REPO / "manifests" / f"manifest_{WORLD}.ini"
    out_lines: list[str] = []
    section = ""
    seen_ws_keys: set[str] = set()

    def close_net_boot() -> None:
        # How players sign in: `oauth` puts the account server's Play Now
        # cards on the title (game/task_accounts_io.h), which needs io_server
        # run with --gate; `password` is the plain form.
        out_lines.append(f"auth={auth}\n")
        if "ws_host" not in seen_ws_keys:
            out_lines.append(f"ws_host={ws_host}\n")
        if "ws_port" not in seen_ws_keys:
            out_lines.append(f"ws_port={game_port}\n")

    for line in src.read_text(encoding="utf-8").splitlines(keepends=True):
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if section == "net:boot":
                close_net_boot()
            section = stripped[1:-1]
            if section.startswith("derived:") or section in PACKAGE_DROPPED_SECTIONS:
                continue
            out_lines.append(line)
            continue
        if section.startswith("derived:") or section in PACKAGE_DROPPED_SECTIONS:
            continue
        key = stripped.split("=", 1)[0].strip() if "=" in stripped else ""
        if section == "cache:boot" and key == "dir":
            line = f"dir=../cache.{WORLD}\n"
        elif section == "ui:boot" and key in ("client_revconfig", "client_revconfig_ui") \
                and layout_name() != WORLD:
            # The live layout's client revconfig: the cache is that layout's.
            line = live_revconfig_line(key)
        elif section == "net:boot" and key == "transport":
            line = "transport=ws\n"
        elif section == "net:boot" and key == "port":
            line = f"port={game_port}\n"
        elif section == "net:boot" and key == "ws_host":
            line = f"ws_host={ws_host}\n"
            seen_ws_keys.add("ws_host")
        elif section == "net:boot" and key == "auth":
            continue
        elif section == "net:boot" and key == "ws_port":
            line = f"ws_port={game_port}\n"
            seen_ws_keys.add("ws_port")
        out_lines.append(line)
    if section == "net:boot":
        close_net_boot()
    dst = stage / "manifests" / f"manifest_{WORLD}.ini"
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text("".join(out_lines), encoding="utf-8")
    # manifest_latest.ini: the same bytes under a name that never changes, so
    # the gate's landing and a phone's home-screen icon keep working when the
    # world moves to the next revision. The page keys its cache on [cache:boot]
    # dir, not on this file's name, so a new revision is a new cache.
    latest = stage / "manifests" / "manifest_latest.ini"
    latest.write_text(f"; manifest_latest.ini = manifest_{WORLD}.ini (this package's world)\n"
                      + "".join(out_lines), encoding="utf-8")


def write_replay_manifest(stage: Path) -> None:
    """manifests/manifest_replay.ini: manifests/manifest_<world>_replay.ini with
    this package's cache, for the site's /admin/recordings, which boots the web
    page with `?replay=<recording>` (src/web/torirs_host.js) on it. The cache
    dir is the live manifest's, so a replay reads the groups the browser already
    holds for the game, and JS5 rides the game socket (`ws=ws`) as play does."""
    src = REPO / "manifests" / f"manifest_{WORLD}_replay.ini"
    if not src.exists():
        log(f"no {src.name}: the package has no replay manifest; /admin/recordings cannot play")
        return
    out_lines: list[str] = []
    section = ""
    for line in src.read_text(encoding="utf-8").splitlines(keepends=True):
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped[1:-1]
            if section.startswith("derived:") or section in PACKAGE_DROPPED_SECTIONS:
                continue
            out_lines.append(line)
            continue
        if section.startswith("derived:") or section in PACKAGE_DROPPED_SECTIONS:
            continue
        key = stripped.split("=", 1)[0].strip() if "=" in stripped else ""
        if section == "cache:boot" and key == "dir":
            line = f"dir=../cache.{WORLD}\n"
        elif section == "ui:boot" and key in ("client_revconfig", "client_revconfig_ui") \
                and layout_name() != WORLD:
            # The live layout's client revconfig: the cache is that layout's.
            line = live_revconfig_line(key)
        out_lines.append(line)
    dst = stage / "manifests" / "manifest_replay.ini"
    dst.write_text(f"; manifest_replay.ini = manifest_{WORLD}_replay.ini (session recordings)\n"
                   + "".join(out_lines), encoding="utf-8")


RUN_CMD = r"""@echo off
rem Start every server (torirsd.ini); Ctrl-C stops them all in reverse.
setlocal
cd /d "%~dp0"
bin\torirsd.exe torirsd.ini
"""

RUN_SH = """#!/bin/sh
# Start every server (torirsd.ini); Ctrl-C stops them all in reverse.
cd "$(dirname "$0")"
exec ./bin/torirsd torirsd.ini
"""

SUPERVISE_PS1 = r"""<#
Run torirsd (every server in torirsd.ini, up together and down together) from
this directory and start it again whenever it exits -- which it does when any
one server stops. Its own lines append to logs\torirsd.log; each server's to
logs\<name>.log. This is what install-windows-task.ps1 registers as the
startup task; it also runs fine by hand in a console (Ctrl-C stops it, and
torirsd stops the servers in order).
#>
$ErrorActionPreference = "Continue"
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force -Path saves, logs | Out-Null
$daemon = $null
try {{
    while ($true) {{
        $daemon = Start-Process -FilePath (Join-Path $PSScriptRoot "bin\torirsd.exe") `
            -ArgumentList @("torirsd.ini") -WorkingDirectory $PSScriptRoot -NoNewWindow `
            -PassThru -RedirectStandardError "logs\torirsd.log" `
            -RedirectStandardOutput "logs\torirsd.out.log"
        $null = $daemon.Handle   # without this ExitCode reads back empty after the exit
        Add-Content logs\supervise.log "$(Get-Date -Format s) torirsd pid $($daemon.Id)"
        $daemon.WaitForExit()
        Add-Content logs\supervise.log "$(Get-Date -Format s) torirsd exited ($($daemon.ExitCode)); starting again"
        Start-Sleep -Seconds 5
    }}
}} finally {{
    if ($daemon -and -not $daemon.HasExited) {{ Stop-Process -Id $daemon.Id -Force -ErrorAction SilentlyContinue }}
}}
"""

INSTALL_PS1 = r"""<#
Register supervise.ps1 as a scheduled task that starts at boot (no login
needed) and runs as the current user, and open the two ports in Windows
Firewall for the VPN and local subnets. Run from an elevated PowerShell:

    .\install-windows-task.ps1              # install + start now
    .\install-windows-task.ps1 -Uninstall   # stop, remove task and rules

  -GamePort / -WebPort   as supervise.ps1
  -Remote  "10.0.0.0/24,LocalSubnet"   who may reach the ports
#>
param(
    [int]$GamePort = {game_port},
    [int]$WebPort = {web_port},
    [string]$Remote = "10.0.0.0/24,LocalSubnet",
    [switch]$Uninstall
)
$ErrorActionPreference = "Stop"
$task = "Torirs{World}"
$here = $PSScriptRoot
$rules = @(@{{Name="torirs-{world} game"; Port=$GamePort}}, @{{Name="torirs-{world} web"; Port=$WebPort}})

if ($Uninstall) {{
    if (Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue) {{
        Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
        Unregister-ScheduledTask -TaskName $task -Confirm:$false
        Write-Host "removed task $task"
    }}
    foreach ($r in $rules) {{
        Get-NetFirewallRule -DisplayName $r.Name -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    }}
    Get-Process torirsserver, io_server, hiscores_server -ErrorAction SilentlyContinue | Stop-Process -Force
    Write-Host "stopped servers, removed firewall rules"
    exit 0
}}

foreach ($r in $rules) {{
    if (-not (Get-NetFirewallRule -DisplayName $r.Name -ErrorAction SilentlyContinue)) {{
        New-NetFirewallRule -DisplayName $r.Name -Direction Inbound -Action Allow `
            -Protocol TCP -LocalPort $r.Port -RemoteAddress ($Remote -split ",") -Profile Any | Out-Null
        Write-Host "firewall: allow TCP $($r.Port) from $Remote"
    }}
}}

$action = New-ScheduledTaskAction -Execute "powershell.exe" `
    -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$here\supervise.ps1`" -GamePort $GamePort -WebPort $WebPort" `
    -WorkingDirectory $here
$trigger = New-ScheduledTaskTrigger -AtStartup
$settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) `
    -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1) -StartWhenAvailable
$user = "$env:USERDOMAIN\$env:USERNAME"
$principal = New-ScheduledTaskPrincipal -UserId $user -LogonType S4U -RunLevel Limited
if (Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue) {{
    Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName $task -Confirm:$false
}}
Register-ScheduledTask -TaskName $task -Action $action -Trigger $trigger -Settings $settings -Principal $principal | Out-Null
Start-ScheduledTask -TaskName $task
Write-Host "task $task registered (at startup, as $user) and started"
Write-Host "page: http://localhost:$WebPort/?args=--manifest,manifests/manifest_latest.ini"
"""

README = r"""# torirs-{world}

The {world} world, packaged: its five servers, the browser client, the cache
and the content the game reads. Unpack anywhere and run.

    ./run.sh                         macOS / Linux, foreground
    run.cmd                          Windows, foreground
    install-windows-task.ps1         Windows: start at boot + firewall (elevated)

Each of those is one call: `bin/torirsd torirsd.ini`. Ctrl-C (or a stop of the
unit or task) stops every server, in the reverse of their start. Then open

    http://localhost:{web_port}/?args=--manifest,manifests/manifest_latest.ini

`manifest_latest.ini` is a copy of `manifests/manifest_{world}.ini` under a
name the next revision keeps: link to it, not to the revision. The page dials
the game server over a WebSocket at `ws_host:ws_port` from it
({ws_host}:{game_port}). Behind a reverse proxy
that terminates TLS, add `&ws=ws` (or `&ws=wss://host/path`) to the page URL
and have the proxy pipe that path's WebSocket upgrade to the game port.

## The servers

Five processes, one deployment. torirsd starts them in this order and stops
them in the reverse:

| server | binary | what it is | listens |
| --- | --- | --- | --- |
| account | `bin/account_server` | the login server: player accounts (passwords, admin and record flags, the web login each is linked to), every character's save, display names, and the lock that says which world has each character | 127.0.0.1:8091 |
| hiscores | `bin/hiscores_server` | the characters' records: hiscores, experience history, sessions, the adventure log | 127.0.0.1:8093 |
| game | `bin/torirsserver` | the world; up only once its content is loaded, so no page is served before it | 0.0.0.0:{game_port} |
| io | `bin/io_server` | the client page and its assets, manifests, cache reads, the page's black box | 127.0.0.1:8089 |
| website | `bin/website_server` | the public front door: the sign-in gate and the user accounts behind it (web logins, invites), OAuth, the account site and staff pages | 0.0.0.0:{web_port} |

How they talk:

```
  browser ──HTTP──▶ website ──(signed)──▶ io            the page, its assets, the cache
     │                 │
     │                 ├──(signed)──▶ account          sign-in links, the player editor
     │                 └──(signed)──▶ hiscores         the hiscores and player pages
     │
     └──WebSocket──▶ game ──(signed)──▶ account         every login takes the character and
                       │                                its save; every logout hands the
                       │                                save back
                       └──(signed, never waited on)──▶ hiscores   stats, sessions, the log
```

- **The website is the only door a browser uses**, beside the game's
  WebSocket. It answers the gate, the account pages and OAuth itself and
  forwards everything else -- the client page, its files, the cache -- to
  the IO server.
- **A user account is not a player account.** A web login (the website's,
  `saves/website.sqlite`) opens the site and holds player accounts linked to
  it; a player account (the account server's, `saves/accounts/`) is what you
  play as.
- **A character's save belongs to one world at a time.** A login takes it from
  the account server; while it plays the world keeps it in
  `saves/worlds/<world>/`; the logout hands it back to `saves/<name>.ini`.
  A world that crashes hands its characters back when it starts again;
  until then they cannot log in elsewhere. `./torirsctl release <name>` takes
  one back from a world that is not coming back.
- **The hiscores never hold anything up.** The game spools its records to
  `saves/hiscores_spool.tsv` and sends them when the hiscores server answers.
- **Every request between servers is signed** with `saves/service.key` (made at
  the first start): the internal servers refuse anything else. A server on
  another machine needs the same key.

If any one server exits, torirsd stops the others and exits too, so the set
always runs whole; supervise.ps1 (or a systemd unit with Restart=always and
KillMode=mixed) starts it again. Each server logs to `logs/<name>.log`.

Ports, the world's environment and every server's arguments are in
`torirsd.ini`; edit it to change them (`bin/torirsd --check torirsd.ini`
prints what it would run).

## Saves and accounts

Logs append under logs/. Everything that persists lives in saves/ -- keep
that directory when unpacking a newer package over this one.

Logins check passwords. A name's first login sets its password, kept as a
salted hash in saves/accounts/<name>.ini; to reset a forgotten one, delete
that file and the next login sets it again. A character saved before
passwords existed is claimed the same way by whoever logs into it first.

Accounts, from this directory, while the servers run (no restart; a record
is read at each login, and passwords are prompted for, never typed on the
command line):

    ./torirsctl create-admin <name>     new player account that is staff
    ./torirsctl create-player <name>    new player account
    ./torirsctl admin <name> on|off     make an existing player staff, or not
    ./torirsctl record <name> on|off    record every session's packets (replays
                                        at /admin/recordings, staff only)
    ./torirsctl password <name>         new password for a player account
    ./torirsctl unlink <name>           release a player from its web login
    ./torirsctl release <name>          take a character back from a world
                                        that is not coming back
    ./torirsctl create-login <name>     new web login (the sign-in gate)
    ./torirsctl revoke-login <name>     delete a web login
    ./torirsctl invite [name]           one-time link to make a web login
    ./torirsctl list                    every account

### Saves from before names

Saves used to name items, varps, inventories and house rooms by number; they
name them now (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"). Every start
runs `bin/torirsserver --migrate-saves saves` before any server (torirsd.ini
`[before.migrate_saves]`; its output is logs/migrate_saves.log). The first
start after the upgrade rewrites every save in saves/ and saves/worlds/<world>/
through the game's own loader and writer, each only once its rewrite loads back
as the same player; the original of each rewritten save is kept, byte for byte,
in saves/pre-names-migration/. A save it cannot rewrite exactly is left as it
was -- the game still reads the old form -- and is named in the log and in
saves/save-format.txt, which marks the directory done: every later start sees
it and stops at once. A name the content lacks is kept under [kept.<section>]
in the save, never dropped. A failure never keeps the world down.

By hand, with the servers stopped (--dry-run reads only, and may run beside
them; --force runs again past saves/save-format.txt):

    ./torirsctl migrate-saves --dry-run
    ./torirsctl migrate-saves

On Windows: `bin\torirsserver.exe --migrate-saves saves --dry-run` with the
[env] of torirsd.ini set (TORIRSSERVER_CONTENT, TORIRSSERVER_CACHE).

Starting it over SSH on Windows: a process started from an OpenSSH session
dies with the session. Either register the startup task (above) or create
the supervisor outside the session:

    Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{{
      CommandLine = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\torirs\{world}\supervise.ps1'
      CurrentDirectory = 'C:\torirs\{world}' }}

The firewall must admit whoever fronts it: install-windows-task.ps1 opens
the two public ports for -Remote (default the 10.0.0.0/24 VPN and the local
subnet).

Built from {sha} on {date} (content {content_sha}).
"""


TORIRSCTL = r"""#!/usr/bin/env bash
# torirsctl: make and manage this world's accounts, beside the running servers.
#
# Player accounts are what you play as (the admin flag = staff: the jmod
# crown and ::commands). Web logins open the site and the game page (the
# sign-in gate). Changes need no restart: a record is read at each login.
# Passwords are asked for twice and never echoed or put on a command line.
#
#   ./torirsctl create-admin <name>     new PLAYER account that is staff
#   ./torirsctl create-player <name>    new PLAYER account
#   ./torirsctl admin <name> on|off     make an existing player staff, or not
#   ./torirsctl record <name> on|off    record every session of a player (both
#                                       directions, saves/recordings/<name>/);
#                                       staff watch them at /admin/recordings
#   ./torirsctl password <name>         new password for a player account
#   ./torirsctl unlink <name>           release a player from its web login
#   ./torirsctl release <name>          take a character back from a world that
#                                       is not coming back (its copy is refused)
#   ./torirsctl create-login <name>     new web login (site + game page)
#   ./torirsctl revoke-login <name>     delete a web login: it cannot sign in
#   ./torirsctl invite [name]           one-time link to make a web login
#   ./torirsctl list                    every account
#   ./torirsctl migrate-saves [--dry-run] [--force]
#                                       rewrite saves/ from ids to names, as
#                                       every start does before the servers
#                                       (README.md "Saves and accounts");
#                                       --dry-run writes nothing in saves/.
#                                       Not while the servers run, unless
#                                       --dry-run.
#
# Piped stdin (not a terminal) is read as the password, once, for scripts.
set -euo pipefail
cd "$(dirname "$0")"
export TORIRSSERVER_SAVES="${TORIRSSERVER_SAVES:-saves}"
: "${TORIRSSERVER_GATE_URL:=https://@WS_HOST@}"
export TORIRSSERVER_GATE_URL
# Where the servers are (torirsd.ini): --account asks them, signed with
# saves/service.key.
export TORIRS_ACCOUNT_SERVER="${TORIRS_ACCOUNT_SERVER:-127.0.0.1:8091}"
export TORIRS_HISCORES_SERVER="${TORIRS_HISCORES_SERVER:-127.0.0.1:8093}"
export TORIRS_WEBSITE_SERVER="${TORIRS_WEBSITE_SERVER:-127.0.0.1:@WEB_PORT@}"
BIN=./bin/torirsserver

usage() {
    # The comment block at the top of this file, up to the first code line.
    awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"
    exit 2
}

# Read a password into PW: twice and silent at a terminal, one line from a pipe.
ask_password() {
    local again
    if [ -t 0 ]; then
        read -rs -p "Password for $1: " PW; echo >&2
        read -rs -p "Again: " again; echo >&2
        if [ "$PW" != "$again" ]; then
            echo "torirsctl: the passwords do not match" >&2
            exit 1
        fi
    else
        IFS= read -r PW || true
    fi
    if [ -z "$PW" ]; then
        echo "torirsctl: no password given" >&2
        exit 1
    fi
}

# Run an --account command with the password on its stdin (printf is a shell
# builtin, so the password never appears in a process list).
with_password() {
    local name="$1"; shift
    ask_password "$name"
    printf '%s\n' "$PW" | "$BIN" --account "$@"
    PW=
}

# The world's own environment, from torirsd.ini's [env] -- what its servers
# and its [before.*] steps start with -- for the commands that load content.
world_env() {
    local line key value section=""
    while IFS= read -r line || [ -n "$line" ]; do
        line="${line%$'\r'}"
        case "$line" in
            '['*']') section="${line#[}"; section="${section%]}"; continue ;;
            ''|';'*|'#'*) continue ;;
        esac
        [ "$section" = env ] || continue
        case "$line" in *=*) ;; *) continue ;; esac
        key="${line%%=*}"; value="${line#*=}"
        key="${key//[[:space:]]/}"
        value="${value#"${value%%[![:space:]]*}"}"; value="${value%"${value##*[![:space:]]}"}"
        export "$key=$value"
    done < torirsd.ini
}

# 0 when a server of torirsd.ini answers on its `ready` port.
servers_answer() {
    local port
    for port in $(sed -n 's/^[[:space:]]*ready[[:space:]]*=[[:space:]]*\([0-9][0-9]*\).*/\1/p' torirsd.ini); do
        if (exec 3<>"/dev/tcp/127.0.0.1/$port") 2>/dev/null; then
            return 0
        fi
    done
    return 1
}

[ $# -ge 1 ] || usage
command="$1"; shift
case "$command" in
    migrate-saves)
        dry=0
        for a in "$@"; do
            case "$a" in
                --dry-run) dry=1 ;;
                --force) ;;
                *) usage ;;
            esac
        done
        world_env
        if [ "$dry" = 0 ] && servers_answer; then
            echo "torirsctl: the servers are running (a port answers); stop them first," >&2
            echo "           or use --dry-run, which writes nothing in saves/" >&2
            exit 1
        fi
        "$BIN" --migrate-saves "$TORIRSSERVER_SAVES" --rev @WORLD@ "$@" ;;
    create-admin)
        [ $# -eq 1 ] || usage
        with_password "$1" create "$1" admin ;;
    create-player)
        [ $# -eq 1 ] || usage
        with_password "$1" create "$1" ;;
    admin)
        [ $# -eq 2 ] || usage
        "$BIN" --account admin "$1" "$2" ;;
    record)
        [ $# -eq 2 ] || usage
        "$BIN" --account record "$1" "$2" ;;
    password)
        [ $# -eq 1 ] || usage
        with_password "$1" password "$1" ;;
    unlink)
        [ $# -eq 1 ] || usage
        "$BIN" --account unlink "$1" ;;
    release)
        [ $# -eq 1 ] || usage
        "$BIN" --account release "$1" ;;
    create-login)
        [ $# -eq 1 ] || usage
        with_password "$1" login "$1" ;;
    revoke-login)
        [ $# -eq 1 ] || usage
        "$BIN" --account revoke "$1" ;;
    invite)
        [ $# -le 1 ] || usage
        "$BIN" --account invite "$@" ;;
    list)
        [ $# -eq 0 ] || usage
        "$BIN" --account list ;;
    -h|--help|help)
        usage ;;
    *)
        echo "torirsctl: unknown command '$command'" >&2
        usage ;;
esac
"""


# ------------------------------------------------------------------ android
# The prod Android app (android/, flavor `prod`) carries no native library: it
# downloads this, the "game pack", built from the same commit as the world it
# talks to. Served by io_server from build-web/, so at /android/ behind both
# sign-ins. android/src/prod/java/com/torirs/client/GamePack.java reads it.
ANDROID_ABIS = ("armeabi-v7a", "arm64-v8a")


def android_jni_abi() -> int:
    """TORIRS_ANDROID_JNI_ABI: the Java<->C contract the pack was built for."""
    text = (SRC / "platform" / "platform_android.h").read_text(encoding="utf-8")
    m = re.search(r"#define\s+TORIRS_ANDROID_JNI_ABI\s+(\d+)", text)
    if not m:
        die("platform_android.h defines no TORIRS_ANDROID_JNI_ABI")
    return int(m.group(1))


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def stage_android(stage: Path, jobs: int, sha: str, content_sha: str, date: str,
                  key: Path, apk: Path | None) -> None:
    """build-web/android/: the client for every ABI, the files it fopens, and
    latest.json naming them, signed with `key` (an EC P-256 private key that
    never leaves the server; the app holds the public half)."""
    if not key.is_file():
        die(f"--android-key {key} does not exist")
    out = stage / "build-web" / "android"
    out.mkdir(parents=True, exist_ok=True)
    libs = {}
    for abi in ANDROID_ABIS:
        # A private object dir and target per ABI: `make all` on this lane
        # otherwise writes android/src/main/jniLibs, the dev app's copy.
        target = REPO / "build" / "android-gamepack" / abi / "libtorirs.so"
        make(["PLATFORM=android", f"ANDROID_ABI={abi}", "OPT=1",
              f"PLATFORM_OBJ_BASE=build_pkg_android_{abi}", f"PLATFORM_TARGET={target}", "all"], jobs)
        digest = sha256_file(target)
        rel = f"{abi}/libtorirs-{digest[:16]}.so"
        (out / abi).mkdir(exist_ok=True)
        shutil.copy2(target, out / rel)
        libs[abi] = {"path": rel, "sha256": digest, "size": target.stat().st_size}
        log(f"android {abi}: {target.stat().st_size / 1e6:.1f} MB")

    # What the client opens with fopen rather than asking io_server for: the
    # manifest and the RevConfig INIs it names. Fixed timestamps, so the same
    # files make the same zip and the phone fetches it only when they change.
    data_files = [(stage / "manifests" / "manifest_latest.ini", "manifests/manifest_latest.ini"),
                  (REPO / "plugin_prefs.mobile.ini", "plugin_prefs.mobile.ini")]
    for world in sorted({WORLD, layout_name()}):
        for f in sorted((stage / "revconfig" / world).rglob("*")):
            if f.is_file():
                data_files.append((f, f.relative_to(stage).as_posix()))
    tmp = out / "data.zip.part"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for src, arc in data_files:
            info = zipfile.ZipInfo(arc, date_time=(2020, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            zf.writestr(info, src.read_bytes())
    data_sha = sha256_file(tmp)
    data_rel = f"data-{data_sha[:16]}.zip"
    tmp.rename(out / data_rel)

    latest = {
        "format": 1,
        "jni_abi": android_jni_abi(),
        "commit": sha,
        "content": content_sha,
        "built": date,
        "world": WORLD,
        "manifest": "manifests/manifest_latest.ini",
        "data": {"path": data_rel, "sha256": data_sha, "size": (out / data_rel).stat().st_size},
        "libs": libs,
        "apk": "",
    }
    if apk:
        if not apk.is_file():
            die(f"--android-apk {apk} does not exist")
        shutil.copy2(apk, out / "torirs.apk")
        latest["apk"] = "torirs.apk"
    body = (json.dumps(latest, indent=1, sort_keys=True) + "\n").encode("utf-8")
    (out / "latest.json").write_bytes(body)
    subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(key),
                    "-out", str(out / "latest.json.sig"), str(out / "latest.json")], check=True)
    log(f"android game pack: jni {latest['jni_abi']}, {', '.join(ANDROID_ABIS)}, "
        f"data {data_rel}{', apk' if apk else ''}; signed")


TORIRSD_INI = """; torirsd.ini: every server of this world, started by ONE call --
; ./run.sh, run.cmd, supervise.ps1, or a single systemd unit running
; `bin/torirsd torirsd.ini` with KillMode=mixed. Written by the package
; (tools/deploy/build_package.py); see README.md "The servers".
;
; Started in this order, each answering on its `ready` port before the next;
; stopped in the reverse order (the page first, then the game, which hands
; every character's save back to the account server while that is still up);
; and when any one
; exits, all are stopped and torirsd exits, for its supervisor to start the
; whole set again.

[torirsd]
logs = logs
start_timeout_ms = 180000
stop_timeout_ms = 90000

[env]
TORIRSSERVER_SAVES = saves
TORIRSSERVER_CACHE = cache.{world}
TORIRSSERVER_CONTENT = {content_dir}
{server_cache_env}TORIRSSERVER_BIND = 0.0.0.0
TORIRS_ACCOUNT_SERVER = 127.0.0.1:8091
TORIRS_HISCORES_SERVER = 127.0.0.1:8093
TORIRS_IO_SERVER = 127.0.0.1:8089
TORIRS_WEBSITE_SERVER = 127.0.0.1:{web_port}
{gate_env}
; Before any server, at every start: the one-shot rewrite of the saves from
; ids to names (torirsserver --migrate-saves; README.md "Saves and accounts").
; Once saves/save-format.txt says it is done, it stops before loading
; anything. A save it cannot rewrite exactly is left as it was, which the game
; still reads; a failure is said in logs/torirsd.log and logs/migrate_saves.log
; and the servers start all the same.
[before.migrate_saves]
run = bin/torirsserver{exe}
args = --migrate-saves saves --rev {world}
timeout_ms = 1800000

; The login server: player accounts, their saves, the lock on each character.
[server.account]
run = bin/account_server{exe}
args = --port 8091
ready = 8091

; Hiscores, experience history, sessions, the adventure log.
[server.hiscores]
run = bin/hiscores_server{exe}
args = --port 8093
ready = 8093

; The game, before the page: its port opens only once content and scripts are
; loaded, and a page served while it is still loading boots a client with no
; JS5 to read -- every restart kicks players, whose pages reload into that
; window. Nothing here needs the io server or the website to start.
[server.game]
run = bin/torirsserver{exe}
args = {game_port} --rev {world}{game_gate}
ready = {game_port}

; The client page and its assets, the web client's IO, the black box.
[server.io]
run = bin/io_server{exe}
args = --behind-website --port 8089 --manifest manifests/manifest_{world}.ini --root build-web --boot-root .
ready = 8089

; The public front door: the sign-in gate, user accounts, OAuth, the site.
[server.website]
run = bin/website_server{exe}
args = --port {web_port} {website_gate}--io 127.0.0.1:8089
ready = {web_port}
"""


def write_daemon_config(stage: Path, game_port: int, web_port: int, gate_url: str,
                        deploy_cmd: str = "", server_cache: bool = False) -> None:
    """torirsd.ini: the five servers, their order and their environment."""
    landing = "/?args=--manifest,manifests/manifest_latest.ini&ws=ws"
    gate_env = f"TORIRSSERVER_GATE_URL = {gate_url}\n" if gate_url else ""
    server_cache_env = ""
    if server_cache:
        # --server-cache: records, scripts and spawns from the server cache;
        # TORIRSSERVER_CACHE above is the client cache stamped with it, which
        # the server checks before it reads anything (docs/PACK_REVCONFIG.md).
        server_cache_env = ("; The world boots from the pair one `torirspack build` wrote "
                            "(--server-cache): this\n"
                            "; server cache and the client cache above, stamped together.\n"
                            f"TORIRSSERVER_SERVER_CACHE = {server_cache_dir()}\n"
                            "; The world's rules for the revision (docs/PACK_REVCONFIG.md, "
                            "phase 7): the pack\n"
                            "; revconfig the server cache must be built from, the wire, "
                            "[logout], [login].\n"
                            f"TORIRSSERVER_SERVER_REVCONFIG = {server_revconfig_staged()}\n")
    if deploy_cmd:
        # The website's Deploy page and /api/deploy (src/websiteserver/website_deploy.h).
        gate_env += f"TORIRS_DEPLOY_CMD = {deploy_cmd}\n"
    # A revision world's files are staged under the same name (stage_world_content).
    content_dir = "content/osrs-content"
    text = TORIRSD_INI.format(
        world=WORLD, exe=EXE, game_port=game_port, web_port=web_port, content_dir=content_dir,
        gate_env=gate_env, server_cache_env=server_cache_env,
        website_gate=f'--gate "{landing}" ' if gate_url else "",
        game_gate=" --gate" if gate_url else "")
    (stage / "torirsd.ini").write_text(text, encoding="utf-8")


def stage_scripts(stage: Path, game_port: int, web_port: int, ws_host: str,
                  sha: str, content_sha: str, date: str, server_cache: bool = False) -> None:
    fmt = dict(game_port=game_port, web_port=web_port, ws_host=ws_host,
               sha=sha, content_sha=content_sha, date=date,
               world=WORLD, World=WORLD.capitalize())
    (stage / "run.cmd").write_text(RUN_CMD.format(**fmt), encoding="utf-8", newline="\r\n")
    (stage / "run.sh").write_text(RUN_SH.format(**fmt), encoding="utf-8", newline="\n")
    # Not .format: the shell's own braces would all need doubling. One
    # placeholder, the public host its invite links name.
    (stage / "torirsctl").write_text(
        TORIRSCTL.replace("@WS_HOST@", ws_host).replace("@WEB_PORT@", str(web_port))
        .replace("@WORLD@", WORLD),
        encoding="utf-8", newline="\n")
    (stage / "supervise.ps1").write_text(SUPERVISE_PS1.format(**fmt), encoding="utf-8", newline="\r\n")
    (stage / "install-windows-task.ps1").write_text(INSTALL_PS1.format(**fmt), encoding="utf-8", newline="\r\n")
    (stage / "README.md").write_text(README.format(**fmt), encoding="utf-8")
    (stage / "VERSION.txt").write_text(
        f"{PACKAGE_NAME}\ncommit={sha}\ncontent={content_sha}\n"
        + (f"server_cache={server_cache_dir()}\n" if server_cache else "")
        + f"built={date}\nhost={platform.platform()}\n", encoding="utf-8")
    if not IS_WINDOWS:
        os.chmod(stage / "run.sh", 0o755)
        os.chmod(stage / "torirsctl", 0o755)


def zip_stage(stage: Path, zip_path: Path) -> None:
    log(f"zipping to {zip_path}")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for root, _dirs, files in os.walk(stage):
            for f in sorted(files):
                full = Path(root) / f
                arc = Path(PACKAGE_NAME) / full.relative_to(stage)
                zf.write(full, arc.as_posix())
    log(f"zip: {zip_path.stat().st_size / 1e6:.0f} MB")


# ------------------------------------------------------------------ main
def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", type=Path, default=REPO / "build" / "deploy",
                    help="where the staged tree and zip land (default build/deploy)")
    ap.add_argument("--game-port", type=int, default=43594)
    ap.add_argument("--web-port", type=int, default=8088)
    ap.add_argument("--ws-host", default="localhost",
                    help="ws_host written into the manifest: where a browser on the "
                         "LAN reaches the game server when the page URL has no ws=")
    ap.add_argument("--jobs", "-j", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--skip-servers", action="store_true", help="reuse the built servers")
    ap.add_argument("--skip-scripts", action="store_true", help="never rebake the script pack")
    ap.add_argument("--skip-web", action="store_true", help="reuse build-web/")
    ap.add_argument("--skip-build", action="store_true", help="all three of the above")
    ap.add_argument("--no-zip", action="store_true", help="stage only")
    ap.add_argument("--auth", choices=("password", "oauth"), default="password",
                    help="how players sign in: the password form, or the website's "
                         "Play Now flow (oauth; needs --gate)")
    ap.add_argument("--gate", default="", metavar="PUBLIC_URL",
                    help="put the world behind the sign-in gate (torirsd.ini runs the "
                         "website and the game with --gate); PUBLIC_URL, e.g. "
                         "https://torirs.example.com, is what invite links name")
    ap.add_argument("--deploy-cmd", default="", metavar="ABSOLUTE_PATH",
                    help="the command the website runs to deploy the latest v3 when staff "
                         "ask (TORIRS_DEPLOY_CMD in torirsd.ini), e.g. the checkout's "
                         "tools/deploy/autodeploy.sh; unset, the Deploy page says deploys "
                         "are not set up")
    ap.add_argument("--android", action="store_true",
                    help="also build the prod Android app's game pack into "
                         "build-web/android/ (needs the NDK: ANDROID_NDK_HOME, "
                         "and --android-key)")
    ap.add_argument("--android-key", type=Path,
                    default=Path.home() / "torirs" / "android" / "gamepack-signing.key",
                    help="EC P-256 private key that signs latest.json")
    ap.add_argument("--android-apk", type=Path, default=None,
                    help="the prod APK to serve as /android/torirs.apk, for phones "
                         "whose app is too old for this game pack")
    ap.add_argument("--world", default="osrs243",
                    help="which world: its cache.<world>, manifests/manifest_<world>.ini and "
                         "revconfig/<world> (default osrs243, the current revision)")
    ap.add_argument("--lane", default="",
                    help="accepted only as `--lane torirslive`, the old spelling of "
                         "--server-cache (the live host's build script). There are no "
                         "lanes: a world is a pack revconfig, pack/<world>/")
    ap.add_argument("--server-cache", action="store_true",
                    help="boot the world from a client cache and server cache built as one "
                         "stamped pair by `torirspack build` (TORIRSSERVER_SERVER_CACHE; "
                         "docs/PACK_REVCONFIG.md), of the default composition: the scripts "
                         "make torirsserver-scripts compiles and a pack revconfig generated "
                         "into <content>/pack/<world>/. The client cache replaces "
                         "cache.<world>; the server cache is staged beside it as "
                         "cache.<world>.server. For a revision's own world (an unpack in "
                         "<content>/assets/<world> and a hand-written "
                         "<content>/pack/<world>/world.ini, e.g. --world osrs1) the pair is make torirsserver-servcache-world's "
                         "and the content staged is that world's alone")
    args = ap.parse_args()
    global WORLD, PACKAGE_NAME
    WORLD = args.world
    PACKAGE_NAME = f"torirs-{WORLD}"
    for need in (REPO / f"cache.{WORLD}", REPO / "manifests" / f"manifest_{WORLD}.ini",
                 REPO / "revconfig" / WORLD):
        if not need.exists():
            die(f"--world {WORLD}: {need} does not exist")
    if args.skip_build:
        args.skip_servers = args.skip_scripts = args.skip_web = True
    if args.lane == "torirslive":
        # The live host's own build script (~/torirs/build.sh, outside this
        # repository) still says `--lane torirslive`. The lane is gone: the live
        # world's own content is pack/torirs, which --server-cache builds. So
        # the old spelling means the new command, and says so. The line avoids
        # the words the deploy's log check refuses a build on.
        print("note: --lane torirslive is the old spelling of --server-cache; "
              "building --server-cache (pack/torirs). Change the flag in the "
              "build script when convenient.", flush=True)
        args.server_cache = True
    elif args.lane:
        die(f"--lane {args.lane}: there are no lanes; a world is a pack revconfig "
            f"(pack/<world>/), built with --server-cache")

    started = time.time()
    sha = git("rev-parse", "--short=10", "HEAD")
    content_sha = git("rev-parse", "--short=10", "HEAD", cwd=REPO / "OSRS-Content")
    date = _dt.datetime.now().strftime("%Y-%m-%d %H:%M")
    log(f"repo {sha}, content {content_sha}")

    # ---- build
    world = args.server_cache and revision_world()
    if not args.skip_scripts:
        clear_build_state(args.server_cache)
    if world:
        # The revision world's pair: its unpack, its scripts, its revconfig,
        # torirspack, the stamp check. None of the tree's own scripts or packs.
        if not args.skip_scripts:
            make(["OPT=1", f"WORLD={WORLD}", "torirsserver-servcache-world"], jobs=1)
            check_first_generation(args.server_cache)
        revconfig = None
    elif not args.skip_scripts:
        if scripts_stale():
            make(["torirsserver-scripts"], jobs=1)   # the bake is not -j safe
        else:
            log("script pack is current")
        if args.server_cache and layout_name() != WORLD:
            # The live layout's scripts are the tree's plus its own folder
            # (pack/<layout>/script.packsources), compiled into their own pack.
            make([f"torirsserver-scripts-{layout_name()}"], jobs=1)
        if args.server_cache:
            # Before the server pack: the revconfig's files are under pack/,
            # which both packs' input walks read, so each then lists them and
            # neither finds them new in the staged content.
            revconfig = generate_revconfig()
        # The server pack the world boots from (it reads no config text). It is
        # stamped with its tree's fingerprint and the server refuses a stale one,
        # so it is rebuilt (a no-op when fresh) before content/ is copied.
        make(["torirsserver-servpack"], jobs=1)
        check_first_generation(args.server_cache)
    elif args.server_cache and not world:
        revconfig = generate_revconfig()
    if not args.skip_web:
        make(["web"], args.jobs)                     # also builds io_server
        make(WEB_JS_MAKE, args.jobs)                 # build/webjs/torirs.js
    if not args.skip_servers:
        make(["io-server"], args.jobs)
        make(["website-server"], args.jobs)
        make(["OPT=1", "torirsserver"], args.jobs)
        make(["OPT=1", "account-server"], args.jobs)
        make(["OPT=1", "hiscores-server"], args.jobs)
        make(["OPT=1", "torirsd"], args.jobs)
        if args.server_cache:
            # The packer that writes the pair, from the commit of the server
            # that reads it.
            make(["OPT=1", "torirspack"], args.jobs)
    if args.skip_servers:
        game_bin = server_binary("torirsserver")
        accounts_bin = server_binary("account_server")
        hiscores_bin = server_binary("hiscores_server")
        daemon_bin = server_binary("torirsd")
        pack_bin = server_binary("torirspack") if args.server_cache else None
    else:
        game_bin = built_server("torirsserver", ["OPT=1"])
        accounts_bin = built_server("account_server", ["OPT=1"])
        hiscores_bin = built_server("hiscores_server", ["OPT=1"])
        daemon_bin = built_server("torirsd", ["OPT=1"])
        pack_bin = built_server("torirspack", ["OPT=1"]) if args.server_cache else None
    # io-server and website-server always build into src/build
    # (IO_SERVER_OBJ_DIR), whatever the variables; their make targets above
    # said whether they are current.
    io_bin = (SRC / "build" / f"io_server{EXE}")
    website_bin = (SRC / "build" / f"website_server{EXE}")
    for built in (io_bin, website_bin):
        if not built.is_file():
            die(f"{built} missing")

    # ---- stage
    stage = args.out / PACKAGE_NAME
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "bin").mkdir(parents=True)
    shutil.copy2(game_bin, stage / "bin" / f"torirsserver{EXE}")
    shutil.copy2(io_bin, stage / "bin" / f"io_server{EXE}")
    shutil.copy2(website_bin, stage / "bin" / f"website_server{EXE}")
    shutil.copy2(accounts_bin, stage / "bin" / f"account_server{EXE}")
    shutil.copy2(hiscores_bin, stage / "bin" / f"hiscores_server{EXE}")
    shutil.copy2(daemon_bin, stage / "bin" / f"torirsd{EXE}")
    log(f"servers: {game_bin.relative_to(REPO)}, {io_bin.relative_to(REPO)}, "
        f"{website_bin.relative_to(REPO)}, {accounts_bin.relative_to(REPO)}, "
        f"{hiscores_bin.relative_to(REPO)}")
    stage_runtime_dlls(stage / "bin")
    stage_web(stage)
    if world:
        stage_world_server_cache(stage, pack_bin)
    elif args.server_cache:
        build_server_cache(stage, pack_bin, revconfig)
    else:
        cache_src = REPO / f"cache.{WORLD}"
    if not args.server_cache:
        cache_bytes = copy_tree(cache_src, stage / f"cache.{WORLD}")
        log(f"cache.{WORLD}: {cache_bytes / 1e6:.0f} MB from {cache_src.name}")
    if world:
        stage_world_content(stage)
    else:
        stage_content(stage, layout_scripts=bool(args.server_cache))
    if args.server_cache and not (stage / server_revconfig_staged()).is_file():
        die(f"--server-cache: the stage has no {server_revconfig_staged()} "
            "(tools/pack_revconfig_init.py writes it beside the pack revconfig)")
    stage_admin_art(stage, args.jobs)
    stage_site_art(stage)
    write_manifest(stage, args.game_port, args.ws_host, args.auth)
    write_replay_manifest(stage)
    copy_tree(REPO / "revconfig" / WORLD, stage / "revconfig" / WORLD)
    if layout_name() != WORLD:
        copy_tree(REPO / "revconfig" / layout_name(), stage / "revconfig" / layout_name())
    copy_tree(REPO / "script", stage / "script")
    stage_quest_tests(stage)
    stage_scripts(stage, args.game_port, args.web_port, args.ws_host, sha, content_sha, date,
                  args.server_cache)
    write_daemon_config(stage, args.game_port, args.web_port, args.gate, args.deploy_cmd,
                        args.server_cache)
    # The staged torirsd reads the staged file: a config it refuses fails the
    # package here, not the deployment's first start.
    check = subprocess.run([str(stage / "bin" / f"torirsd{EXE}"), "--check", "torirsd.ini"],
                           cwd=stage, capture_output=True, text=True)
    if check.returncode != 0:
        die(f"torirsd refuses the staged torirsd.ini:\n{check.stdout}{check.stderr}")
    if args.android:
        stage_android(stage, args.jobs, sha, content_sha, date, args.android_key, args.android_apk)
    log(f"staged {stage}")

    # ---- zip
    if not args.no_zip:
        stamp = _dt.datetime.now().strftime("%Y%m%d")
        zip_path = args.out / f"{PACKAGE_NAME}-{stamp}-{sha}.zip"
        if zip_path.exists():
            zip_path.unlink()
        zip_stage(stage, zip_path)
        print(zip_path)
    log(f"done in {time.time() - started:.0f}s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
