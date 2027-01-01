"""Plays the scenes of compare_clicks.py in v3 and records them: what the mouse and the keys did, what the server sent
(TORIRS_CMD_RECORD) and what v3 sent. It has a server of its own, whose accounts it makes up, and a hidden, silent v3.

    python3 v4/tools/clicks_v3.py NAME... | all      into v4/build/clicks, some 20 s a scene, five side by side
"""
import os, re, socket, subprocess, sys, threading, time, traceback

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "v4", "build", "clicks")
SERVER = os.path.join(ROOT, "src", "build_opt", "torirsserver")
REFERENCE = os.path.join(ROOT, "build", "v3_reference")
PORT = 47881
sys.path.insert(0, os.path.join(ROOT, "tools", "agent"))
import torirs_agent

# Both clients log in with the same key, so that the server's bytes in v3's recording can be read by v4 too.
# (v3_reference draws its key from rand(), and a later client from the system: src/net/system_random.c.)
RAND = """
#include <stdlib.h>
static int fixed(void) { return 4711; }
static void fixed_words(void* to, size_t size) { for( size_t i = 0; i < size / 4; i++ ) ((int*)to)[i] = 4711; }
#define SWAP __attribute__((used, section("__DATA,__interpose"))) static struct { void const* to; void const* from; } const
SWAP swap = { (void*)fixed, (void*)rand };
SWAP swap_words = { (void*)fixed_words, (void*)arc4random_buf };
"""
CARRIES = {0: "tinderbox 1", 1: "logs 1", 2: "bronze_dagger 1", 3: "bread 3", 4: "airrune 100", 5: "mindrune 100", 6: "coins 1000", 7: "knife 1"}


def shim():
    lib = OUT + "/random.dylib"
    if not os.path.exists(lib):
        os.makedirs(OUT, exist_ok=True)
        subprocess.run(["cc", "-dynamiclib", "-x", "c", "-o", lib, "-"], input=RAND, text=True, check=True)
    return lib


def save(name, x, z):
    """Somebody new at x, z."""
    text = open(ROOT + "/test/quests/fixtures/fresh_lumbridge.ini").read()
    text = text.replace("name = fresh_lumbridge", "name = %s\ndisplay_name = %s" % (name, name))
    text = text[:text.index("[inv]")] + "[inv]\n" + "".join("%d = %s\n" % i for i in CARRIES.items())
    for key, value in (("x", x), ("z", z)):
        text = re.sub(r"(?m)^%s = .*$" % key, "%s = %s" % (key, value), text)
    os.makedirs(OUT + "/saves", exist_ok=True)
    open(OUT + "/saves/%s.ini" % name, "w").write(text)


def server():
    """In a directory of its own: it writes where it runs, and in the repository that is the owner's."""
    here = OUT + "/server"
    os.makedirs(here, exist_ok=True)
    for name in ("OSRS-Content", "assets", "blobs", "cache.osrs243", "manifests", "revconfig", "src"):
        if not os.path.lexists(here + "/" + name):
            os.symlink(ROOT + "/" + name, here + "/" + name)
    env = dict(os.environ, TORIRSSERVER_SAVES=OUT + "/saves", TORIRSSERVER_STAFF_LEVEL="2",
               TORIRS_ACCOUNT_SERVER="127.0.0.1:%d" % (PORT + 1),
               TORIRSSERVER_REVCONFIG="revconfig/osrs243/client_revconfig_osrs243.ini")
    return subprocess.Popen([SERVER, str(PORT), "--rev", "osrs243", "--dev"], cwd=here, env=env,
                            stdin=subprocess.DEVNULL, stdout=open(OUT + "/server.log", "wb"), stderr=subprocess.STDOUT)


def wait_port(port, secs=100):
    t = time.time()
    while time.time() - t < secs:
        try:
            socket.create_connection(("127.0.0.1", port), 1).close(); return round(time.time() - t, 1)
        except OSError: time.sleep(.3)
    raise SystemExit("no port %d" % port)


class Proxy:
    """Keeps every byte from the client, a file for each connection."""
    def __init__(self, port, to, out):
        self.to, self.out, self.n = to, out, 0
        self.s = socket.socket(); self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(("127.0.0.1", port)); self.s.listen(5)
        threading.Thread(target=self.run, daemon=True).start()
    def run(self):
        while True:
            c, _ = self.s.accept()
            try: d = socket.create_connection(("127.0.0.1", self.to))
            except OSError: c.close(); continue
            self.n += 1
            f = open("%s.%d" % (self.out, self.n), "wb", buffering=0)
            threading.Thread(target=self.pump, args=(c, d, f), daemon=True).start()
            threading.Thread(target=self.pump, args=(d, c, None), daemon=True).start()
    def pump(self, a, b, f):
        try:
            while True:
                x = a.recv(65536)
                if not x: break
                if f: f.write(x)
                b.sendall(x)
        except OSError: pass
        for s in (a, b):
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass


