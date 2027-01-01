"""`./launch run <profile> --v4`: the client of v4/ in place of v3's (src/).

The profile, its world, its services and its session are v3's. What differs is
here: the build, the names of some client arguments, who serves the page, and
the server of a local world. v3 can have that server inside the client
(`transport=embed`); v4 cannot, so it runs beside the client.

What v4 does not have is refused in one sentence: a run that quietly did
something else would be taken for the one that was asked for.

A v4 run has a name of its own, `<profile>-v4`, for its state (build/run/) and
its generated manifest, so it can be up beside v3's run of the same profile as
far as their ports allow.
"""

import os
import subprocess
import sys
import urllib.parse

from . import host, services as services_mod
from .profiles import LaunchError, Manifest, Profile, generate_resolved_manifest

RUN_SUFFIX = "-v4"
# The server that stands in for v3's embedded one. Not one of the ports that
# the profiles use, so that it takes no other run's.
SERVER_PORT = "43694"
# What the servers of v4's runs keep: characters, the exchange, reports. Not in
# `saves`, v3's: two servers must not write the same characters.
SERVER_SAVES = "build/v4_server/saves"
PHONE_SCRIPT = "v4/platform/android/phone.sh"

CLIENT_KINDS = ("native", "headless", "web", "web-idb", "android")

# v3's flag for a renderer -> v4's name of the same one, for each place.
_RENDERERS = {
    "native": {"--opengl3-zbuffer": "gl3", "--soft3d": "soft"},
    "web": {"--webgl2-zbuffer": "webgl2", "--soft3d": "soft"},
    "android": {"--gles3-zbuffer": "gles3", "--soft3d": "soft"},
}
_RENDERER_FLAGS = ("--soft3d", "--opengl3", "--webgl", "--gles", "--d3d9")

# v3's arguments that have another name in v4. The others are the same, or are
# v4's own: they are handed on as they are, and v4 itself refuses a wrong one.
_RENAMED = {"--pass": "--password"}

_FROM_MANIFEST = "the manifest says it: --set override:<section>.<key>=<value>"
_NO_EDITOR = "there is no map editor in it"
_OTHER_REPLAY = "a recording is played with --replay and --replay-from alone"
# v3's arguments that v4 has not, and why, or what to do instead.
NOT_IN_V4 = {
    "--offline": "it plays on a server or a recording (--replay) only",
    "--uncapped": "it draws 50 pictures a second at most",
    "--pacer": "it has one way to time its frames",
    "--camera": "--zoom N sets how far back the camera is",
    "--bmp": "--present-bmp PATH[@FRAME] writes a picture",
    "--windowmode": _FROM_MANIFEST,
    "--connect": _FROM_MANIFEST,
    "--port": _FROM_MANIFEST,
    "--rev": _FROM_MANIFEST,
    "--dat1": _FROM_MANIFEST,
    "--dat2": _FROM_MANIFEST,
    "--revconfig": _FROM_MANIFEST,
    "--revconfig-cache": _FROM_MANIFEST,
    "--js5": _FROM_MANIFEST,
    "--no-js5": _FROM_MANIFEST,
    "--js5-host": _FROM_MANIFEST,
    "--js5-port": _FROM_MANIFEST,
    "--js5-fallback-port": _FROM_MANIFEST,
    "--js5-revision": _FROM_MANIFEST,
    "--editor-view": _NO_EDITOR,
    "--editor-read-only": _NO_EDITOR,
    "--editor-panel": _NO_EDITOR,
    "--maped": _NO_EDITOR,
    "--maped-group": _NO_EDITOR,
    "--replay-at": _OTHER_REPLAY,
    "--replay-speed": _OTHER_REPLAY,
    "--replay-digest": _OTHER_REPLAY,
    "--renderer-check": "it has one software renderer, so there is nothing to compare",
}

# Variables of a profile's [env] that only v3 reads. Without them the run would
# not be what the profile is for.
_ENV_NOT_IN_V4 = {
    "TORIRS_DRIVE_ON_DEMAND": "Scripts tab",
    "TORIRS_DUMP_TREE": "dump of the component tree",
    "TORIRS_DUMP_BOUNDS": "dump of the component tree",
}

