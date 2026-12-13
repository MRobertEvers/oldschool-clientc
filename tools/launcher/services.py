"""Which long-lived processes a run starts, and how to start each one.

A profile DECLARES its services by name, in start order:

    [profile]
    services=torirsserver, io_server, js5_server

    [service:io_server]
    port=8088
    root=build-web

Declared rather than inferred, so that reading the profile tells you the whole
process set — no rule elsewhere to know, and no surprise process appearing
because a manifest field changed somewhere else.

What the launcher will NOT do is let an omission become a mystery at runtime. A
`client=web` run with no io_server declared cannot work, and the failure would
otherwise arrive as a browser tab that never loads. So the declaration is
checked against what the frontend actually needs, and a missing one is named
before anything starts — see required_services().
"""

import os
import re
import sys

# Ports that are conventions rather than settings. Each is overridable in the
# service's own section; these are the defaults the rest of the tree assumes.
DEFAULT_GAME_PORT = "43594"
DEFAULT_JS5_PORT = "43595"
DEFAULT_WEB_PORT = "8088"
DEFAULT_JAV_PORT = "8080"
DEFAULT_MAPED_PORT = "43610"

# The server-side binaries are built at OPT=1 into src/build_opt (the path
# run-live.sh defaults TORIRS_MOCK_BIN to). io_server is the exception: the
# makefile pins every flavor variable off for it, so it is always src/build.
SERVER_OBJDIR = "build_opt"
IO_SERVER_OBJDIR = "build"


def server_objdir():
    """The objdir the native servers are linked into on THIS host.

    build_opt is the macOS and Linux one (OPT=1 over PLATFORM_OBJ_BASE=build).
    On Windows `native` is win64 (src/platform/platform.mk), so the servers
    land in build_win64_opt -- and a build_opt path there names a file that
    never exists.
    """
    return "build_win64_opt" if os.name == "nt" else SERVER_OBJDIR


# The makefile targets that link a server binary, and the binary's name in the
# objdir. What a run is about to rewrite, so it can stop whatever is running it
# first (a running .exe cannot be replaced on Windows).
_TARGET_BINARY = {
    "torirsserver": "torirsserver",
    "js5-server": "js5_server",
    "torirsmaped": "torirsmaped",
}


def target_outputs(target):
    """The binaries a build of makefile target `target` links, as makefile
    paths (no .exe). Empty for a target that links no server binary."""
    if target == "io-server":
        return ["src/%s/io_server" % IO_SERVER_OBJDIR]
    name = _TARGET_BINARY.get(target)
    if not name:
        return []
    return ["src/%s/%s" % (server_objdir(), name)]


def _server_candidates(name):
    """This host's objdir first, then the others a binary has been in."""
    out = []
    for objdir in (server_objdir(), SERVER_OBJDIR, "build"):
        path = "src/%s/%s" % (objdir, name)
        if path not in out:
            out.append(path)
    return tuple(out)

SERVICE_NAMES = (
    "torirsserver", "io_server", "js5_server", "javconfig", "torirsmaped")


class Service:
    """One supervised process.

    `ready` is a (kind, target) spec rather than a callable so a plan can be
    written to disk and still describe how to re-check the service later:
      ("tcp", port)     the port accepts a connection
      ("http", url)     the URL answers
      (None, None)      nothing to wait for

    `incremental` says `build_target` is a file rule that relinks only when an
    input changed, so it is safe -- and required -- to make it on every run.
    Building only a MISSING binary ran an osrs239 web world on a server from
    the day before its script pack: the first new opcode the pack used
    (obj_ironman_blocked, in every ground-obj Take) aborted the script, and
    nothing on the floor could be picked up (2026-10-17). A target whose
    recipe relinks unconditionally stays build-if-missing.
    """

    def __init__(self, name, argv, build_target=None, binary_candidates=(),
                 port=None, ready=(None, None), description="",
                 incremental=False):
        self.name = name
        self.argv = argv
        self.build_target = build_target
        self.incremental = incremental
        self.binary_candidates = binary_candidates
        self.port = port
        self.ready = ready
        self.description = description

    def to_json(self):
        return {
            "name": self.name,
            "argv": self.argv,
            "port": self.port,
            "ready_kind": self.ready[0],
            "ready_target": self.ready[1],
            "description": self.description,
        }


