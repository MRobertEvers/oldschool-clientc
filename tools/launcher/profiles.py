"""Profiles and the manifests they name.

A PROFILE is a named launch configuration: which world (manifest), which
frontend, which build flavor, plus the session choices that used to be either a
whole-file manifest copy or a line of shell history.

A MANIFEST stays what it always was — the world. The launcher reads a handful
of its fields to work out what a run needs; it never reinterprets them.
"""

import os
import shlex
import subprocess

from . import host
from .iniparse import Ini

# The six keys bootmanifest.c resolves through bm_join_path(), i.e. relative to
# the MANIFEST'S OWN directory rather than the process cwd. run-live.sh's
# manifest_path() and run-live.ps1 implement the same rule. Getting this list
# wrong is how a manifest move silently points a run at a cache that isn't
# there, so it is stated once, here.
MANIFEST_RELATIVE_KEYS = (
    "dir",
    "scripts",
    "content_dir",
    "repo_root",
    "client_revconfig_ui",
    "client_revconfig",
)


def _is_manifest_relative_key(section, key):
    """Whether `key` is interpreted relative to its manifest file.

    The boot keys are a fixed format owned by bootmanifest.c. Derived blocks
    are launcher metadata, and their `out=` follows the same manifest-relative
    rule. Keeping that contextual avoids treating an unrelated section's
    generic `out` key as a path.
    """
    return (key in MANIFEST_RELATIVE_KEYS or
            (section.startswith("derived:") and key == "out"))

CLIENT_KINDS = ("native", "web", "web-idb", "runelite", "headless")


class LaunchError(Exception):
    """A configuration or environment fault the user has to fix.

    Raised instead of exiting inline so the CLI owns how faults are printed.
    """


class Manifest:
    """A boot manifest, with the typed reads the launcher needs."""

    def __init__(self, path, ini):
        self.path = path
        self.ini = ini
        self.dir = os.path.dirname(os.path.abspath(path))

    @classmethod
    def load(cls, path):
        if not os.path.isfile(path):
            raise LaunchError("no manifest at '%s'" % path)
        return cls(path, Ini.load(path))

    def resolve_path(self, value):
        """Join a manifest-relative value onto the manifest's own directory."""
        if not value:
            return value
        if os.path.isabs(value):
            return value
        return os.path.normpath(os.path.join(self.dir, value))

    # -- world identity -------------------------------------------------
    @property
    def cache_dir(self):
        raw = self.ini.get("cache:boot", "dir")
        return self.resolve_path(raw) if raw else None

    @property
    def revision(self):
        return self.ini.get("cache:boot", "revision")

    # -- networking -----------------------------------------------------
    @property
    def transport(self):
        return self.ini.get("net:boot", "transport")

    @property
    def net_host(self):
        return self.ini.get("net:boot", "host") or "127.0.0.1"

    @property
    def net_port(self):
        return self.ini.get("net:boot", "port")

    @property
    def rev(self):
        return self.ini.get("net:boot", "rev")

    @property
    def ws_port(self):
        return self.ini.get("net:boot", "ws_port")

    @property
    def user(self):
        return self.ini.get("net:boot", "user")

    @property
    def password(self):
        return self.ini.get("net:boot", "pass")

    @property
    def server_scripts(self):
        raw = self.ini.get("net:boot", "scripts")
        return self.resolve_path(raw) if raw else None

    # -- editor ---------------------------------------------------------
    @property
    def is_editor(self):
        return bool(self.ini.get("editor:boot", "content_dir"))

    @property
    def editor_server(self):
        return self.ini.get("editor:boot", "server") or "embed"

    @property
    def editor_port(self):
        return self.ini.get("editor:boot", "port") or "43610"

    @property
    def editor_content_dir(self):
        raw = self.ini.get("editor:boot", "content_dir")
        return self.resolve_path(raw) if raw else None

    @property
    def editor_lane(self):
        return self.ini.get("editor:boot", "lane")

    @property
    def editor_repo_root(self):
        raw = self.ini.get("editor:boot", "repo_root")
        return self.resolve_path(raw) if raw else None

    @property
    def client_revconfig(self):
        """`[ui:boot] client_revconfig=`, joined onto the manifest's directory
        as bootmanifest.c joins it; None when the manifest names none.

        The pre-phase-8 `revconfig_cache=` is refused, as the client refuses
        it: the file it names no longer exists under that name, and reading
        past it would quietly hand on no world at all."""
        if self.ini.get("ui:boot", "revconfig_cache") is not None:
            raise LaunchError(
                "%s: [ui:boot] revconfig_cache= was renamed: write "
                "client_revconfig=<.../client_revconfig_<rev>.ini> "
                "(docs/PACK_REVCONFIG.md, phase 8)" % self.path)
        raw = self.ini.get("ui:boot", "client_revconfig")
        return self.resolve_path(raw) if raw else None

    @property
    def pack_revconfig(self):
        """The `[pack] revconfig` of this manifest's client revconfig -- the
        world the client edits and plays (`pack_revconfig_torirs.ini`) -- or
        None when there is no such file or it has no `[pack]`.

        Read as revconfig_profile.c's profile_read_pack reads it: a `;` or
        `#` ends the value, and the last line stated wins."""
        path = self.client_revconfig
        if not path or not os.path.isfile(path):
            return None
        values = Ini.load(path).get_all("pack", "revconfig")
        if not values:
            return None
        value = values[-1].split(";", 1)[0].split("#", 1)[0].strip()
        return value or None

    @property
    def interface_id(self):
        return self.ini.get("ui:boot", "interface_id")

    @property
    def chrome_executor(self):
        return self.ini.get("chrome", "executor")

    # -- derived artifacts (staleness) ----------------------------------
    def derived(self):
        """The `[derived:*]` blocks, as (name, {key: value}) in file order.

        Each block declares one artifact this world is built from: where it
        lands, the make target that rebuilds it, and the checker that decides
        whether it is stale. The launcher stays generic over them — see
        staleness.py for why the policy lives in the checker and not here.
        """
        blocks = []
        for section in self.ini.sections_with_prefix("derived:"):
            fields = dict(self.ini.items(section))
            blocks.append((section.split(":", 1)[1], fields))
        return blocks


