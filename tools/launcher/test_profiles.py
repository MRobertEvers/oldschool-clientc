import contextlib
import io
import os
import tempfile
import unittest

from .iniparse import Ini
from .profiles import (LaunchError, Manifest, Profile,
                       generate_resolved_manifest, load_profile)
from .services import build_services


PROFILE_TEXT = """
[profile]
description=base
world=manifests/base.ini
client=native
flavor=opt
services=game

[profile@windows]
description=windows
flavor=debug

[profile@macos]
description=macos

[env]
COMMON=1
SHARED=base

[env@windows]
SHARED=windows
WINDOWS_ONLY=1

[args]
arg=--base-one
arg=--base-two

[args@windows]
arg=--windows-one
arg=--windows-two

[service:game]
port=1000
root=base

[service:game@windows]
port=2000

[override:net:boot]
transport=tcp
port=1000

[override:net:boot@windows]
port=2000
"""


class ProfilePlatformOverlayTest(unittest.TestCase):
    def profile(self, platform):
        ini = Ini.loads(PROFILE_TEXT, "demo.ini")
        return Profile("demo", "demo.ini", ini, "repo", platform=platform)

    def test_windows_overlays_each_profile_section_shape(self):
        profile = self.profile("windows")
        self.assertEqual("windows", profile.description)
        self.assertEqual(["debug"], profile.flavor)
        self.assertEqual(
            {"COMMON": "1", "SHARED": "windows", "WINDOWS_ONLY": "1"},
            profile.env)
        self.assertEqual(
            ["--windows-one", "--windows-two"], profile.client_args)
        self.assertEqual(
            {"root": "base", "port": "2000"},
            profile.service_config("game"))
        self.assertEqual(
            [("net:boot", [("transport", "tcp"), ("port", "2000")])],
            profile.overrides())

    def test_other_platform_inherits_unmentioned_keys(self):
        profile = self.profile("macos")
        self.assertEqual("macos", profile.description)
        self.assertEqual(["opt"], profile.flavor)
        self.assertEqual({"COMMON": "1", "SHARED": "base"}, profile.env)
        self.assertEqual(["--base-one", "--base-two"], profile.client_args)
        self.assertEqual("1000", profile.service_config("game")["port"])

    def test_unknown_platform_suffix_is_rejected(self):
        ini = Ini.loads("[profile@windwos]\nclient=native\n", "bad.ini")
        with self.assertRaisesRegex(LaunchError, "unknown platform 'windwos'"):
            Profile("bad", "bad.ini", ini, "repo", platform="windows")


class ResolvedManifestPathTest(unittest.TestCase):
    def test_derived_output_is_rebased_with_generated_manifest(self):
        with tempfile.TemporaryDirectory() as root:
            manifests = os.path.join(root, "manifests")
            profiles = os.path.join(root, "profiles")
            generated = os.path.join(root, "build", "manifests")
            os.makedirs(manifests)
            os.makedirs(profiles)
            world = os.path.join(manifests, "world.ini")
            profile_path = os.path.join(profiles, "demo.ini")
            with open(world, "w", encoding="utf-8") as handle:
                handle.write(
                    "[cache:boot]\n"
                    "dir=../cache.demo\n"
                    "\n"
                    "[derived:scripts]\n"
                    "out=../content/build/scripts/osrs243\n"
                    "check=checker.py --out {out}\n"
                    "target=scripts\n")
            profile = Profile(
                "demo", profile_path,
                Ini.loads(
                    "[profile]\n"
                    "world=manifests/world.ini\n"
                    "client=native\n"
                    "\n"
                    "[override:chrome]\n"
                    "executor=browser\n",
                    profile_path),
                root,
                platform="windows")

            resolved_path = generate_resolved_manifest(profile, generated)
            resolved = Manifest.load(resolved_path)
            derived = dict(resolved.derived())["scripts"]

            self.assertEqual(
                os.path.normpath(os.path.join(root, "cache.demo")),
                resolved.cache_dir)
            self.assertEqual(
                os.path.normpath(
                    os.path.join(root, "content", "build", "scripts", "osrs243")),
                resolved.resolve_path(derived["out"]))


REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))