def built_binary(repo_root, candidate):
    """The built file for a makefile target path, or None if it is not there.

    The makefile names its targets without a suffix and the linker adds one, so
    `src/build/io_server` is `src/build/io_server.exe` on Windows. Asking for
    the bare name there is asking for a file that never exists -- which reads
    as "not built yet" every single time, and had the launcher relink a current
    io_server before every web run.

    Returns the path as it exists on disk, so a caller can stat it. What goes
    in argv stays the bare name: CreateProcess appends the suffix itself, and
    the two Unix lanes have no suffix to append.
    """
    path = os.path.join(repo_root, candidate)
    for full in (path, path + ".exe"):
        if os.path.isfile(full) and os.access(full, os.X_OK):
            return full
    return None


def _first_existing(repo_root, candidates):
    for candidate in candidates:
        if built_binary(repo_root, candidate):
            return candidate
    return candidates[0] if candidates else None


# ------------------------------------------------------------- builders
def _build_torirsserver(config, context):
    candidates = _server_candidates("torirsserver")
    binary = _first_existing(context["repo_root"], candidates)
    port = config.get("port") or _default_game_port(context)
    argv = ["./" + binary, str(port)]
    rev = config.get("rev") or context["manifest"].rev
    if rev:
        argv += ["--rev", rev]
    # A launcher profile is a local run, so development mode: any password
    # logs in (src/torirsserver/torirs_server_auth.h). A profile testing the
    # check itself says `dev=0`.
    if str(config.get("dev", "1")).strip().lower() not in ("0", "no", "off", "false"):
        argv.append("--dev")
    return Service(
        name="torirsserver",
        argv=argv,
        build_target="torirsserver",
        incremental=True,
        binary_candidates=candidates,
        port=str(port),
        # NOT a port probe. This server binds early to fail fast on a port
        # conflict, then spends ~10s loading scripts, db tables and content —
        # and can still refuse to run at the end of it (a stale script pack is
        # the common one). A connect during that window succeeds against a
        # server that is not serving and may never serve, which is exactly the
        # false "up" this replaces. It prints this line when it is genuinely
        # ready, so that is what we wait for.
        ready=("log", "listening on"),
        description="game world + JS5 on one socket (first byte picks)",
    )


def _default_game_port(context):
    """The port a game server should bind when the profile names none.

    An EMBED manifest's `[net:boot] port=` is a placeholder for a transport
    that never binds, so it must not be taken literally once a frontend that
    cannot embed has forced a real server to exist.
    """
    manifest = context["manifest"]
    transport = (manifest.transport or "").strip()
    if transport in ("tcp", "ws") and manifest.net_port:
        return manifest.net_port
    return DEFAULT_GAME_PORT


def _build_io_server(config, context):
    candidates = ("src/%s/io_server" % IO_SERVER_OBJDIR,)
    binary = _first_existing(context["repo_root"], candidates)
    port = config.get("port") or DEFAULT_WEB_PORT
    root = config.get("root") or "build-web"
    argv = [
        "./" + binary,
        "--manifest", context["manifest_path"],
        "--root", root,
        "--port", str(port),
    ]
    if config.get("boot_root"):
        argv += ["--boot-root", config["boot_root"]]
    # The map editor's web lane: /maped/ proxied to the torirsmaped daemon on
    # this machine (the page's only link to it; src/ioserver/io_maped_proxy.c).
    if config.get("maped_port"):
        argv += ["--maped-port", str(config["maped_port"])]
    return Service(
        name="io_server",
        argv=argv,
        build_target="io-server",
        incremental=True,
        binary_candidates=candidates,
        port=str(port),
        ready=("http", "http://127.0.0.1:%s/" % port),
        description="serves %s, POST /io cache reads, GET /boot/" % root,
    )