class Profile:
    """A named launch configuration with optional host-specific sections.

    Any section may be suffixed with ``@windows``, ``@macos`` or ``@linux``.
    The matching section overlays its unsuffixed twin before properties read
    it, including nested names such as ``[service:io_server@windows]`` and
    ``[override:net:boot@windows]``.
    """

    def __init__(self, name, path, ini, repo_root, platform=None):
        self.name = name
        self.path = path
        self.repo_root = repo_root
        self.platform = platform or host.platform_name()
        if self.platform not in host.PLATFORM_NAMES:
            raise LaunchError(
                "profile '%s': unknown platform '%s' (want one of %s)"
                % (self.name, self.platform, ", ".join(host.PLATFORM_NAMES)))
        for section in ini.sections():
            _base, marker, candidate = section.rpartition("@")
            if marker and candidate not in host.PLATFORM_NAMES:
                raise LaunchError(
                    "profile '%s': section [%s] names unknown platform '%s' "
                    "(want one of %s)"
                    % (self.name, section, candidate,
                       ", ".join(host.PLATFORM_NAMES)))
        self.ini = ini.platform_overlay(self.platform, host.PLATFORM_NAMES)
        # Set by apply_settings (`./launch run --set`): the generated manifest
        # then gets a name of its own, so a one-off run never rewrites the
        # file the profile's ordinary runs boot.
        self.settings_applied = False

    def apply_settings(self, settings):
        """Apply `--set SECTION.KEY=VALUE` strings to this profile's INI.

        SECTION is any profile section -- `profile`, `env`, `service:io_server`,
        or `override:editor:boot` for a manifest key -- and the key replaces
        every value it had there. Raises LaunchError on a malformed setting.
        """
        pairs = []
        for setting in settings or ():
            name, equals, value = setting.partition("=")
            section, dot, key = name.rpartition(".")
            if not equals or not dot or not section or not key:
                raise LaunchError(
                    "--set %r: want SECTION.KEY=VALUE, e.g. "
                    "override:editor:boot.content_dir=/tmp/mirror" % setting)
            pairs.append(((section.strip(), key.strip()), value.strip()))
        if pairs:
            self.ini = self.ini.with_values(pairs)
            self.settings_applied = True

    @property
    def description(self):
        return self.ini.get("profile", "description") or ""

    @property
    def world_path(self):
        world = self.ini.get("profile", "world")
        if not world:
            raise LaunchError(
                "profile '%s' names no world= manifest" % self.name)
        if os.path.isabs(world):
            return world
        return os.path.join(self.repo_root, world)

    @property
    def client(self):
        kind = self.ini.get("profile", "client") or "native"
        if kind not in CLIENT_KINDS:
            raise LaunchError(
                "profile '%s': unknown client '%s' (want one of %s)"
                % (self.name, kind, ", ".join(CLIENT_KINDS)))
        return kind

    @property
    def flavor(self):
        raw = self.ini.get("profile", "flavor") or ""
        return [part.strip() for part in raw.split(",") if part.strip()]

    @property
    def windows_lane(self):
        """Which Windows build lane this profile wants: win64 or win32.

        win32 is the XP lane -- a PE that runs on 5.1, built -march=pentium4
        with SSE2 and no SSE3, producing src/torirs.exe. win64 is the ordinary
        modern-Windows one, src/torirs_win64.exe, and stays the default so no
        existing profile changes behaviour.

        This exists because a profile could previously name the XP box's server
        and still be handed a 64-bit binary. That failure is quiet: the client
        starts and plays, and nothing says the thing running is not the thing
        the profile is named after.
        """
        lane = (self.ini.get("profile", "windows_lane") or "win64").strip()
        if lane not in ("win64", "win32"):
            raise LaunchError(
                "profile '%s': windows_lane must be win64 or win32 (got '%s')"
                % (self.name, lane))
        return lane

    @property
    def prebuild(self):
        """`[profile] build=`: make targets this profile's run needs beside
        the client (binaries it does not start itself but something it starts
        will -- the map editor's lane server, for one). Made before the client
        on every run, skipped with --no-build."""
        raw = self.ini.get("profile", "build") or ""
        return [part.strip() for part in raw.split(",") if part.strip()]

    @property
    def session(self):
        return dict(self.ini.items("session"))

    @property
    def env(self):
        return dict(self.ini.items("env"))

    @property
    def client_args(self):
        return self.ini.get_all("args", "arg")

    @property
    def services(self):
        """The processes this profile starts, in start order.

        Declared, not inferred: a dependency is listed before whatever needs
        it, and reading this line tells you the whole process set.
        """
        raw = self.ini.get("profile", "services") or ""
        return [part.strip() for part in raw.split(",") if part.strip()]

    def service_config(self, name):
        """The `[service:<name>]` block — ports and paths for one service."""
        return dict(self.ini.items("service:%s" % name))

    def overrides(self):
        """`[override:<section>]` blocks as (section, [(key, value)…])."""
        blocks = []
        for section in self.ini.sections_with_prefix("override:"):
            blocks.append((section.split(":", 1)[1], self.ini.items(section)))
        return blocks

    def manifest(self):
        return Manifest.load(self.world_path)

    # -- files this profile derives at launch ----------------------------
    def derived(self):
        """The PROFILE's own `[derived:*]` blocks, as (name, {key: value}).

        Not the world manifest's: those are staleness-checked artifacts that
        staleness.py rebuilds with a make target. A profile block names a
        small file this profile's client reads and that is cheaper to write
        than to check, so it is written on every launch by `command=` (a
        repository helper; `{out}` is the absolute `out=`, which is relative
        to the repository root like the profile's own `world=`). The one user
        today is osrs239-scripts' `[derived:tests]`: the scripts manifest the
        Scripts tab asks for (tools/raid_gate/prepare_scripts.py).
        """
        blocks = []
        for section in self.ini.sections_with_prefix("derived:"):
            blocks.append((section.split(":", 1)[1], dict(self.ini.items(section))))
        return blocks


