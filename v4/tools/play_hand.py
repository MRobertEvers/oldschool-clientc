"""A hand for v4, or v3: it starts a server and clients of its own, and plays them over their agent ports
(v4/platform/agent_port.h, docs/AGENT_API.md) as a person would: it looks for a thing, points at it, clicks.

    from play_hand import World
    world = World("/some/folder")            its server, saves, settings and pictures are all in there
    p = world.client("anna", x=3222, z=3218)
    p.login(); p.npc("Hans", "Talk-to"); p.shot("hans")

play_through.py plays the long session with it. Nothing of the owner's is read or written: the server has saves of its
own, and each client its own settings.
"""
import glob, os, re, socket, subprocess, sys, threading, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "agent"))
import torirs_agent

EMPTY = 6512  # the obj that scripts put into an empty cell
LINKED = ("OSRS-Content", "assets", "blobs", "cache.osrs243", "manifests", "revconfig", "src")


def main_checkout():
    """A worktree has no content of its own: links to that are made from the repository."""
    common = subprocess.run(["git", "-C", ROOT, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                            capture_output=True, text=True).stdout.strip()
    return os.path.dirname(common)


class Proxy:
    """Between a client and the server, so that the link can be pulled out."""

    def __init__(self, port, to):
        self.to, self.pairs, self.refuses = to, [], False
        self.kept = None  # a list gets the first bytes that the server sends, of every link
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(("127.0.0.1", port))
        self.listener.listen(8)
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            client, _ = self.listener.accept()
            if self.refuses:
                client.close()
                continue
            try:
                server = socket.create_connection(("127.0.0.1", self.to))
            except OSError:
                client.close()
                continue
            self.pairs.append((client, server))
            for a, b in ((client, server), (server, client)):
                a.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                threading.Thread(target=self.copy, args=(a, b), daemon=True).start()

    def copy(self, a, b):
        try:
            while True:
                data = a.recv(65536)
                if not data:
                    break
                if self.kept is not None and len(self.kept) < 40 and any(a is pair[1] for pair in self.pairs):
                    self.kept.append((round(time.time() % 1000, 3), len(data), data[:60].hex()))
                b.sendall(data)
        except OSError:
            pass
        for s in (a, b):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def cut(self):
        """The cable is out: both ends see the link closed."""
        for pair in self.pairs:
            for s in pair:
                try:
                    s.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
        self.pairs = []


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def build_window_hand(folder):
    """window_hand.c as a library, for SDL as this machine has it."""
    source, mac = os.path.join(ROOT, "v4", "tools", "window_hand.c"), sys.platform == "darwin"
    library = os.path.abspath("%s/window_hand.%s" % (folder, "dylib" if mac else "so"))
    if not os.path.exists(library) or os.path.getmtime(library) < os.path.getmtime(source):
        flags = subprocess.run(["sdl2-config", "--cflags"], capture_output=True, text=True, check=True).stdout.split()
        shared = ["-dynamiclib", "-undefined", "dynamic_lookup"] if mac else ["-shared", "-fPIC"]
        subprocess.run(["cc", "-O1", *shared, *flags, "-o", library, source], check=True)
    return library


class WindowInput:
    """In the place of torirs_agent.Client: the mouse and the keys go in through the client's window, as a person's do
    (window_hand.c). The rest is asked as ever. Coordinates are the canvas's, as with the agent port."""
    BUTTONS = {None: 1, "left": 1, "middle": 2, "right": 3}
    MODS = {"shift": (0x0001, "Left Shift"), "ctrl": (0x0040, "Left Ctrl"), "alt": (0x0100, "Left Alt")}
    KEYS = {"shift": "Left Shift", "ctrl": "Left Ctrl", "alt": "Left Alt", "pageup": "PageUp", "pagedown": "PageDown"}

    def __init__(self, port_file, hand_port_file):
        self.agent = torirs_agent.Client(port_file=port_file)
        end = time.time() + 10
        while not os.path.exists(hand_port_file) or not open(hand_port_file).read().endswith("\n"):
            if time.time() > end:
                raise SystemExit("window_hand does not listen: %s" % hand_port_file)
            time.sleep(.05)
        self.link = socket.create_connection(("127.0.0.1", int(open(hand_port_file).read())), 60)
        self.answers = self.link.makefile("r")

    def __getattr__(self, name):
        return getattr(self.agent, name)

    def send_commands(self, *lines):
        for line in lines:
            self.link.sendall((line + "\n").encode())
            answer = self.answers.readline().strip()
            if answer != "ok":
                return answer  # what was asked: the size

    def find_window_point(self, x, y):
        """The point of the window where that pixel of the canvas is drawn."""
        hello = self.agent.hello()
        w, h = hello["surface"]["w"], hello["surface"]["h"]
        # v3 does not say; without plugins it fills its window.
        left, top, wide, high = hello.get("in_window") or [0, 0, *map(int, self.send_commands("size").split())]
        return "%d %d" % (left + (2 * x + 1) * wide // (2 * w), top + (2 * y + 1) * high // (2 * h))

    def wait_for_picture(self):
        """What was done is in the picture."""
        return self.agent.wait(frames=2)

    def add_modifiers(self, mods, lines):
        bits = sum(self.MODS[m][0] for m in mods or ())
        return ["press %d %s" % (bits, self.MODS[m][1]) for m in mods or ()] + lines + \
               ["release 0 %s" % self.MODS[m][1] for m in mods or ()]

    def mouse(self, x, y, action="click", button=None, mods=None):
        at, which = self.find_window_point(x, y), self.BUTTONS[button]
        down, up = "down %d %s" % (which, at), "up %d %s" % (which, at)
        lines = {"move": [], "down": [down], "up": [up], "click": [down, "wait 60", up],
                 "double": [down, "wait 50", up, "wait 60", down, "wait 50", up]}[action]
        self.send_commands(*self.add_modifiers(mods, ["move " + at, "wait 40"] + lines))
        return self.wait_for_picture()

    def drag(self, start, end, steps=None, button=None, mods=None):
        steps, which = steps or 12, self.BUTTONS[button]
        way = [self.find_window_point(*(round(a + (b - a) * i / steps) for a, b in zip(start, end)))
               for i in range(steps + 1)]
        lines = ["move " + way[0], "wait 40", "down %d %s" % (which, way[0]), "wait 40"]
        for at in way[1:]:
            lines += ["move " + at, "wait 25"]
        self.send_commands(*self.add_modifiers(mods, lines + ["wait 40", "up %d %s" % (which, way[-1])]))
        return self.wait_for_picture()

    def wheel(self, x, y, notches, mods=None):
        at = self.find_window_point(x, y)
        self.send_commands(*self.add_modifiers(mods, ["move " + at, "wait 40", "wheel %s %d" % (at, notches)]))
        return self.wait_for_picture()

    def key(self, chord, action=None, hold=None):
        *mods, name = chord.split("+") if chord != "+" else ["+"]
        name = self.KEYS.get(name, name)
        bits = sum(self.MODS[m][0] for m in mods)
        # A key that writes a letter does so where one types, whoever it is meant for.
        letter = name if len(name) == 1 else " " if name == "space" else ""
        press = ["press %d %s" % (bits, name)] + (["text %d" % ord(letter)] if letter and not bits & 0x0140 else [])
        release = ["release %d %s" % (bits, name)]
        lines = press if action == "down" else release if action == "up" else \
            press + ["wait %d" % (20 * (hold or 2))] + release
        self.send_commands(*self.add_modifiers(mods, lines))
        return self.wait_for_picture()

    def type(self, text):
        names = {"\n": "Return", "\t": "Tab", " ": "Space"}
        for c in text:
            shift = c.isupper() or c in '~!@#$%^&*()_+{}|:"<>?'
            lines = ["press %d %s" % (shift, names.get(c, c.lower()))] + ([] if c in "\n\t" else ["text %d" % ord(c)])
            lines += ["wait 25", "release %d %s" % (shift, names.get(c, c.lower())), "wait 15"]
            self.send_commands(*self.add_modifiers(["shift"] if shift else [], lines))
        return self.wait_for_picture()


class World:
    """A server of its own, and the clients that play on it. `window_input`: their mouse and keys go in through their
    windows, and not behind them on the command bus. `checkout`: whose content, cache and server."""

    def __init__(self, folder, server=None, client=None, reference=None, window_input=False, checkout=None):
        self.folder = os.path.abspath(folder)
        self.window_input = window_input
        self.main = os.path.abspath(checkout) if checkout else main_checkout()
        self.server_binary = os.path.abspath(server) if server else self.main + "/src/build_opt/torirsserver"
        self.v4 = client or ROOT + "/v4/build/dev/torirs4"
        self.v3 = reference or self.main + "/build/v3_reference/src/torirs_ref"
        self.port = free_port()
        self.process, self.clients = None, []
        os.makedirs(self.folder + "/saves", exist_ok=True)
        os.makedirs(self.folder + "/shots", exist_ok=True)

    def start(self, development=True):
        """Not `development`: the server keeps a player whose link is lost, and logs one out who does nothing."""
        here = self.folder + "/server"
        os.makedirs(here, exist_ok=True)
        for name in LINKED:
            if not os.path.lexists(here + "/" + name):
                os.symlink(self.main + "/" + name, here + "/" + name)
        env = dict(os.environ, TORIRSSERVER_SAVES=self.folder + "/saves", TORIRSSERVER_STAFF_LEVEL="2",
                   TORIRS_ACCOUNT_SERVER="127.0.0.1:%d" % free_port(),
                   TORIRSSERVER_REVCONFIG="revconfig/osrs243/client_revconfig_osrs243.ini", TORIRSSERVER_TRACE_IN="1")
        self.log = open(self.folder + "/server.log", "wb")
        if not development:
            del env["TORIRS_ACCOUNT_SERVER"]  # it is one itself, on its usual port
        self.here, self.env = here, env
        command = [self.server_binary, str(self.port), "--rev", "osrs243"] + (["--dev"] if development else [])
        self.process = subprocess.Popen(command, cwd=here, env=env, stdin=subprocess.DEVNULL, stdout=self.log,
                                        stderr=subprocess.STDOUT)
        began = time.time()
        while time.time() - began < 180:
            if self.process.poll() is not None:
                raise SystemExit("the server has ended: %s/server.log" % self.folder)
            try:
                socket.create_connection(("127.0.0.1", self.port), 1).close()
                return round(time.time() - began, 1)
            except OSError:
                time.sleep(.3)
        raise SystemExit("the server does not listen: %s/server.log" % self.folder)

    def count_buttons(self):
        """How many clicks on components the server has heard of, from all its clients."""
        with open(self.folder + "/server.log", errors="replace") as f:
            return sum(" IF_BUTTON" in line for line in f)

    def make_account(self, name, password="test1234"):
        """For a server that checks passwords."""
        return subprocess.run([self.server_binary, "--account", "create", name], cwd=self.here, env=self.env,
                              input=password + "\n", capture_output=True, text=True)

    def stop(self):
        for one in self.clients:
            one.end()
        if self.process and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(30)
            except subprocess.TimeoutExpired:
                self.process.kill()

    def save(self, name, x=3222, z=3218, level=0, carries=(), stats=None):
        """Somebody past the tutorial who has never played, at x, z."""
        text = open(self.main + "/test/quests/fixtures/fresh_lumbridge.ini").read()
        text = text.replace("name = fresh_lumbridge", "name = %s\ndisplay_name = %s" % (name, name))
        text = text[:text.index("[inv]")] + "[inv]\n" + "".join("%d = %s\n" % i for i in enumerate(carries))
        for key, value in (("x", x), ("z", z), ("level", level)):
            text = re.sub(r"(?m)^%s = .*$" % key, "%s = %s" % (key, value), text)
        with open(self.folder + "/saves/%s.ini" % name, "w") as f:
            f.write(text)

    def client(self, name, window="765x503", which="v4", plugins=False, autologin=False, extra=(), renderer="gl3"):
        one = Client(self, name, window, which, plugins, autologin, extra, renderer)
        self.clients.append(one)
        return one


class Fault(Exception):
    pass


class Client:
    def __init__(self, world, name, window, which, plugins, autologin, extra, renderer):
        self.world, self.name, self.which = world, name, which
        self.own = "%s/%s_%s" % (world.folder, which, name)
        os.makedirs(self.own, exist_ok=True)
        self.proxy = Proxy(0, world.port)
        self.arguments = (window, plugins, autologin, tuple(extra), renderer)
        self.start()

    def manifest(self):
        text = open(self.world.main + "/manifests/manifest_osrs243.ini").read()
        text = text.replace("port=43596", "port=%d" % self.proxy.port).replace("host=localhost", "host=127.0.0.1")
        text = text.replace("dir=../cache.osrs243.sparse", "dir=%s/cache.osrs243" % self.world.main)
        text = text.replace("=../revconfig", "=%s/revconfig" % self.world.main)
        with open(self.own + "/manifest.ini", "w") as f:
            f.write(text)
        return self.own + "/manifest.ini"

    def start(self):
        window, plugins, autologin, extra, renderer = self.arguments
        env = dict(os.environ, TORIRS_WINDOW_HIDDEN="1", SDL_AUDIODRIVER="dummy", TORIRS_HIDPI="0",
                   TORIRS_PREFS=self.own + "/preferences.ini", TORIRS_PLUGIN_PREFS=self.own + "/plugins.ini",
                   TORIRS_ACCOUNTS=self.own + "/accounts.ini", TORIRS_V4_RUNS=self.own + "/runs",
                   TORIRS_MAPED_NO_EXTERNAL_EDITOR="1", TORIRS_HEADLESS_AUDIO="1")
        if not plugins:
            env["TORIRS_PLUGINS"] = "0"
        # One for each start: a client that ends late takes its own away with it, and not the next one's.
        for old in glob.glob(self.own + "/agent.*.port"):
            os.unlink(old)
        self.told = "%s/agent.%d.port" % (self.own, time.time() * 1000)
        command = [self.world.v4 if self.which == "v4" else self.world.v3, "--manifest", self.manifest(),
                   "--window", window, "--agent-port", "0", "--agent-port-file", self.told, *extra]
        if self.which == "v4":
            command += ["--renderer", renderer]
        elif renderer == "soft":
            command += ["--soft3d"]
        if self.world.window_input:
            env["WINDOW_HAND_PORT_FILE"] = self.told + ".hand"
            env["DYLD_INSERT_LIBRARIES" if sys.platform == "darwin" else "LD_PRELOAD"] = \
                build_window_hand(self.world.folder)
        if autologin:
            command += ["--user", self.name, "--password" if self.which == "v4" else "--pass", "test"]
        self.log = open(self.own + "/client.log", "ab")
        self.process = subprocess.Popen(command, cwd=self.world.main if self.which == "v4" else
                                        os.path.dirname(os.path.dirname(self.world.v3)), env=env,
                                        stdin=subprocess.DEVNULL, stdout=self.log, stderr=subprocess.STDOUT)
        began = time.time()
        while not os.path.exists(self.told) or not open(self.told).read().strip():
            if self.process.poll() is not None or time.time() - began > 60:
                raise SystemExit("%s did not come up: %s/client.log" % (self.which, self.own))
            time.sleep(.1)
        self.agent = torirs_agent.Client(port_file=self.told)

    def end(self):
        """As by the window's close box."""
        if self.process.poll() is not None:
            return self.process.returncode
        try:
            self.agent.quit()
            return self.process.wait(20)
        except Exception:
            self.process.kill()
            return self.process.wait(10)


class Hand:
    """What a person does with one client. `attach` takes one that runs already."""

    def __init__(self, port_file, shots):
        by_window = port_file + ".hand"
        self.a = WindowInput(port_file, by_window) if os.path.exists(by_window) else \
            torirs_agent.Client(port_file=port_file)
        self.shots = shots

    # ---- time and pictures ----

    def rest(self, seconds):
        time.sleep(seconds)

    def until(self, what, seconds=10, every=.1):
        """What `what()` answers as soon as that is something; else None."""
        end = time.time() + seconds
        while True:
            found = what()
            if found:
                return found
            if time.time() > end:
                return None
            time.sleep(every)

    def shot(self, name):
        return self.a.shot("%s/%s.png" % (self.shots, name))["path"]

    def resize(self, width, height):
        """The window, as if its corner was dragged; the canvas that came of it."""
        r = self.a.request("resize", w=width, h=height)
        self.rest(1.0)
        return r["w"], r["h"]

    # ---- what is there ----

    def game(self, **more):
        return self.a.request("game", **more)

    def player(self):
        return self.game(chat_lines=0).get("player") or {}

    def tile(self):
        p = self.player()
        return (p.get("x"), p.get("z"), p.get("level"))

    def said(self, since=0, lines=60):
        """The lines of the chat box after that serial."""
        return [l["text"] for l in self.game(chat_lines=lines)["chat"] if l.get("serial", 0) > since]

    def cursor(self):
        return self.game(chat_lines=0)["chat_cursor"]

    def components(self, group=None, text=None):
        return self.a.request("components", group=group, text=text)["components"]

    def component(self, group, component, child=None):
        for c in self.components(group):
            if c["component"] == component and (child is None or c["child"] == child):
                return c
        return None

    # ---- the mouse and the keys ----

    def click(self, x, y, button=None, mods=None, rest=.3):
        self.a.mouse(x, y, action="move")
        self.a.mouse(x, y, button=button, mods=mods)
        self.rest(rest)

    def click_component(self, c, **more):
        x, y, w, h = c["rect"]
        self.click(x + w // 2, y + h // 2, **more)

    def key(self, chord, rest=.3, **more):
        self.a.key(chord, **more)
        self.rest(rest)

    def type(self, text, rest=.3):
        self.a.type(text)
        self.rest(rest)

    def say(self, text, rest=1.0):
        """Into the chat box, as typed."""
        self.type(text + "\n", rest)

    def chat_line_takes_letters(self):
        """By typing one and taking it away again."""
        def line():
            return " ".join(c.get("text", "") for c in self.components(162) if c.get("text", "").endswith("*"))

        before = line()
        self.type("x", .3)
        if line() == before:
            return False
        self.key("backspace", .2)
        return True

    def look_down(self, seconds=1.2):
        """The camera as high as it goes: walls hide least then."""
        self.a.key("up", action="down")
        self.rest(seconds)
        self.a.key("up", action="up")

    def rows(self, x, y):
        """The menu there."""
        self.a.mouse(x, y, action="move")
        self.a.wait(frames=2)
        self.a.mouse(x, y, button="right")
        self.a.wait(frames=2)
        return self.game(chat_lines=0)["minimenu"].get("entries", [])

    def close_menu(self):
        if self.game(chat_lines=0)["minimenu"]["visible"]:
            self.a.mouse(3, 3, action="move")
            self.a.wait(frames=3)

    def choose(self, x, y, *words, rest=.3):
        """The first row of the menu there that begins with the first of the words and has them all. None: there is
        none."""
        for row in self.rows(x, y):
            if row["text"].lower().startswith(words[0].lower()) and \
                    all(re.search(r"(?<!\w)%s(?![\w-])" % re.escape(w), row["text"], re.I) for w in words):
                self.click_component(row, rest=rest)
                return row["text"]
        self.close_menu()
        return None

    # ---- the side panel ----

    def tab(self, name):
        """By its stone: "Inventory", "Magic", "Settings" ..."""
        for c in self.components(self.frame()):
            if any(name.lower() in o.lower() for o in c["ops"]) and c["kind"] == 15:
                self.click_component(c, rest=.5)
                return True
        return False

    def frame(self):
        """The gameframe that is open: 161 resizable classic, 164 modern, 548 fixed."""
        for group in (161, 164, 548):
            if self.components(group):
                return group
        return None

    def carried(self, group=149, component=None):
        """{slot: (obj, count)} of the inventory, which must be open; or of one component of a group that shows two."""
        return {c["child"]: (c["obj"], c["count"]) for c in self.components(group)
                if component in (None, c["component"]) and c.get("obj", -1) >= 0 and c["obj"] != EMPTY and c["child"] >= 0}

    def slot(self, obj, group=149):
        """The component of the first cell with that obj."""
        for c in self.components(group):
            if c.get("obj", -1) == obj:
                return c
        return None

    def item_row(self, obj, *words, group=149, rest=.7):
        """A row of the menu of an item that one carries."""
        c = self.slot(obj, group)
        if not c:
            return None
        x, y, w, h = c["rect"]
        return self.choose(x + w // 2, y + h // 2, *words, rest=rest)

    def use_item(self, obj):
        """"Use ... with": the next click is for what it is used on."""
        return self.item_row(obj, "Use", rest=.3)

    # ---- the world ----

    def _near(self, list_name, name, **more):
        here = self.tile()
        # What lies on a bridge, and over water, is a level higher in the map than it is played on.
        levels = (here[2], (here[2] or 0) + 1) if list_name == "locs" else (here[2],)
        found = [e for e in self.a.request(list_name, name=name, limit=6000, **more)[list_name]
                 if e["level"] in levels and (list_name != "locs" or e["ops"])]
        return sorted(found, key=lambda e: (abs(e["x"] - (here[0] or 0)) + abs(e["z"] - (here[1] or 0)), e["level"]))

    def npcs(self, name=None):
        return self._near("npcs", name)

    def locs(self, name=None):
        return self._near("locs", name)

    def items(self, name=None):
        return self._near("items", name)

    def players(self, name=None):
        return self._near("players", name)

    def use(self, list_name, name, *words, tries=8, rest=1.0, where=None):
        """A row of the menu of the nearest one that is in view. None: there was none."""
        for _ in range(tries):
            for e in self._near(list_name, name):
                if not e["visible"] or (where and not where(e)):
                    continue
                x, y = e["screen"]
                for dy in (0, 12, -14, 26):
                    done = self.choose(x, y + dy, *words, rest=rest)
                    if done:
                        return done
            self.rest(.4)
        return None

    def npc(self, name, *words, **more):
        return self.use("npcs", name, *(words or ("Talk-to",)), name, **more)

    def loc(self, name, *words, **more):
        return self.use("locs", name, *words, **more)

    def item(self, name, *words, **more):
        return self.use("items", name, *(words or ("Take",)), **more)

    def walk(self, x, z, seconds=25, near=1):
        """On the ground, click after click, as far as each one shows. True: there."""
        end = time.time() + seconds
        while time.time() < end:
            here = self.tile()
            if here[0] is None:
                return False
            if max(abs(here[0] - x), abs(here[1] - z)) <= near:
                return True
            for part in (1, .75, .5, .33):
                tx, tz = round(here[0] + (x - here[0]) * part), round(here[1] + (z - here[1]) * part)
                spot = self.a.call("tile_to_screen", x=tx, z=tz)
                if spot.get("ok") and spot.get("visible"):
                    if self.choose(spot["x"], spot["y"], "Walk here", rest=.6):
                        break
            else:  # it lies behind the chat box or out of the picture
                self.walk_by_minimap(x - here[0], z - here[1])
            self.until(lambda: self.player().get("idle"), 8)
        return False

    def walk_by_minimap(self, east, north):
        """So many tiles, or as far as the minimap shows."""
        for c in self.components(self.frame()):
            if "Look North" in c["ops"] and self.game(chat_lines=0)["camera"][0] != 0:
                self.click_component(c, rest=1.2)
        x, y, w, h = next(c["rect"] for c in self.components() if c["kind"] == 2)
        far = max(abs(east), abs(north), 1)
        part = min(1, 14 / far)
        self.click(x + w // 2 + round(east * part * 4), y + h // 2 - round(north * part * 4), rest=.8)

    def stand_still(self, seconds=20):
        self.rest(.7)
        return self.until(lambda: self.player().get("idle"), seconds)

    # ---- dialogue ----

    def dialogue(self):
        now = self.game(chat_lines=0)
        return now if now.get("page") or now.get("dialog") else None

    def talk_through(self, *answers, most=40):
        """Reads the pages with Space; at a choice takes the next of `answers` (a word of it, or its number). Returns
        all that was said."""
        heard, answers = [], list(answers)
        for _ in range(most):
            now = self.until(self.dialogue, 3)
            if not now:
                break
            if now.get("dialog"):
                options = now["dialog"]["options"]
                want = answers.pop(0) if answers else len(options)  # the last one says goodbye
                pick = want if isinstance(want, int) else \
                    next((i + 1 for i, o in enumerate(options) if want.lower() in o.lower()), None)
                heard.append("? " + " | ".join(options) + " -> %s" % (want,))
                if not pick:
                    break
                self.key(str(pick), .7)
            else:
                heard.append("%s: %s" % (now["page"].get("speaker", now["page"]["kind"]), now["page"]["text"]))
                self.key("space", .7)
        return heard

    # ---- login ----

    def login(self, name, password="test", seconds=60):
        """By typing on the title, up to the picture of the world. True: they are there."""
        self.a.wait(until="ready", timeout_ms=90000)
        if self.game(chat_lines=0)["screen"] == "title":
            width = self.a.hello()["surface"]["w"]
            self.click(width // 2 + 80, 292, rest=.5)
            self.type(name)
            self.key("tab")
            self.type(password)
            self.click(width // 2 - 80, 322)
        return self.enter(seconds)

    def enter(self, seconds=60):
        """From the welcome screen into the world."""
        if not self.until(lambda: self.game(chat_lines=0)["logged_in"], seconds):
            return False
        play = self.until(lambda: self.components(378, "CLICK HERE TO PLAY"), 5)
        if play:
            self.rest(.5)
            self.click_component(play[0], rest=1)
        return bool(self.until(lambda: self.player().get("x"), 10))


def attach(folder, name, which="v4"):
    end = time.time() + 30
    while True:
        told = sorted(glob.glob("%s/%s_%s/agent.*.port" % (folder, which, name)))
        if told and open(told[-1]).read().strip():
            return Hand(told[-1], folder + "/shots")
        if time.time() > end:
            raise SystemExit("%s %s is not running" % (which, name))
        time.sleep(.1)