def _build_js5_server(config, context):
    candidates = _server_candidates("js5_server")
    binary = _first_existing(context["repo_root"], candidates)
    port = config.get("port") or DEFAULT_JS5_PORT
    cache = config.get("cache") or context["manifest"].cache_dir
    revision = config.get("revision") or context["manifest"].revision
    argv = ["./" + binary, "--cache", cache, "--port", str(port)]
    if revision:
        argv += ["--revision", str(revision)]
    return Service(
        name="js5_server",
        argv=argv,
        build_target="js5-server",
        binary_candidates=candidates,
        port=str(port),
        ready=("tcp", str(port)),
        description="cache over raw TCP or WebSocket (byte-sniffed)",
    )


def _build_javconfig(config, context):
    manifest = context["manifest"]
    port = config.get("port") or DEFAULT_JAV_PORT
    cachedir = config.get("cachedir") or os.path.expanduser(
        "~/jagexcache/torirs-%s" % (manifest.rev or "osrs243"))
    argv = [
        "python3", "tools/torirs_javconfig.py",
        "--host", config.get("host") or "127.0.0.1",
        "--port", str(port),
        "--revision", str(config.get("revision")
                         or manifest.ini.get("net:boot", "client_version")
                         or "239"),
        "--world-id", str(config.get("world_id") or "1"),
        "--environment", str(config.get("environment") or "0"),
        "--cachedir", cachedir,
    ]
    return Service(
        name="javconfig",
        argv=argv,
        port=str(port),
        ready=("http", "http://127.0.0.1:%s/jav_config.ws" % port),
        description="RuneLite reads codebase from here; file:// is refused",
    )


def _build_torirsmaped(config, context):
    manifest = context["manifest"]
    candidates = _server_candidates("torirsmaped")
    binary = _first_existing(context["repo_root"], candidates)
    port = config.get("port") or manifest.editor_port or DEFAULT_MAPED_PORT
    content = (config.get("content_dir") or manifest.editor_content_dir
               or "OSRS-Content/osrs-content")
    repo_dir = config.get("repo_root") or manifest.editor_repo_root or "."
    argv = [
        "./" + binary, str(port),
        "--content-dir", content,
        "--repo-root", repo_dir,
    ]
    # A profile's own live dir (BUILD and Submit write into it): a daemon
    # over the bare tree. Without one the daemon is an editor SESSION on the
    # revconfig below (docs/MAPED_SESSIONS.md): its folder under
    # build/sessions/, its own ports, its game server at open.
    live_dir = config.get("live_dir")
    if live_dir:
        argv += ["--live-dir", live_dir]
    # The world the daemon edits (editor/editor_alloc.h): the profile's, else
    # the [pack] revconfig of the manifest's client revconfig -- the same name
    # the window that dials this daemon gives Editor_AllocSetPackRevconfig.
    # Without it the daemon has no world and writes a world's records into
    # the labelled revision's files while the window shows the world's.
    pack_revconfig = config.get("pack_revconfig") or manifest.pack_revconfig
    world = re.match(r"^pack_revconfig_([a-z][a-z0-9_]*)\.ini$", pack_revconfig or "")
    if world and not live_dir:
        argv += ["--revconfig", world.group(1)]
    elif pack_revconfig:
        argv += ["--pack-revconfig", pack_revconfig]
    else:
        _warn_no_world(manifest, context["profile"].world_path,
                       context["repo_root"])
    return Service(
        name="torirsmaped",
        argv=argv,
        build_target="torirsmaped",
        binary_candidates=candidates,
        port=str(port),
        ready=("tcp", str(port)),
        description="map-editor daemon owning the content tree",
    )


def _warn_no_world(manifest, world_path, repo_root):
    """One line saying the daemon starts with no world, and why.

    It names the manifest as authored (`world_path`), not a generated copy
    of it: that is the file to go and edit.

    Not an error: a client revconfig with no `[pack]` (osrs242's) is one
    whose own client has no world either, so the two still agree. But no
    value is invented for it, and the line names the file to give one."""
    def shown(path):
        return os.path.relpath(path, repo_root).replace(os.sep, "/")

    client_revconfig = manifest.client_revconfig
    if not client_revconfig:
        why = "it names no [ui:boot] client_revconfig"
    elif not os.path.isfile(client_revconfig):
        why = "its client revconfig %s does not exist" % shown(client_revconfig)
    else:
        why = "its client revconfig %s has no [pack] revconfig" % shown(
            client_revconfig)
    print("launch: warning: torirsmaped starts with no world "
          "(no --pack-revconfig): %s: %s"
          % (shown(world_path), why), file=sys.stderr)