def profiles_dir(repo_root):
    return os.path.join(repo_root, "profiles")


def list_profiles(repo_root):
    """Every profile in the registry, name-sorted."""
    directory = profiles_dir(repo_root)
    if not os.path.isdir(directory):
        return []
    found = []
    for entry in sorted(os.listdir(directory)):
        if not entry.endswith(".ini"):
            continue
        name = entry[:-4]
        found.append(load_profile(repo_root, name))
    return found


def load_profile(repo_root, name):
    """Load one profile by name (with or without the .ini suffix)."""
    if name.endswith(".ini"):
        name = name[:-4]
    path = os.path.join(profiles_dir(repo_root), name + ".ini")
    if not os.path.isfile(path):
        available = ", ".join(profile.name for profile in list_profiles(repo_root))
        raise LaunchError(
            "no profile '%s' in %s\navailable: %s"
            % (name, profiles_dir(repo_root), available or "(none)"))
    return Profile(name, path, Ini.load(path), repo_root)


def run_profile_derived(profile):
    """Write every file the profile's `[derived:*]` blocks name. Returns the
    (name, detail) of each, and raises LaunchError when a command fails: a
    profile whose client reads the file must not boot without it.

    Called from generate_resolved_manifest, which ./launch calls once per
    plan (cli.build_plan) -- the one launcher entry every run goes through
    before the client starts.
    """
    results = []
    for name, fields in profile.derived():
        command = fields.get("command")
        out = fields.get("out")
        if not command or not out:
            raise LaunchError(
                "profile '%s': [derived:%s] needs both command= and out="
                % (profile.name, name))
        out_abs = os.path.join(profile.repo_root, out)
        argv = [arg.replace("{out}", out_abs) for arg in shlex.split(command)]
        if argv and argv[0].endswith(".py"):
            argv = host.python_command(argv)
        proc = subprocess.run(
            argv, cwd=profile.repo_root,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        text = proc.stdout.decode("utf-8", "replace").strip()
        if proc.returncode != 0:
            raise LaunchError(
                "profile '%s': [derived:%s] %s exited %d: %s"
                % (profile.name, name, command, proc.returncode, text or "(no output)"))
        results.append((name, text))
    return results


def generate_resolved_manifest(profile, out_dir):
    """Write the base manifest with `[override:*]` applied, return its path.

    Returns the BASE manifest path unchanged when a profile overrides nothing,
    so the common case keeps booting the file you can read in manifests/ and
    there is no generated copy to wonder about.

    The rewrite is line-level so every comment survives — these manifests carry
    more explanation than settings, and a merge that dropped it would make the
    generated file useless to read. Two things are done to the copy:

      * an overridden key is replaced in place, inside its own section;
      * the six manifest-relative keys are re-expressed relative to the copy,
        which lives at a different depth than the original — see reframe().
    """
    for name, detail in run_profile_derived(profile):
        print("launch: derived %s: %s" % (name, detail))
    override_blocks = profile.overrides()
    base_path = profile.world_path
    if not override_blocks:
        return base_path

    manifest = Manifest.load(base_path)

    def reframe(value):
        """Rewrite a manifest-relative path for the copy's new location.

        The copy lives in build/manifests/, one level deeper than the original,
        so `../cache.osrs239` would resolve somewhere else entirely if carried
        over untouched. It is re-expressed RELATIVE TO THE COPY rather than
        made absolute, because an absolute path breaks the web lane: the page
        sends its cache directory to io_server, which refuses absolute paths
        outright as untrusted input. A relative one survives both — the native
        client resolves it against the copy's directory, and io_server
        normalises the `..` segments away.
        """
        if not value or os.path.isabs(value):
            return value
        # Forward slashes, even on Windows. This copy is read by the WEB
        # client too, which does not fopen these paths -- it asks io_server
        # for them, as `GET /boot/<the value>`. That server's sanitize_path
        # takes a URL path and rejects a backslash outright (400), so an
        # os.sep-joined `..\..\revconfig\x.ini` is not merely ugly there,
        # it is unservable. Nothing on the native side minds: Windows fopen
        # takes either separator.
        return os.path.relpath(
            manifest.resolve_path(value), out_dir).replace(os.sep, "/")

    pending = {}
    for section, items in override_blocks:
        for key, value in items:
            pending[(section, key)] = value

    with open(base_path, "r", encoding="utf-8", errors="replace") as handle:
        lines = handle.read().splitlines()

    out_lines = []
    section = ""
    applied = set()
    for raw in lines:
        stripped = raw.strip()
        if stripped.startswith("["):
            end = stripped.find("]")
            if end > 0:
                section = stripped[1:end].strip()
            out_lines.append(raw)
            continue
        if stripped and stripped[0] not in ";#" and "=" in stripped:
            key = stripped.split("=", 1)[0].strip()
            if (section, key) in pending:
                value = pending[(section, key)]
                # An OVERRIDDEN path key needs the same absolute rewrite as an
                # inherited one. A profile author writes `dir=../cache.x`
                # against the manifest they are overriding, not against
                # build/manifests/ where the copy lands — resolving it here is
                # what keeps those two frames from disagreeing.
                if _is_manifest_relative_key(section, key):
                    value = reframe(value)
                out_lines.append("%s=%s" % (key, value))
                applied.add((section, key))
                continue
            if _is_manifest_relative_key(section, key):
                value = stripped.split("=", 1)[1].strip()
                out_lines.append("%s=%s" % (key, reframe(value)))
                continue
        out_lines.append(raw)

    # An override naming a key the base never states is an ADDITION, not a
    # typo to swallow: append it under its section (creating the section when
    # the base has none) so `[override:js5:boot] enabled=1` can turn something
    # on that the base manifest simply does not mention.
    missing = [item for item in pending if item not in applied]
    if missing:
        by_section = {}
        for section_name, key in missing:
            by_section.setdefault(section_name, []).append(key)
        for section_name, keys in by_section.items():
            out_lines.append("")
            out_lines.append("[%s]" % section_name)
            for key in keys:
                value = pending[(section_name, key)]
                if _is_manifest_relative_key(section_name, key):
                    value = reframe(value)
                out_lines.append("%s=%s" % (key, value))

    os.makedirs(out_dir, exist_ok=True)
    out_path = os.path.join(
        out_dir, "%s%s.ini" % (profile.name,
                               ".set" if profile.settings_applied else ""))
    header = [
        "; GENERATED by ./launch from:",
        ";   profile  %s" % os.path.relpath(profile.path, profile.repo_root),
        ";   world    %s" % os.path.relpath(base_path, profile.repo_root),
        "; Edits here are overwritten on the next run — change the profile or",
        "; the manifest instead. Manifest-relative paths were re-expressed",
        "; relative to this copy because it does not sit beside the original.",
        "",
    ]
    with open(out_path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(header + out_lines) + "\n")
    return out_path