class DaemonWorldTest(unittest.TestCase):
    """torirsmaped is told the world its window's client revconfig names."""

    def daemon(self, profile, out_dir):
        manifest_path = generate_resolved_manifest(profile, out_dir)
        stderr = io.StringIO()
        with contextlib.redirect_stderr(stderr):
            built = build_services(
                profile, Manifest.load(manifest_path),
                os.path.relpath(manifest_path, REPO_ROOT), REPO_ROOT)
        argv = [s for s in built if s.name == "torirsmaped"][0].argv
        if "--revconfig" in argv:
            # A session names the world alone (docs/MAPED_SESSIONS.md).
            flag = "pack_revconfig_%s.ini" % argv[argv.index("--revconfig") + 1]
        elif "--pack-revconfig" in argv:
            flag = argv[argv.index("--pack-revconfig") + 1]
        else:
            flag = None
        return flag, stderr.getvalue()

    def editor_profile(self, world, extra=""):
        path = os.path.join(REPO_ROOT, "profiles", "test.ini")
        return Profile(
            "test", path,
            Ini.loads(
                "[profile]\n"
                "world=%s\n"
                "client=native\n"
                "services=torirsmaped\n%s" % (world, extra), path),
            REPO_ROOT)

    def test_a_world_manifest_names_its_world(self):
        with tempfile.TemporaryDirectory() as out:
            flag, said = self.daemon(
                self.editor_profile("manifests/manifest_torirs_mapeditor.ini"),
                out)
        self.assertEqual("pack_revconfig_torirs.ini", flag)
        self.assertEqual("", said)

    def test_a_labelled_revision_names_its_own_through_a_generated_copy(self):
        # The real tcp profile overrides [editor:boot], so the daemon reads
        # the copy in out/, whose client_revconfig= was re-expressed for it.
        with tempfile.TemporaryDirectory() as out:
            flag, said = self.daemon(
                load_profile(REPO_ROOT, "osrs243-mapeditor-tcp"), out)
        self.assertEqual("pack_revconfig_osrs243.ini", flag)
        self.assertEqual("", said)

    def test_no_pack_section_omits_the_flag_and_says_so_once(self):
        # A fixture, not a real profile: every editor profile in the tree
        # names a world or a labelled revision now (the osrs242 editor
        # profiles this case once used were removed, 2026-12-13).
        def shown(path):
            return os.path.relpath(path, REPO_ROOT).replace(os.sep, "/")

        with tempfile.TemporaryDirectory() as root, \
                tempfile.TemporaryDirectory() as out:
            os.makedirs(os.path.join(root, "manifests"))
            os.makedirs(os.path.join(root, "revconfig", "nopack"))
            world = os.path.join(root, "manifests", "manifest_nopack.ini")
            revconfig = os.path.join(
                root, "revconfig", "nopack", "client_revconfig_nopack.ini")
            with open(revconfig, "w", encoding="utf-8") as handle:
                handle.write("[cache]\nrevision=243\n")
            with open(world, "w", encoding="utf-8") as handle:
                handle.write(
                    "[editor:boot]\n"
                    "server=embed\n"
                    "[ui:boot]\n"
                    "client_revconfig="
                    "../revconfig/nopack/client_revconfig_nopack.ini\n")
            # The tcp override, as the real tcp profiles have: the daemon
            # reads a generated copy in out/, and the warning still names
            # the manifest as authored.
            flag, said = self.daemon(
                self.editor_profile(
                    world,
                    "[override:editor:boot]\nserver=tcp\nport=43610\n"),
                out)
            authored = shown(world)
            missing = shown(revconfig)
        self.assertIsNone(flag)
        lines = said.splitlines()
        self.assertEqual(1, len(lines))
        self.assertIn("warning: torirsmaped starts with no world", lines[0])
        # The manifest as authored, not the generated copy the run boots.
        self.assertIn(authored, lines[0])
        self.assertIn("%s has no [pack]" % missing, lines[0])

    def test_the_profile_overrides_the_manifest(self):
        with tempfile.TemporaryDirectory() as out:
            flag, said = self.daemon(
                self.editor_profile(
                    "manifests/manifest_osrs243_mapeditor.ini",
                    "[service:torirsmaped]\n"
                    "pack_revconfig=pack_revconfig_torirs_extras.ini\n"),
                out)
        self.assertEqual("pack_revconfig_torirs_extras.ini", flag)
        self.assertEqual("", said)

    def test_the_pre_phase_8_key_is_refused(self):
        with tempfile.TemporaryDirectory() as root:
            world = os.path.join(root, "world.ini")
            with open(world, "w", encoding="utf-8") as handle:
                handle.write(
                    "[ui:boot]\n"
                    "revconfig_cache=../revconfig/osrs243/osrs243.ini\n")
            with self.assertRaisesRegex(LaunchError, "was renamed"):
                Manifest.load(world).pack_revconfig


if __name__ == "__main__":
    unittest.main()