BUILDERS = {
    "torirsserver": _build_torirsserver,
    "io_server": _build_io_server,
    "js5_server": _build_js5_server,
    "javconfig": _build_javconfig,
    "torirsmaped": _build_torirsmaped,
}


# ------------------------------------------------------------ validation
def required_services(profile, manifest, client=None):
    """Services without which this frontend structurally cannot run.

    `client` is the EFFECTIVE frontend -- what this run resolved to, which is
    not always what the profile declares: `./launch run rs289lc --client web`
    is a native profile being run in a browser. Reading profile.client here
    instead let that override past the check entirely, and a `--client web` run
    of a profile with no io_server started nothing, said "services up", and
    handed over a URL nothing was serving.

    Deliberately a SHORT list. A declared service is the only thing that gets
    started; this exists so a true impossibility is reported as a sentence
    before anything starts, rather than as a browser tab that never loads.

    A game server is NOT on this list even when the manifest states
    transport=tcp, because dialling a server somebody else runs is an ordinary
    setup here — LostCity for rs254lc. Requiring
    one would refuse to launch a configuration that works. That case is an
    advisory instead; see advisory_services().
    """
    client = client or profile.client
    required = {}
    if client in ("web", "web-idb"):
        required["io_server"] = (
            "client=%s has nothing else to serve the page from" % client)
    return required


def advisory_services(profile, manifest, declared, client=None):
    """Services this run probably wants but has not declared, as {name: why}.

    `client` is the effective frontend, for the reason required_services gives.

    Reported as a note, and only when nothing is already listening on the port
    — so a server you started yourself, or one an external project runs, stays
    silent rather than being nagged about.
    """
    client = client or profile.client
    transport = (manifest.transport or "").strip()
    advisory = {}

    # A map-editor boot dials no game server: its lane's servers are the
    # torirsmaped daemon's to launch (RUN), not the launcher's.
    if "torirsserver" not in declared and not manifest.is_editor:
        if client in ("web", "web-idb"):
            advisory["torirsserver"] = (
                "a browser cannot host the in-process server, so one has to "
                "run beside the page")
        elif transport in ("tcp", "ws"):
            advisory["torirsserver"] = (
                "the manifest dials %s:%s over %s"
                % (manifest.net_host, manifest.net_port or "?", transport))
    if client == "web-idb" and "js5_server" not in declared:
        advisory["js5_server"] = (
            "the IndexedDB lane fills the browser's cache over JS5")
    if (manifest.is_editor and manifest.editor_server == "tcp"
            and "torirsmaped" not in declared):
        advisory["torirsmaped"] = (
            "[editor:boot] server=tcp attaches to a daemon")
    return advisory


def build_services(profile, manifest, manifest_path, repo_root):
    """The declared services, in the order the profile lists them."""
    from .profiles import LaunchError

    context = {
        "manifest": manifest,
        "manifest_path": manifest_path,
        "repo_root": repo_root,
        "profile": profile,
    }
    built = []
    for name in profile.services:
        if name not in BUILDERS:
            raise LaunchError(
                "profile '%s': unknown service '%s' (known: %s)"
                % (profile.name, name, ", ".join(SERVICE_NAMES)))
        config = profile.service_config(name)
        service = BUILDERS[name](config, context)
        # `binary=` runs that file instead of the tree's build of the service
        # (a private objdir's, say), and nothing is made for it.
        if config.get("binary"):
            binary = config["binary"]
            if not os.path.isabs(binary) and not binary.startswith("."):
                binary = "./" + binary
            service.argv[0] = binary
            service.binary_candidates = (config["binary"],)
            service.build_target = None
        built.append(service)
    return built