def manifest(port, out):
    text = open(ROOT + "/manifests/manifest_osrs243.ini").read()
    text = text.replace("port=43596", "port=%d" % port).replace("dir=../cache.osrs243.sparse", "dir=%s/cache.osrs243" % ROOT)
    text = text.replace("=../revconfig", "=%s/revconfig" % ROOT)
    open(out, "w").write(text)
    return out


def v3(scene, port):
    """It and its agent (docs/AGENT_API.md), with settings of its own."""
    own = OUT + "/v3_" + scene
    os.makedirs(own, exist_ok=True)
    env = dict(os.environ, TORIRS_WINDOW_HIDDEN="1", SDL_AUDIODRIVER="dummy", TORIRS_PLUGINS="0", TORIRS_HIDPI="0",
               TORIRS_MAPED_NO_EXTERNAL_EDITOR="1", TORIRS_CMD_RECORD="%s/%s.trscmd" % (OUT, scene),
               DYLD_INSERT_LIBRARIES=shim(), TORIRS_PREFS=own + "/preferences.ini",
               TORIRS_PLUGIN_PREFS=own + "/plugins.ini", TORIRS_EDITOR_LAYOUT=own + "/layout.ini",
               TORIRS_EDITOR_HOTKEYS=own + "/hotkeys.ini", TORIRS_EDITOR_PREFS=own + "/editor.ini",
               TORIRS_EDITOR_RECENT=own + "/recent.ini")
    told = own + "/agent.port"
    if os.path.exists(told):
        os.unlink(told)
    p = subprocess.Popen([REFERENCE + "/src/torirs_ref", "--manifest", manifest(port, own + "/manifest.ini"), "--soft3d",
                          "--window", "765x503", "--agent-port", "0", "--agent-port-file", told,
                          "--user", who(scene), "--pass", "test"], cwd=REFERENCE, env=env,
                         stdin=subprocess.DEVNULL, stdout=open(own + "/v3.log", "wb"), stderr=subprocess.STDOUT)
    began = time.time()
    while not os.path.exists(told) or not open(told).read().strip():
        if p.poll() is not None or time.time() - began > 40:
            p.kill()
            raise SystemExit("clicks_v3: v3 did not come up, see %s/v3.log" % own)
        time.sleep(.1)
    return p, torirs_agent.Client(port_file=told)


def who(scene):
    return "p" + scene[:8]


