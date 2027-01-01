"""`--v4`: what of a v3 command is the same, what is renamed, what is refused."""
import contextlib
import io
import os
import re
import tempfile
import unittest
import urllib.parse
from unittest import mock

from . import cli, completion, host, v4
from .iniparse import Ini
from .profiles import LaunchError, Profile, load_profile

EMBED = ("[profile]\n"
         "world=manifests/manifest_osrs243.ini\n"
         "client=native\n"
         "flavor=opt\n"
         "%s"
         "[override:cache:boot]\n"
         "dir=../cache.osrs243\n"
         "[override:net:boot]\n"
         "transport=embed\n"
         "port=43595\n")


def read(path):
    with open(os.path.join(cli.REPO_ROOT, path), encoding="utf-8") as handle:
        return handle.read()


class V4PlanTest(unittest.TestCase):
    def setUp(self):
        quiet = {name: value for name, value in os.environ.items()
                 if not name.startswith(("TORIRS", "SDL_"))}
        for patch in (mock.patch.dict(os.environ, quiet, clear=True),
                      mock.patch.object(v4, "has_client", return_value=True),
                      mock.patch.object(host, "IS_WINDOWS", False),
                      mock.patch.object(cli.supervisor, "port_listening", return_value=True)):
            patch.start()
            self.addCleanup(patch.stop)

    def profile(self, extra="", body=EMBED):
        return Profile("test", os.path.join(cli.REPO_ROOT, "profiles", "test.ini"),
                       Ini.loads(body % extra, "test.ini"), cli.REPO_ROOT)

    def plan(self, profile=None, client=None, flavor=None, args=()):
        return cli.build_plan(profile or self.profile(), client, flavor, args, v4=True)

    def refused(self, words, **kw):
        with self.assertRaises(LaunchError) as raised:
            self.plan(**kw)
        self.assertIn(words, str(raised.exception))
        self.assertNotIn("\n", str(raised.exception))

    def test_an_embedded_server_runs_beside_the_client(self):
        plan = self.plan()
        self.assertEqual(["torirsserver"], [one.name for one in plan.services])
        self.assertEqual(v4.SERVER_PORT, plan.services[0].port)
        self.assertEqual(("tcp", v4.SERVER_PORT), (plan.manifest.transport, plan.manifest.net_port))
        # Its own characters, and the client's cache, as v3 tells its embedded one.
        self.assertEqual(v4.SERVER_SAVES, plan.env["TORIRSSERVER_SAVES"])
        self.assertEqual("cache.osrs243", plan.env["TORIRSSERVER_CACHE"])

    def test_the_shells_word_on_the_saves_wins(self):
        with mock.patch.dict(os.environ, {"TORIRSSERVER_SAVES": "saves"}):
            self.assertNotIn("TORIRSSERVER_SAVES", self.plan().env)

    def test_it_is_built_as_v3_is_and_has_a_run_of_its_own(self):
        plan = self.plan()
        self.assertEqual("test-v4", plan.profile.name)
        self.assertEqual(("v4", ["B=launch", "RELEASE=1"], "v4/build/launch/torirs4"),
                         (plan.make_dir, plan.make_args, plan.binary))
        # v3's debug build is the one with asserts.
        self.assertEqual(["B=launch_debug"], self.plan(flavor="debug").make_args)
        self.refused("flavor 'asan'", flavor="opt,asan")

    def test_v3s_arguments_in_v4s_words(self):
        plan = self.plan(profile=self.profile("[args]\narg=--soft3d\n[session]\nuser=ann\npass=a\n"),
                         args=["--window", "900x600", "--pass", "b", "--zoom", "800"])
        self.assertEqual(
            ["--user", "ann", "--password", "a", "--renderer", "soft",
             "--window", "900x600", "--password", "b", "--zoom", "800"],
            plan.client_argv[3:])

    def test_a_renderer_that_is_not_there_is_refused(self):
        self.assertIn("gl3", self.plan(args=["--opengl3-zbuffer"]).client_argv)
        self.assertIn("gl3", self.plan(args=["--renderer", "gl3"]).client_argv)
        for args, client in ((["--opengl3"], None), (["--soft3d-zbuffer"], None),
                             (["--webgl1"], "web"), (["--renderer", "gl3"], "web"),
                             (["--opengl3-zbuffer"], "android")):
            self.refused("has no renderer", args=args, client=client)

    def test_what_v4_has_not_is_refused_in_one_sentence(self):
        self.refused("no --offline", args=["--offline"])
        self.refused("no client 'runelite'", client="runelite")
        self.refused("names no server", profile=self.profile(
            body="[profile]\nworld=manifests/manifest_osrs243_bench.ini\n%s"))
        self.refused("no map editor", profile=load_profile(cli.REPO_ROOT, "torirs-mapeditor-web"))
        self.refused("Scripts tab", profile=load_profile(cli.REPO_ROOT, "osrs243-scripts"))
        with mock.patch.object(v4, "has_client", return_value=False):
            self.refused("no v4 client in this checkout")
        with mock.patch.object(host, "IS_WINDOWS", True):
            self.refused("built on a Mac or on Linux")

    def test_the_page(self):
        plan = self.plan(profile=load_profile(cli.REPO_ROOT, "osrs243-web-idb"), args=["--soft3d"])
        self.assertEqual(["torirsserver", "js5_server", "page"], [one.name for one in plan.services])
        url = urllib.parse.urlsplit(plan.url)
        asked = urllib.parse.parse_qs(url.query)
        self.assertEqual("localhost:8088", url.netloc)
        self.assertEqual(["build/manifests/osrs243-web-idb-v4.ini"], asked["manifest"])
        self.assertEqual(["ws://localhost:43594/"], asked["ws"])
        self.assertEqual(["ws://localhost:43595/"], asked["js5"])
        self.assertEqual(["--user", "testc", "--password", "test", "--renderer", "soft"], asked["arg"])
        # And a native world in the browser: its server comes too.
        self.assertEqual(["torirsserver", "page"], [one.name for one in self.plan(client="web").services])

    def test_the_page_of_a_2004_world_gets_its_servers_web_port(self):
        page = self.plan(profile=load_profile(cli.REPO_ROOT, "rs289lc-web")).services[-1]
        self.assertEqual(["--world", "80"], page.argv[-2:])

    def test_the_phone(self):
        plan = self.plan(client="android", args=["--gles3-zbuffer"])
        self.assertEqual(
            ["sh", v4.PHONE_SCRIPT, "start", "build/manifests/test-v4.ini", "cache.osrs243",
             v4.SERVER_PORT, "--renderer", "gles3"], plan.client_argv)
        self.refused("world of 2004", client="android", flavor="opt",
                     profile=load_profile(cli.REPO_ROOT, "rs289lc"))

    def test_a_recording_is_shown_and_needs_no_server(self):
        plan = self.plan(args=["--replay", "x.bin"])
        self.assertEqual([], plan.services)
        self.assertEqual(["--replay", "x.bin", "--show"], plan.client_argv[3:])
        self.refused("on the desktop only", client="web", args=["--replay", "x.bin"])

    def test_a_headless_run_ends(self):
        plan = self.plan(client="headless")
        self.assertEqual(["--frames", "60"], plan.client_argv[3:])
        self.assertEqual("dummy", plan.env["SDL_VIDEODRIVER"])
        with mock.patch.dict(os.environ, {"TORIRS_MAX_FRAMES": "9", "TORIRS_EXIT_BMP": "a.bmp"}):
            self.assertEqual(["--frames", "9", "--present-bmp", "a.bmp"],
                             self.plan(client="headless").client_argv[3:])

    def test_another_port_is_named_once(self):
        profile = load_profile(cli.REPO_ROOT, "osrs243-web")
        profile.apply_settings(["service:torirsserver.port=47001", "service:io_server.port=47002"])
        plan = self.plan(profile=profile)
        self.assertEqual(["47001", "47002"], [one.port for one in plan.services])
        self.assertIn("http://localhost:47002/", plan.url)
        self.assertIn(urllib.parse.quote_plus("ws://localhost:47001/"), plan.url)

    def test_what_holds_a_port_is_named_and_not_killed(self):
        plan = self.plan()
        with mock.patch.object(cli.supervisor, "port_holders", return_value=[77]), \
                mock.patch.object(cli.supervisor, "process_command", return_value="other server"), \
                mock.patch.object(cli.supervisor, "known_runs", return_value=[]), \
                mock.patch.object(cli.supervisor, "free_port") as kill, \
                mock.patch.object(cli.supervisor.subprocess, "Popen") as start:
            with self.assertRaisesRegex(LaunchError, "held by pid 77 .other server"):
                cli._run_plan(plan, mock.Mock())
            # Nor if it came while the client was built.
            with tempfile.TemporaryDirectory() as root, \
                    mock.patch.object(cli, "REPO_ROOT", root), \
                    contextlib.redirect_stderr(io.StringIO()):
                self.assertFalse(cli._start_services(plan))
        kill.assert_not_called()
        start.assert_not_called()

    def test_no_server_that_runs_is_stopped_for_the_build(self):
        with mock.patch.object(cli.supervisor, "image_holders", return_value=[]) as holders:
            self.assertTrue(cli._stop_what_the_build_rewrites(self.plan()))
        for call in holders.call_args_list:
            self.assertNotIn("torirsserver", str(call))

    def test_perfcheck_has_nothing_to_compare(self):
        said = io.StringIO()
        with contextlib.redirect_stderr(said):
            self.assertEqual(1, cli.main(["perfcheck", "--v4"]))
        self.assertIn("one software renderer", said.getvalue())

    def test_completion(self):
        def offered(*words):
            return [word for word, _ in completion.candidates(cli.REPO_ROOT, list(words))]
        self.assertIn("--v4", offered("run", "--"))
        self.assertIn("android", offered("run", "osrs243", "--v4", "--client", ""))
        self.assertNotIn("android", offered("run", "osrs243", "--client", ""))