_FLAVORS = ("opt", "debug")


def has_client(repo_root):
    return os.path.isfile(os.path.join(repo_root, "v4", "Makefile"))


def _place(client):
    """The platform that a client kind runs on, as _RENDERERS names them."""
    if client in ("web", "web-idb"):
        return "web"
    return "android" if client == "android" else "native"


def _check_renderer(place, flag, name):
    """`flag` is what was typed; `name` is v4's renderer, None if it has none."""
    known = _RENDERERS[place]
    if name in known.values() or name == "null":
        return
    raise LaunchError("v4 has no renderer '%s' here; it has %s" % (
        flag, " and ".join("%s (--renderer %s)" % pair for pair in known.items())))


def client_args(args, place):
    """v3's client arguments in v4's words. LaunchError for what v4 has not."""
    out = []
    args = list(args)
    while args:
        word = args.pop(0)
        if word in NOT_IN_V4:
            raise LaunchError("v4 has no %s: %s" % (word, NOT_IN_V4[word]))
        if word.startswith(_RENDERER_FLAGS):
            name = _RENDERERS[place].get(word)
            _check_renderer(place, word, name)
            out += ["--renderer", name]
        elif word == "--renderer" and args:
            _check_renderer(place, args[0], args[0])
            out += [word, args.pop(0)]
        else:
            out.append(_RENAMED.get(word, word))
    return out


def _flavor(flavors):
    """"opt" or "debug", as v3's: opt is the release build, debug has asserts."""
    for name in flavors:
        if name not in _FLAVORS:
            raise LaunchError(
                "v4 is not built with flavor '%s' (it has %s); run this world "
                "without it: --flavor opt" % (name, " and ".join(_FLAVORS)))
    return "debug" if "debug" in flavors else "opt"


def _build(place, flavor):
    """(make's directory, target, make's arguments, the binary or None)."""
    debug = flavor == "debug"
    if place == "web":
        return "v4/platform/web", "page", ["DEBUG=1"] if debug else [], None
    if place == "android":
        if debug:
            raise LaunchError("v4 for Android has no debug build; leave out --flavor debug")
        return "v4/platform/android", "apk", [], None
    objdir = "launch_debug" if debug else "launch"
    return ("v4", "all", ["B=" + objdir] + ([] if debug else ["RELEASE=1"]),
            "v4/build/%s/torirs4" % objdir)


def _plays_recording(args):
    """The server's side is in the file: no server is needed."""
    return "--replay" in args or ("--play" in args and "--live" not in args)


def _effective(profile, section, key):
    """A manifest key with the profile's override."""
    value = profile.ini.get("override:" + section, key)
    return profile.manifest().ini.get(section, key) if value is None else value


def _check_world(profile, recording):
    manifest = profile.manifest()
    if manifest.is_editor or profile.ini.get("override:editor:boot", "content_dir"):
        raise LaunchError("v4 has no map editor; run '%s' without --v4" % profile.name)
    for name, what in _ENV_NOT_IN_V4.items():
        if name in profile.env:
            raise LaunchError("v4 has no %s (%s), which profile '%s' is for"
                              % (what, name, profile.name))
    if not recording and (_effective(profile, "net:boot", "transport") or "none") == "none":
        raise LaunchError("v4 has no --offline: %s, and '%s' names no server"
                          % (NOT_IN_V4["--offline"], profile.name))


def _embeds_server(profile):
    return _effective(profile, "net:boot", "transport") == "embed"


def v4_profile(profile, place, recording):
    """The profile as v4 runs it: another name, and a server beside the client
    where v3 has one inside."""
    # The page is v4's own to serve (serve.py), with the cache from the game's server.
    names = [name for name in profile.services if name != "io_server"]
    port = profile.service_config("torirsserver").get("port")
    values = {}
    if _embeds_server(profile):
        port = port or SERVER_PORT
        if "torirsserver" not in names:
            names.insert(0, "torirsserver")
        values = {"transport": "ws" if place == "web" else "tcp",
                  "host": "localhost", "ws_host": "localhost"}
    if port and "torirsserver" in names:
        # So that `--set service:torirsserver.port=` is all it takes.
        values.update({"port": port, "ws_port": port})
    pairs = [(("override:net:boot", key), value) for key, value in values.items()]
    if recording:
        names = [name for name in names if name != "torirsserver"]
    pairs.append((("profile", "services"), ", ".join(names)))
    out = Profile(profile.name + RUN_SUFFIX, profile.path, profile.ini.with_values(pairs),
                  profile.repo_root, platform=profile.platform)
    out.settings_applied = profile.settings_applied
    return out