class Hand:
    def __init__(s, a): s.a = a; s.say = []
    def rest(s, t=.7): time.sleep(t)
    def click(s, x, y, t=.8, **k): s.a.mouse(x, y, action="move"); time.sleep(.08); s.a.mouse(x, y, **k); time.sleep(t)
    def entries(s): return s.a.request("game")["minimenu"].get("entries", [])
    def row(s, x, y, *labels, t=.8):
        """Right click, and the first row that has one of the labels."""
        s.a.mouse(x, y, action="move"); time.sleep(.08); s.a.mouse(x, y, button="right"); time.sleep(.12)
        rows = s.entries()
        for l in labels:
            for r in rows:
                if l.lower() in r["text"].lower():
                    X, Y, W, H = r["rect"]; s.a.mouse(X + W // 2, Y + H // 2, action="move"); time.sleep(.08); s.a.mouse(X + W // 2, Y + H // 2); time.sleep(t)
                    s.say.append(r["text"]); return True
        s.a.mouse(3, 330); time.sleep(.12)   # away: the menu closes
        return False
    def find(s, *labels, t=.8, box=(20, 20, 500, 330), step=34):
        for y in range(box[3] - 10, box[1], -step):
            for x in range(box[0] + 10, box[2], step):
                s.a.mouse(x, y, action="move"); time.sleep(.045)
                if s.row_quick(x, y, labels, t): return True
        s.say.append("NOT FOUND %s" % (labels,)); return False
    def row_quick(s, x, y, labels, t):
        s.a.mouse(x, y, button="right"); rows = s.entries()
        for l in labels:
            for r in rows:
                if l.lower() in r["text"].lower():
                    X, Y, W, H = r["rect"]; s.a.mouse(X + W // 2, Y + H // 2, action="move"); time.sleep(.06); s.a.mouse(X + W // 2, Y + H // 2); time.sleep(t)
                    s.say.append(r["text"]); return True
        s.a.mouse(3, 335, action="move"); time.sleep(.045)  # so far off that it closes
        return False
    def tile(s, x, z, dx=0, dy=0):
        r = s.a.request("tile_to_screen", x=x, z=z); return (r["x"] + dx, r["y"] + dy) if "x" in r else None
    def slot(s, n): return 580 + 42 * (n % 4), 230 + 36 * (n // 4)
    def key(s, c, t=.4, **k): s.a.key(c, **k); time.sleep(t)
    def type(s, x, t=.5): s.a.type(x); time.sleep(t)
    def game(s): return s.a.request("game")
    def npc(s, name, t=1.0, label=None):
        for _ in range(12):
            l = [n for n in s.a.request("npcs", name=name, limit=20)["npcs"] if n.get("visible")]
            if l:
                x, y = l[0]["screen"]
                if label: 
                    if s.row(x, y, label, t=t): return True
                else: s.click(x, y, t); return True
            time.sleep(.3)
        s.say.append("NO NPC " + name); return False
TAB = {"inv": (645, 186), "equip": (678, 186), "magic": (744, 186), "logout": (645, 484), "prayer": (711, 186), "settings": (678, 484), "combat": (545, 186), "emote": (711, 484)}
def walk(h):
    h.click(150, 250, 3.5); h.click(400, 280, 3.5); h.click(300, 120, 5); h.row(200, 240, "Walk here", t=1.5)
    h.a.mouse(330, 240, mods=["ctrl"]); h.rest(1.2)
def minimap(h):
    h.click(690, 110, 2); h.click(640, 60, 2); h.click(710, 60, 1); h.click(604, 22, .8); h.click(240, 200, 1)
def camera(h):
    h.key("left", .3, action="down"); h.rest(.8); h.key("left", .3, action="up")
    h.key("up", .3, action="down"); h.rest(.6); h.key("up", .3, action="up")
    h.click(250, 220, 1.2); h.a.wheel(250, 200, 3); h.rest(.4); h.click(120, 260, 1.2); h.a.wheel(250, 200, -5); h.rest(.4); h.click(400, 200, 1.2)
    h.a.drag([250, 200], [330, 160], button="middle"); h.rest(.4); h.click(250, 180, 1.2)
def door(h):
    h.find("Open", "Close", t=2.5); h.find("Close", "Open", t=2.5)
def talk(h):
    h.npc("Cook", 2.5, "Talk-to Cook"); 
    for i in range(3): h.key("space", 1.3)
    h.say.append(str(h.game().get("dialog"))[:120]); h.click(260, 405, 1.5); h.key("space", 1.3); h.click(260, 460, 1.3)
def answer(h):
    h.npc("Cook", 2.5, "Talk-to Cook"); h.click(300, 458, 1.3); h.click(300, 458, 1.3); h.key("2", 1.5); h.click(300, 458, 1.3)
def bank(h):
    h.find("Bank Bank", "Bank Bank booth", t=3, step=26)
    h.click(580, 230, 1); h.row(622, 230, "Deposit-All", "Deposit", t=1); h.click(622, 266, 1)
    h.click(92, 95, 1); h.row(140, 95, "Withdraw-1", t=1); h.a.drag([92, 95], [188, 95], steps=14); h.rest(1); h.click(495, 20, 1); h.key("escape", 1)
def drag(h):
    h.click(*TAB["inv"]); h.a.drag(list(h.slot(0)), list(h.slot(10)), steps=14); h.rest(1.2); h.a.drag(list(h.slot(1)), list(h.slot(2)), steps=14); h.rest(1.2)
    h.a.drag(list(h.slot(3)), [300, 200], steps=14); h.rest(1)
def use(h):
    h.click(*TAB["inv"]); h.click(*h.slot(0), .8); h.click(*h.slot(1), 1.6); h.row(*h.slot(7), "Use", t=.6); h.click(*h.slot(1), 1.6)
    h.row(*h.slot(3), "Use", t=.6); h.click(250, 200, 1); h.row(*h.slot(7), "Use", t=.6); h.npc("Man", 1.5); h.key("escape", .6)
def spell(h):
    h.click(*TAB["magic"]); h.click(618, 216, .8); h.npc("Man", 2.5); h.click(618, 216, .8); h.click(250, 200, 1)
def equip(h):
    h.click(*TAB["inv"]); h.click(*h.slot(2), 1.3); h.click(*TAB["equip"]); h.click(590, 320, 1.3)
    h.click(*TAB["inv"]); h.row(*h.slot(2), "Examine", t=1); h.row(*h.slot(3), "Eat", t=1.5)
def chat(h):
    h.type("Hello there"); h.key("return", 1.5); h.type("ab"); h.key("backspace", .4); h.key("backspace", .4); h.type("::tele 0_50_50_10_20"); h.key("return", 2.5); h.click(250, 220, 1.2)
def drop(h):
    h.click(*TAB["inv"]); h.row(*h.slot(3), "Drop", t=2); h.row(*h.slot(2), "Drop", t=2); h.find("Take", t=2.5, box=(180, 120, 340, 260), step=20)
def examine(h):
    h.npc("Man", 1.2, "Examine"); h.find("Examine", t=1.2); h.npc("Man", 2, "Attack")
def orbs(h):
    h.click(590, 130, 1); h.click(605, 98, 1); h.click(*TAB["combat"]); h.click(690, 260, 1); h.click(*TAB["prayer"]); h.click(570, 230, 1); h.click(*TAB["emote"]); h.click(570, 230, 1.5); h.click(*TAB["settings"]); h.click(640, 250, 1)
def shop(h):
    h.npc("Shop keeper", 3, "Trade"); h.row(90, 80, "Buy 1", "Value", t=1.2); h.click(140, 80, 1); h.row(*h.slot(3), "Sell 1", "Value", t=1.2); h.key("escape", 1)
def worldmap(h):
    h.click(745, 140, 2.5); h.a.drag([250, 200], [330, 230], steps=10); h.rest(.8); h.key("escape", 1.2); h.click(250, 220, 1)
def logout(h):
    h.click(*TAB["logout"], 1); h.click(645, 425, 3)
def turnmap(h):
    for k in ("left", "right", "left"):
        h.key(k, .3, action="down"); h.rest(.5); h.key(k, .5, action="up"); h.click(690, 95, 3)
def settings(h):
    h.click(*TAB["settings"], 1); h.click(640, 445, 2.5)
    h.click(300, 120, 1.2); h.click(300, 170, 1.2); h.click(100, 170, 1.2); h.click(300, 200, 1.2)
def search(h):
    h.click(*TAB["settings"], 1); h.click(640, 445, 2.5); h.click(305, 54, .8); h.type("shiq"); h.key("backspace", .5); h.type("ft", 1.2)
    h.click(300, 120, 1.2); h.click(305, 54, .8); h.key("return", 1); h.click(300, 170, 1.2); h.key("escape", 1.2)
def field(h):
    h.click(786, 92, 2)
    h.click(890, 70, .8); h.type("abd"); h.key("backspace", .5); h.type("c", 1); h.key("return", 1.5); h.type("x"); h.click(250, 220, 1)
def boat(h):
    """A deck, its things and its helm, and one from the shore. The sails sway: not where they end."""
    h.type("::vesselspawn 3"); h.key("return", 3); h.type("::vesselboard"); h.key("return", 5)
    h.click(290, 150, 2.5); h.row(60, 60, "Walk here", t=2.5); h.row(420, 300, "Walk here", t=2.5)
    h.type("::helm"); h.key("return", 3); h.click(130, 150, 2.5); h.row(290, 150, "Examine", t=1.5); h.row(420, 300, "Set heading", t=2)
AT = {"boat": (3050, 3193), "door": (3230, 3240), "bank": (3092, 3245), "shop": (3211, 3246), "talk": (3208, 3213), "answer": (3209, 3213), "spell": (3222, 3218), "examine": (3222, 3218)}
ALL = [walk, minimap, camera, door, talk, answer, bank, drag, use, spell, equip, chat, drop, examine, orbs, shop, worldmap, logout, turnmap, settings, search, field, boat]


def play(scene, lane):
    name = scene.__name__
    save(who(name), *AT.get(name, (3222, 3218)))
    Proxy(PORT + 19 + lane, PORT, OUT + "/%s.v3" % name)
    p, agent = v3(name, PORT + 19 + lane)
    h = Hand(agent)
    try:
        for _ in range(80):
            if agent.request("game").get("player"):
                break
            time.sleep(.25)
        time.sleep(1.5)
        h.click(418, 336, 1.5)  # "Click here to play"
        scene(h)
    except Exception as e:
        h.say.append("ERROR " + repr(e)[:200])
        traceback.print_exc()
    finally:
        try:
            agent.quit()
        except Exception:
            pass
        time.sleep(.4)
        p.kill()
    print("%-9s %s" % (name, "; ".join(h.say)), flush=True)


def record(names):
    todo = [(s, i) for i, s in enumerate(ALL) if s.__name__ in names]
    s = server()
    try:
        wait_port(PORT)
        lanes = [threading.Thread(target=lambda l=todo[k::5]: [play(*one) for one in l]) for k in range(5)]
        [t.start() for t in lanes]
        [t.join() for t in lanes]
    finally:
        s.terminate()
        s.wait(20)


if __name__ == "__main__":
    record([s.__name__ for s in ALL] if sys.argv[1:] == ["all"] else sys.argv[1:])