class WithoutV4Test(unittest.TestCase):
    def test_the_plan_is_v3s(self):
        plan = cli.build_plan(load_profile(cli.REPO_ROOT, "osrs243"))
        self.assertEqual(("osrs243", "src", False), (plan.profile.name, plan.make_dir, plan.is_v4))
        self.assertEqual("embed", plan.manifest.transport)


@unittest.skipUnless(v4.has_client(cli.REPO_ROOT), "no v4 client in this checkout")
class ArgumentsTest(unittest.TestCase):
    """An argument that one of the clients gains or loses is noticed here."""

    def test_every_argument_of_v3_is_the_same_renamed_or_refused(self):
        v3_has = set(re.findall(r'"(--[a-z0-9-]+)"\) == 0', read("src/main/main_args.c")))
        v4_has = set(re.findall(r'"(--[a-z0-9-]+)"\) == 0', read("v4/platform/config.c")))
        self.assertIn("--window", v3_has & v4_has)
        known = v4_has | set(v4._RENAMED) | set(v4.NOT_IN_V4)
        self.assertEqual(set(), {one for one in v3_has - known
                                 if not one.startswith(v4._RENDERER_FLAGS)})
        self.assertEqual(set(), set(v4.NOT_IN_V4) & v4_has)
        self.assertLessEqual(set(v4._RENAMED.values()), v4_has)


if __name__ == "__main__":
    unittest.main()