def _server_env(profile, manifest, repo_root, stands_in):
    """Where v4's servers keep their characters, and if this one `stands_in`
    for the embedded one, what v3 tells that (src/main/main_boot_net.c). The
    shell's own value wins."""
    env = {"TORIRSSERVER_SAVES": SERVER_SAVES}
    cache = manifest.cache_dir if stands_in else None
    if cache:
        env["TORIRSSERVER_CACHE"] = os.path.relpath(cache, repo_root)
        pair = os.path.join(os.path.dirname(cache), "server")
        if os.path.basename(cache) == "client" and os.path.isfile(
                os.path.join(pair, "main_file_cache.dat2")):
            env["TORIRSSERVER_SERVER_CACHE"] = os.path.relpath(pair, repo_root)
    if stands_in and manifest.server_scripts:
        env["TORIRSSERVER_SCRIPTS"] = os.path.relpath(manifest.server_scripts, repo_root)
    return {name: value for name, value in env.items()
            if name not in os.environ and name not in profile.env}


def _page_service(profile, manifest, debug):
    config = profile.service_config("io_server")
    port = str(config.get("port") or services_mod.DEFAULT_WEB_PORT)
    argv = [sys.executable, "v4/platform/web/serve.py", "--port", port]
    if debug:
        argv.append("--debug")
    if manifest.ini.get("cache:boot", "epoch") == "dat1":
        # A server of 2004 has its archives on its web port.
        argv += ["--world", str(manifest.ws_port or 80)]
    return services_mod.Service(
        name="page", argv=argv, port=port,
        ready=("http", "http://127.0.0.1:%s/" % port),
        description="serves v4's page, manifests and revconfigs")


def _page_url(manifest, manifest_rel, page, js5, args):
    """v4/platform/web/client.js reads these. The page speaks to the game's
    server over a WebSocket, which also brings the cache."""
    host_name = manifest.ini.get("net:boot", "ws_host") or manifest.net_host
    port = manifest.ws_port or manifest.net_port or services_mod.DEFAULT_GAME_PORT
    query = [("manifest", manifest_rel), ("ws", "ws://%s:%s/" % (host_name, port))]
    if js5:
        query.append(("js5", "ws://localhost:%s/" % js5.port))
    query += [("arg", arg) for arg in args]
    return "http://localhost:%s/?%s" % (page.port, urllib.parse.urlencode(query))


def _phone_argv(manifest, manifest_rel, repo_root, args):
    """phone.sh gets the world onto the phone and plays it there. The phone
    reaches this computer's ports as its own (adb reverse)."""
    if manifest.ini.get("cache:boot", "epoch") == "dat1":
        raise LaunchError("v4 on a phone plays no world of 2004 through ./launch: "
                          "adb cannot hand on that server's web port")
    ports = []
    if manifest.net_host in ("localhost", "127.0.0.1"):
        ports.append(str(manifest.net_port or services_mod.DEFAULT_GAME_PORT))
        js5 = manifest.ini.get("js5:boot", "port")
        if js5 and js5 not in ports and js5 != "0":
            ports.append(js5)
    cache = os.path.relpath(manifest.cache_dir, repo_root)
    if cache.startswith(".."):
        raise LaunchError("v4 on a phone needs a cache inside the repository, not %s"
                          % manifest.cache_dir)
    return ["sh", PHONE_SCRIPT, "start", manifest_rel, cache, " ".join(ports)] + args


def _environment_value(profile, name):
    return os.environ.get(name) or profile.env.get(name)


def _run_end_args(profile, client, args):
    """v3 has these two in the environment. A headless run ends by itself."""
    out = []
    frames = _environment_value(profile, "TORIRS_MAX_FRAMES")
    picture = _environment_value(profile, "TORIRS_EXIT_BMP")
    if not frames and client == "headless":
        frames = "60"
    if frames and "--frames" not in args and "--seconds" not in args:
        out += ["--frames", frames]
    if picture and "--present-bmp" not in args:
        out += ["--present-bmp", picture]
    return out


def plan_fields(repo_root, profile, client_override, flavor_override, extra_args,
                check_services):
    """Everything that cli.Plan is made of, for a v4 run of `profile`."""
    if not has_client(repo_root):
        raise LaunchError("there is no v4 client in this checkout (no v4/Makefile)")
    if host.IS_WINDOWS:
        raise LaunchError("v4 is built on a Mac or on Linux, also for Windows "
                          "(v4/README.md, \"For Windows\")")
    client = client_override or profile.client
    if client not in CLIENT_KINDS:
        raise LaunchError("v4 has no client '%s' (it has %s)"
                          % (client, ", ".join(CLIENT_KINDS)))
    place = _place(client)
    flavors = ([part.strip() for part in flavor_override.split(",") if part.strip()]
               if flavor_override else profile.flavor)
    flavor = _flavor(flavors)
    directory, target, make_args, binary = _build(place, flavor)
    typed = (profile.manifest().ini.get_all("client:args", "arg")
             + profile.client_args + list(extra_args))
    args = client_args(typed, place)
    recording = _plays_recording(args)
    if recording and place != "native":
        raise LaunchError("v4 plays a recording through ./launch on the desktop only "
                          "(v4/README.md has serve.py --recording and phone.sh play)")
    _check_world(profile, recording)

    stands_in = _embeds_server(profile)
    profile = v4_profile(profile, place, recording)
    manifest_path = generate_resolved_manifest(
        profile, os.path.join(repo_root, "build", "manifests"))
    manifest = Manifest.load(manifest_path)
    manifest_rel = os.path.relpath(manifest_path, repo_root)

    session = profile.session
    user = session.get("user") or manifest.user
    password = session.get("pass") or manifest.password
    args = ((["--user", user] if user else [])
            + (["--password", password] if password else []) + args)

    service_list = services_mod.build_services(profile, manifest, manifest_rel, repo_root)
    env = dict(profile.env)
    if any(service.name == "torirsserver" for service in service_list):
        env.update(_server_env(profile, manifest, repo_root, stands_in))
    if not recording:
        check_services(profile, manifest, service_list, client)

    client_argv, url = [], None
    if place == "web":
        page = _page_service(profile, manifest, flavor == "debug")
        js5 = next((one for one in service_list if one.name == "js5_server"), None)
        service_list.append(page)
        url = _page_url(manifest, manifest_rel, page, js5, args)
    elif place == "android":
        client_argv = _phone_argv(manifest, manifest_rel, repo_root, args)
    else:
        args += _run_end_args(profile, client, args)
        if recording and "--show" not in args and client != "headless":
            args.append("--show")  # v4 hides a recording unless it is told not to
        client_argv = ["./" + binary, "--manifest", manifest_rel] + args
        for name, value in (("TORIRS_HIDPI", "0"),
                            ("SDL_VIDEODRIVER", "dummy" if client == "headless" else None)):
            if value and name not in os.environ:
                env.setdefault(name, value)
    return dict(profile=profile, manifest=manifest, manifest_path=manifest_path,
                client=client, flavors=flavors, service_list=service_list,
                client_argv=client_argv, env=env, binary=binary, make_args=make_args,
                target=target, url=url, base_manifest_path=profile.world_path,
                make_dir=directory)


def check_phone():
    """LaunchError unless adb has one phone, before anything is built for it."""
    try:
        proc = subprocess.run(["adb", "get-state"], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT)
    except FileNotFoundError:
        raise LaunchError("no adb on the PATH; it is in the Android SDK's platform-tools")
    said = proc.stdout.decode("utf-8", "replace").strip()
    if proc.returncode != 0 or said != "device":
        raise LaunchError("no phone to play on: adb says '%s' (ANDROID_SERIAL picks "
                          "one of several)" % said)
