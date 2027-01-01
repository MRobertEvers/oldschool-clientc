#!/usr/bin/env python3
"""Plays v4 for half an hour against a server of its own, as a person would, and says of each step whether it did what it
should. A picture of each is in the folder: LOOK at them, for a step can do what it should and look wrong.

    python3 v4/tools/play_through.py FOLDER [--client v4/build/dev/torirs4] [--server BINARY] [--only WORD ...]
                                     [--minutes 10] [--window 1000x700] [--window-input] [--checkout FOLDER]

    --only      the steps whose name has one of the words. Each stands alone: it goes where it plays by ::tele
    --minutes   how long it stands in a busy place at the end (0: not at all)
    --checkout  the folder whose content, cache and server it plays with (the repository itself): another worktree
    --window-input
                every click and key goes in through the client's hidden window, as SDL's own events (window_hand.c), and
                not behind the window on the command bus. So it also tests what the window does with them

What is given and where one stands comes from the server's commands (::give, ::tele, ::setlevel); what is tested is done
with the mouse and the keys (play_hand.py). It ends with the number of steps that failed. Every client is hidden and
silent, whatever the caller's environment says.

"known" is said of what the server or v3 does wrong too (check's `not_ours` says what). It does not count as failed.
"""
import argparse, glob, os, random, re, signal, subprocess, sys, time, traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from play_hand import ROOT, World, attach

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("folder")
ap.add_argument("--client", default=ROOT + "/v4/build/dev/torirs4")
ap.add_argument("--server")
ap.add_argument("--only", nargs="*", default=[])
ap.add_argument("--minutes", type=float, default=10)
ap.add_argument("--window", default="1000x700")
ap.add_argument("--window-input", action="store_true")
ap.add_argument("--checkout")
STEPS = []


def step(f):
    STEPS.append(f)
    return f


class Play:
    """What the steps have in common: the world, one's hand, and what is said of each thing that was tried."""

    def __init__(self, options):
        self.world = World(options.folder, server=options.server, client=os.path.abspath(options.client),
                           window_input=options.window_input, checkout=options.checkout)
        self.options, self.failed, self.known, self.good, self.name = options, [], [], 0, ""

    def begin(self):
        self.world.start()
        self.world.save("anna")
        self.world.save("bert", 3225, 3218)
        self.client = self.world.client("anna", window=self.options.window)
        self.hand = attach(self.world.folder, "anna")

    def restart(self, plugins=False):
        code = self.client.end()
        self.check(code == 0, "the client ends by itself", code)
        self.client.arguments = (self.options.window, plugins) + self.client.arguments[2:]
        self.client.start()
        self.hand = attach(self.world.folder, "anna")
        return self.hand

    def begin_again(self):
        """After what ends a session: a new client, and in the game."""
        self.client.end()
        self.client.start()
        self.hand = attach(self.world.folder, "anna")
        return self.hand.login("anna")

    def check(self, good, what, more="", not_ours=None):
        if good:
            self.good += 1
        elif not_ours:
            self.known.append("%s: %s: %s" % (self.name, what, not_ours))
        else:
            self.failed.append("%s: %s %s" % (self.name, what, more))
            self.hand.shot("FAILED_%s_%d" % (self.name, len(self.failed)))
        word = "ok   " if good else "known" if not_ours else "FAIL "
        print("  %s %s%s" % (word, what, "" if good else "   " + str(not_ours or more)[:200]), flush=True)
        return good

    def close_windows(self):
        """What a step before left open: a dialogue, a menu, a window with a close button."""
        p = self.hand
        p.key("escape", .2)
        p.close_menu()
        if p.dialogue():
            p.talk_through()
        for _ in range(3):
            button = next((c for c in p.components() if c["ops"][:1] == ["Close"] and c["group"] not in FRAMES
                           and not c.get("scrolled_out")), None)
            if not button:
                break
            p.click_component(button, rest=.8)

    def wake_chat(self):
        """Windows that take number keys leave the chat line deaf: the server's scripts do not give it the keys back.
        The settings do so when they are closed."""
        p = self.hand
        if p.chat_line_takes_letters():
            return
        self.open_all_settings()
        self.close_windows()
        self.check(p.chat_line_takes_letters(), "the chat line takes letters again")

    def open_settings_tab(self):
        """In the modern layout a click on the tab that is open closes it."""
        p = self.hand
        for _ in range(2):
            if not p.components(116):
                p.tab("Settings")

    def open_all_settings(self):
        p = self.hand
        self.open_settings_tab()
        p.click_component(with_words(p, 116, "All Settings"), rest=1.5)
        return p.components(134)

    def find_setting(self, words):
        """By the search of the settings, which are open."""
        p = self.hand
        field = next((c for c in p.components(134) if "Search" in c["ops"]), None)
        if field:  # else it is open still, with what was sought last
            p.click_component(field, rest=.4)
        for _ in range(24):
            p.a.key("backspace")
        p.type(words, 1.2)

    def settle(self, where, *gives, levels=()):
        """There, with these things in an empty inventory."""
        p = self.hand
        self.close_windows()
        self.wake_chat()
        p.say("::tele " + where, 2.5)  # first: it ends what one was at
        for one in ("::clearinv",) + tuple("::setlevel " + l for l in levels) + tuple("::give " + g for g in gives):
            if p.dialogue():
                p.talk_through()
            p.say(one, .5)
        p.tab("Inventory")

    def xp(self, skill):
        return self.hand.game(chat_lines=0)["xp"][SKILLS.index(skill)]


FRAMES = (161, 164, 548)
SKILLS = ("attack defence strength hitpoints ranged prayer magic cooking woodcutting fletching fishing firemaking crafting "
          "smithing mining herblore agility thieving slayer farming runecraft hunter construction sailing").split()


def middle(component):
    x, y, w, h = component["rect"]
    return x + w // 2, y + h // 2


def with_words(hand, group, word):
    for c in hand.components(group):
        if word.lower() in (" ".join(c["ops"]) + c.get("text", "")).lower() and not c.get("scrolled_out"):
            return c
    return None


# ---- the way in ----

@step
def title(t):
    p = t.hand
    p.a.wait(until="ready", timeout_ms=90000)
    w = p.a.hello()["surface"]["w"]
    p.rest(1)
    p.shot("title")
    p.click(w // 2 - 80, 292, rest=.6)
    p.click(w // 2, 322, rest=.6)
    t.check(p.game()["screen"] == "title", "New User and back")
    p.click(w // 2 + 80, 292, rest=.5)
    p.type("annx")
    p.key("backspace")
    p.type("a")
    p.key("tab")
    p.type("test")
    p.shot("title_form")
    p.click(w // 2 - 80, 322)
    t.check(p.until(lambda: p.game()["logged_in"], 60), "typed name and password: in the game")
    p.rest(1.5)
    p.shot("welcome")
    labels = [c["text"] for c in p.components() if " gp)" in c.get("text", "")]
    t.check(not labels, "no labels of the world on the welcome screen", labels)
    t.check(p.enter(), "Play")
    p.rest(1)
    p.shot("world")


def spot_of(hand, words, around, reach=90, step=14):
    """Where a click does that: looked for with the pointer, from `around` outwards. None: nowhere near."""
    spots = [(dx, dy) for dx in range(-reach, reach + 1, step) for dy in range(-reach, reach + 1, step)]
    for dx, dy in sorted(spots, key=lambda d: d[0] ** 2 + d[1] ** 2):
        hand.a.mouse(around[0] + dx, around[1] + dy, action="move")
        if hand.game(chat_lines=0)["hover"].startswith(words):
            return around[0] + dx, around[1] + dy
    return None


class Newcomer:
    """Somebody who has never played, in a client of their own, and what they do with the mouse in the first house of
    Tutorial Island."""
    NAME_WINDOW, CREATOR, QUESTION, BOX = 558, 679, 929, 263
    CONTROLS = ("Toggle Run", "Toggle Accept Aid", "Toggle skull prevention")

    def __init__(self, t, name):
        self.t, self.name = t, name
        self.client = t.world.client(name, window=t.options.window)
        self.hand = attach(t.world.folder, name)

    def button(self, group, op):
        return self.hand.until(lambda: next((c for c in self.hand.components(group) if c["ops"][:1] == [op]), None), 6)

    def press(self, button, says, rest=1.0):
        """Points at it, which has to say what a click does, and clicks once."""
        self.hand.a.mouse(*middle(button), action="move")
        said = self.hand.game(chat_lines=0)["hover"]
        self.t.check(said.startswith(says), "the pointer on it says \"%s\"" % says, said)
        self.hand.click_component(button, rest=rest)

    def box(self):
        return " ".join(c.get("text", "") for c in self.hand.components(self.BOX))

    def set_name(self):
        """One click each: a button that is clicked while the cursor is in the field does what it says."""
        p, t = self.hand, self.t
        if not t.check(self.button(self.NAME_WINDOW, "Enter name"), "the window for the name"):
            return
        self.press(self.button(self.NAME_WINDOW, "Enter name"), "Enter name")
        p.type("Zorb %s" % self.name)
        self.press(self.button(self.NAME_WINDOW, "Look up name"), "Look up name")
        if not t.check(p.until(lambda: with_words(p, self.NAME_WINDOW, "Great!"), 6), "the first click looks the name up"):
            return
        p.shot("new_player_name")
        self.press(self.button(self.NAME_WINDOW, "Set name"), "Set name")

    def design(self):
        p, t = self.hand, self.t
        if not t.check(self.button(self.CREATOR, "Confirm"), "the Character Creator"):
            return
        p.rest(1)
        arrows = sorted((c for c in p.components(self.CREATOR) if c["ops"] == ["Select"]), key=lambda c: c["rect"])
        t.check(len(arrows) == 24, "24 arrows", len(arrows))
        deaf, heard = [], t.world.count_buttons()
        for arrow in arrows:
            p.a.mouse(*middle(arrow), action="move")
            if p.game(chat_lines=0)["hover"] != "Select":
                deaf.append(arrow["component"])
            p.click(*middle(arrow), rest=.7)
        t.check(not deaf, "each says what a click does", deaf)
        heard = t.world.count_buttons() - heard
        t.check(heard == len(arrows), "and the server hears of each click", heard)
        p.shot("new_player_arrows")

        def pronouns():
            return next((c["text"] for c in p.components(self.CREATOR) if c["child"] == 4 and "/" in c.get("text", "")), None)

        field = next(c for c in p.components(self.CREATOR) if c["child"] == 4 and "/" in c.get("text", ""))
        p.click_component(field, rest=.6)
        row = next((c for c in p.components(self.CREATOR) if c.get("text") == "They/them" and c["ops"]), None)
        if t.check(row, "the drop-down of the pronouns opens"):
            p.click_component(row, rest=1.2)
            t.check(pronouns() == "They/them", "and has what was chosen", pronouns())
        for body, its in (("B", "She/her"), ("A", "He/him")):
            self.press(self.button(self.CREATOR, body), body, rest=1.2)
            t.check(pronouns() == its, "body type " + body, pronouns())
        p.shot("new_player_designed")
        self.press(self.button(self.CREATOR, "Confirm"), "Confirm", rest=2)

    def answer(self):
        p, t = self.hand, self.t
        answers = sorted((c for c in p.components(self.QUESTION) if c["ops"]), key=lambda c: c["rect"][1])
        if t.check(len(answers) == 3, "the question, with three answers", len(answers)):
            p.shot("new_player_question")
            self.press(answers[0], "Select", rest=2)
            t.check(not p.components(self.QUESTION), "it is answered")

    def talk_to_guide(self):
        """Each page by a click on its last line."""
        p, t = self.hand, self.t
        t.check(p.until(lambda: p.npcs("Gielinor Guide"), 10), "the guide is there")
        guide = next(n for n in p.npcs("Gielinor Guide"))
        at = spot_of(p, "Talk-to", guide.get("screen") or (350, 300))
        if not t.check(at, "the pointer finds the guide", guide):
            return
        p.click(*at, rest=.5)
        pages = 0
        for _ in range(20):
            now = p.until(p.dialogue, 6 if not pages else 2)
            if not now:
                break
            line = next((c for c in p.components() if c.get("text") == "Click here to continue"), None)
            if not t.check(line, "the page has a line to click", now):
                break
            p.click_component(line, rest=.8)
            after = p.dialogue()
            t.check(not after or after["page"]["text"] != now["page"]["text"], "one click turns the page", now["page"]["text"])
            pages += 1
        t.check(pages > 1, "the guide speaks", pages)

    def try_settings(self):
        p, t = self.hand, self.t
        stone = self.button(p.frame(), "Settings")
        if not t.check(stone, "the stone of the settings is there"):
            return
        self.press(stone, "Settings", rest=1.2)
        t.check(p.components(116), "and opens them")
        for name in ("Audio", "Display", "Controls"):
            self.press(self.button(116, name), name, rest=.8)
            t.check(not any(c["ops"] == [name] for c in p.components(116)), name + " is open")
        heard = t.world.count_buttons()
        for name in self.CONTROLS:
            self.press(self.button(116, name), name, rest=.8)
        heard = t.world.count_buttons() - heard
        t.check(heard == len(self.CONTROLS), "the server hears of each of them", heard)
        self.press(self.button(116, "All Settings"), "All Settings", rest=1.5)
        t.check(p.components(134), "All Settings opens")
        p.shot("new_player_settings")
        p.key("escape", 1)
        t.check(not p.components(134), "and closes")

    def leave_house(self):
        p, t = self.hand, self.t
        p.walk(3096, 3107)
        p.stand_still()
        door = next((l for l in p.locs("Door") if (l["x"], l["z"]) == (3098, 3107)), None)
        at = door and door.get("screen") and spot_of(p, "Open Door", (door["screen"][0], door["screen"][1] - 60))
        if t.check(at, "the pointer finds the door", door):
            p.click(*at, rest=.5)
            t.check(p.until(lambda: p.tile()[0] == 3098, 8), "one click, and they are outside", p.tile())
        p.shot("new_player_outside")

    def leave(self):
        self.client.end()
        self.t.world.clients.remove(self.client)


@step
def new_player(t):
    """The whole first house of Tutorial Island, by somebody who has never played: each control of each step is pointed
    at and clicked."""
    one = Newcomer(t, "nova")
    try:
        t.check(one.hand.login("nova"), "a new name on the title: in the game")
        one.set_name()
        one.design()
        one.answer()
        one.talk_to_guide()
        one.try_settings()
        one.talk_to_guide()
        one.leave_house()
    finally:
        one.leave()


@step
def walk(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    t.check(p.walk(3222, 3225), "by the ground", p.tile())
    here = p.tile()
    m = next(c for c in p.components() if c["kind"] == 2)
    x, y = middle(m)
    p.click(x - 24, y + 20)
    p.stand_still()
    t.check(p.tile() != here, "by the minimap", p.tile())
    p.shot("walk")
    p.look_down()


@step
def camera(t):
    p = t.hand
    t.settle("0_50_50_22_18")

    def turned():
        return p.game(chat_lines=0)["camera"]

    p.choose(*middle(with_words(p, p.frame(), "Look North")), "Look North", rest=1.2)
    t.check(turned()[0] == 0, "the compass: north", turned())
    p.choose(*middle(with_words(p, p.frame(), "Look North")), "Look West", rest=1.2)
    t.check(turned()[0] == 512, "the compass: west", turned())
    was = turned()
    p.a.key("left", action="down")
    p.a.wait(frames=30)
    p.a.key("left", action="up")
    p.rest(1)
    t.check(turned()[0] != was[0], "an arrow key turns it", turned())
    was = turned()
    p.a.drag([300, 250], [420, 210], steps=15, button="middle")
    p.rest(1)
    t.check(turned()[0] != was[0] and turned()[1] != was[1], "the middle button drags it", turned())
    man = p.a.call("tile_to_screen", x=p.tile()[0], z=p.tile()[1] + 3)
    p.a.wheel(300, 250, 5)
    p.rest(1)
    near = p.a.call("tile_to_screen", x=p.tile()[0], z=p.tile()[1] + 3)
    t.check((man.get("x"), man.get("y")) != (near.get("x"), near.get("y")), "the wheel comes nearer", (man, near))
    p.shot("camera")
    p.a.wheel(300, 250, -5)
    p.choose(*middle(with_words(p, p.frame(), "Look North")), "Look North", rest=1.2)
    p.look_down()


@step
def cutscene(t):
    """Of A Porcine of Interest: the server moves the camera three times, hides the interface, and gives both back."""
    p = t.hand
    t.settle("0_50_50_22_18", levels=("hitpoints 90", "defence 70"))
    p.say("::poibmp_leftover_pig_thing_cutscene", 2.5)
    p.key("space", 1.5)
    before = p.game(chat_lines=0)["camera"]
    p.loc("Skeleton", "Investigate")
    if not t.check(p.until(p.dialogue, 5), "a skeleton to look at"):
        return
    for _ in range(4):
        p.key("space", 1.3)
    seen, shown, end = set(), 0, time.time() + 60
    while time.time() < end and p.tile()[0] != 3092:
        seen.add(tuple(p.game(chat_lines=0)["camera"]))
        shown += 1
        if shown % 4 == 0:
            p.shot("cutscene_%d" % (shown // 4))
        if p.dialogue():
            p.key("space", .1)
        p.rest(.6)
    t.check(len(seen) >= 4, "the camera goes to other places", seen)
    t.check(p.until(lambda: p.tile()[0] == 3092, 5), "one wakes up in Draynor", p.tile())
    p.rest(3)
    p.talk_through()
    t.check(p.game(chat_lines=0)["camera"] == before, "the camera is one's own again", (before, p.game()["camera"]))
    t.check(with_words(p, p.frame(), "Inventory"), "and so is the interface")
    p.shot("cutscene_over")


@step
def doors_and_ladders(t):
    p = t.hand
    t.settle("0_49_51_29_42")
    for level, words in ((1, "Climb-up"), (2, "Climb-up"), (1, "Climb-down"), (0, "Climb-down")):
        p.loc("Ladder", words)
        t.check(p.until(lambda: p.tile()[2] == level, 8), "%s to %d" % (words, level), p.tile())
        p.rest(.8)
    p.shot("mill")
    t.settle("0_50_50_33_35")
    door = next((l for l in p.locs("Door") if "Open" in l["ops"] and l["visible"]), None)
    if t.check(door, "a closed door is in view"):
        p.loc("Door", "Open", where=lambda e: (e["x"], e["z"]) == (door["x"], door["z"]))
        t.check(p.until(lambda: not [l for l in p.locs("Door") if (l["x"], l["z"]) == (door["x"], door["z"]) and
                                     "Open" in l["ops"]], 8), "the door opens")
        p.shot("door")


# ---- people ----

@step
def quest(t):
    """Cook's Assistant, whole."""
    p = t.hand
    t.settle("0_50_50_8_13")
    p.item("Pot", "Take")
    p.stand_still()
    t.check(p.until(lambda: p.slot(1931), 5), "a pot from the table")
    p.say("::give bucket_empty 1", .5)
    p.say("::tele 0_49_51_36_53", 2.5)
    p.loc("Dairy cow", "Milk")
    t.check(p.until(lambda: p.slot(1927), 15), "milk from the cow")
    p.say("::tele 0_50_51_32_33", 2.5)
    p.item("Egg", "Take")
    t.check(p.until(lambda: p.slot(1944), 10), "an egg")
    p.say("::tele 0_49_51_22_31", 2.5)
    p.loc("Wheat", "Pick")
    t.check(p.until(lambda: p.slot(1947), 10), "grain from the field")
    p.say("::tele 2_49_51_29_42", 2.5)
    p.use_item(1947)
    t.check("Grain" in p.game()["armed"], "Use grain with", p.game()["armed"])
    p.loc("Hopper", "Use")
    t.check(p.until(lambda: not p.slot(1947), 8), "the grain is in the hopper")
    p.loc("Hopper controls", "Operate")
    p.rest(3)
    p.say("::tele 0_49_51_29_42", 2.5)
    p.loc("Flour bin", "Empty")
    t.check(p.until(lambda: p.slot(1933), 8), "a pot of flour")
    p.say("::tele 0_50_50_8_13", 2.5)
    p.npc("Cook")
    heard = p.talk_through("What's wrong", "Yes")
    p.rest(1)
    p.shot("quest")
    t.check(with_words(p, 153, "Congratulations"), "the scroll of the quest", heard[-2:])
    five = next((c for c in p.components(983) if c.get("text") == "5"), None)
    if five:
        p.click_component(five, rest=1)
    p.key("escape", 1)


@step
def chat(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    p.say("Hello there", 1)
    t.check("Hello there" in " ".join(p.said()[-3:]), "public", p.said()[-3:])
    p.shot("chat")
    for name in ("Game", "Public", "Private", "Channel", "Clan", "Trade", "All"):
        button = with_words(p, 162, name)
        if button:
            p.click_component(button, rest=.3)
    p.shot("chat_filters")
    report = with_words(p, 162, "Report")
    if t.check(report, "the report button"):
        before = {c["group"] for c in p.components()}
        p.click_component(report, rest=1.5)
        p.shot("report")
        t.check({c["group"] for c in p.components()} - before, "it opens something")
        p.key("escape", .6)


PRIVATE_LINES = (3, 7)  # RS_CHAT_TYPE_PRIVATE_FROM, and of a moderator: src/game/rs_chat.h


def befriend(t, hand, name):
    """`hand` has the player called `name` on the friends list, and the list is open."""
    hand.tab("Friends List")
    if not any(c.get("text") == name for c in hand.components(429)):
        hand.click_component(next(c for c in hand.components(429) if c["ops"] == ["Add Friend"]))
        t.check(hand.until(lambda: with_words(hand, 162, "Enter name of friend"), 4), "it asks for a name")
        hand.type(name + "\n", 1.5)
    t.check(any(c.get("text") == name for c in hand.components(429)), name + " is a friend")


@step
def private_messages(t):
    """With a second client, in which bert plays."""
    p = t.hand
    t.settle("0_50_50_22_18")
    befriend(t, p, "bert")
    other = t.world.client("bert", window=t.options.window)
    q = attach(t.world.folder, "bert")
    try:
        t.check(q.login("bert"), "bert is in the game too")
        t.check(p.until(lambda: p.players("bert"), 10), "they see each other")
        p.rest(1)
        p.shot("two_players")
        name = next(c for c in p.components(429) if c.get("text") == "bert")
        p.click(name["rect"][0] + 12, name["rect"][1] + 7, rest=1)
        p.type("hello bert\n", 1.5)
        t.check("hello bert" in " ".join(q.said()[-3:]).lower(), "a message gets there", q.said()[-3:])
        # Tab answers somebody on the friends list alone (clientscript chatdefault_onkey).
        q.key("tab", .8)
        t.check("not found on your friends list" in " ".join(q.said()[-2:]).lower(), "Tab: she is no friend yet", q.said()[-2:])
        befriend(t, q, "anna")
        q.key("tab", .8)
        q.type("hello anna\n", 1.5)
        said = p.game(chat_lines=3)["chat"]
        t.check(any("hello anna" in l["text"].lower() and l["type"] in PRIVATE_LINES for l in said), "and Tab answers it, in private", said)
        p.shot("private_messages")
    finally:
        other.end()
        t.world.clients.remove(other)


def chat_line(hand, *words):
    """The newest line of the chat box, or of the private chat above it, that has these words: its middle. The text
    stands over the component that has the menu."""
    for group in (162, 163):
        for c in sorted(hand.components(group), key=lambda c: -c["rect"][1]):
            text = c.get("text", "").lower()
            if all(w.lower() in text for w in words) and not text.endswith("*") and not c.get("scrolled_out"):
                return c["rect"][0] + 8, c["rect"][1] + c["rect"][3] // 2
    return None


JOIN_CHANNEL, SET_UP_CHANNEL = 18, 20  # chatchannel_current
CHANNEL_NAME = 10  # chatchannel_setup


class SecondPlayer:
    """Somebody whom anna does not know yet, in a client of their own, for the steps about a name in the chat."""

    def __init__(self, t, name):
        self.t, self.name = t, name
        t.world.save(name, 3224, 3218)
        self.client = t.world.client(name, window=t.options.window)
        self.hand = attach(t.world.folder, name)

    def leave(self):
        self.client.end()
        self.t.world.clients.remove(self.client)


def rows_of_line(t, hand, name, *words):
    """The rows of the menu of the line with these words, without the name that each ends with. A picture shows it."""
    at = hand.until(lambda: chat_line(hand, *words), 6)
    if not t.check(at, name + ": the line is there"):
        return None, []
    rows = [r["text"] for r in hand.rows(*at)]
    hand.shot("chat_line_" + name)
    hand.close_menu()
    return at, [r for r in rows if r != "Cancel" and not r.startswith("Crown Info")]


def report_line(t, hand, name, who, *words):
    """Report on that line: the form opens with the name in it. It is left open."""
    at, rows = rows_of_line(t, hand, name, *words)
    if not at:
        return False
    hand.choose(*at, "Report", who, rest=1.5)
    field = hand.component(875, 12)
    hand.shot("chat_line_%s_form" % name)
    return t.check(field and field.get("text", "").lower() == who, name + ": the form, with the name", (rows, field))


def shut_report(t, hand):
    hand.click_component(hand.component(875, 23), rest=1)
    t.check(not hand.components(875), "the form is shut")


@step
def chat_line_menu(t):
    """The rows of a name in the chat: aloud and in private, one's own, and when they have left. The server keeps the
    report with what was said aloud."""
    p = t.hand
    t.settle("0_50_50_22_18")
    cara = SecondPlayer(t, "cara")
    q = cara.hand
    try:
        t.check(q.login("cara"), "cara is in the game too")
        q.say("buy my very fine gold", 1.5)
        if report_line(t, p, "public", "cara", "very fine gold"):
            shut_report(t, p)
        at, rows = rows_of_line(t, p, "stranger", "very fine gold")
        t.check({" ".join(r.split()[:2]) for r in rows} == {"Add friend", "Add ignore", "Report cara"}, "a stranger's rows",
                rows)
        p.choose(*at, "Add friend", "cara", rest=1.5)
        at, rows = rows_of_line(t, p, "friend", "very fine gold")
        t.check(not any(r.startswith("Add") for r in rows), "a friend's rows", rows)
        p.choose(*at, "Message", "cara", rest=1)
        p.type("psst\n", 1.5)
        t.check("psst" in " ".join(q.said()[-2:]).lower(), "Message gets there", q.said()[-3:])
        t.check(any(c.get("text", "").replace("\xa0", " ") == "To cara:" for c in p.components(162)), "the name as it is written, not Cara")

        if report_line(t, q, "private", "anna", "from", "anna"):
            shut_report(t, q)
        q.say("::setvar varp_option_pm 1", 1.5)
        t.check(any("psst" in c.get("text", "").lower() for c in q.components(163)), "the private chat is split off")
        if report_line(t, q, "split", "anna", "from", "anna"):
            shut_report(t, q)

        p.say("so I say", 1.5)
        at, rows = rows_of_line(t, p, "own", "so i say")
        t.check(not any(r.startswith(("Report", "Add", "Message")) for r in rows), "one's own line offers none", rows)
        at, rows = rows_of_line(t, q, "ignore", "so i say")
        q.choose(*at, "Add ignore", "anna", rest=1.5)
        p.say("can you hear me", 1.5)
        t.check(not chat_line(q, "can you hear me"), "Add ignore: the next line is not shown")
        q.shot("chat_line_ignored")
        q.say("last words", 1.5)
    finally:
        cara.leave()
    t.check(p.until(lambda: not p.players("cara"), 20), "cara has left")
    if report_line(t, p, "left", "cara", "last words"):
        p.type("2", 1.5)
        t.check(not p.components(875), "a rule picked sends it")
        t.check("abuse report has been received" in " ".join(p.said()[-3:]), "the server has it", p.said()[-3:])
        kept = [open(f, encoding="utf-8").read() for f in glob.glob(t.world.folder + "/saves/reports/anna/*")]
        t.check(any("cara" in k and "ast words" in k for k in kept), "kept with what cara said", kept)


@step
def chat_channel_menu(t):
    """The rows of a name in a friends chat: Report, and Kick for whose channel it is."""
    p = t.hand
    t.settle("0_50_50_22_18")
    dora = SecondPlayer(t, "dora")
    q = dora.hand

    def join(hand):
        hand.tab("Chat-channel")
        hand.click_component(hand.component(7, JOIN_CHANNEL), rest=1)
        hand.type("anna\n", 4)

    try:
        t.check(q.login("dora"), "dora is in the game too")
        p.tab("Chat-channel")
        p.click_component(p.component(7, SET_UP_CHANNEL), rest=1.5)
        p.click_component(p.component(94, CHANNEL_NAME), rest=1)
        p.type("fine gold\n", 1.5)
        t.close_windows()
        join(p)
        join(q)
        q.type("/for sale\n", 1.5)
        if report_line(t, p, "channel", "dora", "for sale"):
            shut_report(t, p)
        at, rows = rows_of_line(t, p, "kick", "for sale")
        p.choose(*at, "Kick", "dora", rest=2)
        t.check("kicked from the channel" in " ".join(q.said()[-3:]), "Kick", (rows, q.said()[-3:]))
    finally:
        dora.leave()


# ---- things ----

@step
def shop(t):
    p = t.hand
    t.settle("0_50_50_11_46", "coins 1000", "pot_empty 1")
    p.npc("Shop keeper", "Trade")
    t.check(p.until(lambda: p.components(300), 8), "it is open")
    p.shot("shop")
    before = p.cursor()
    p.click_component(p.slot(1925, 300), rest=1)
    t.check("costs" in " ".join(p.said(before)), "a click tells the price", p.said(before))
    p.item_row(1925, "Buy 1", group=300, rest=1)
    t.check(p.slot(1925, 301), "Buy 1")
    p.item_row(1925, "Sell 1", group=301, rest=1)
    t.check(not p.slot(1925, 301), "Sell 1")
    p.key("escape", 1)
    t.check(not p.components(300), "Escape closes it")


@step
def bank(t):
    p = t.hand
    t.settle("2_50_50_8_19", "lobster 5", "coins 5000", "logs 3", "airrune 100", "bronze_arrow 50")
    p.loc("Bank booth", "Bank")
    if not t.check(p.until(lambda: p.components(12), 8), "it is open"):
        return
    p.rest(1)

    def held():
        return {c["obj"]: c["count"] for c in p.components(12) if c["component"] == 12 and c.get("obj", -1) > 0}

    def cell(obj):
        return next(c for c in p.components(12) if c["component"] == 12 and c.get("obj") == obj)

    def withdraw(obj, words):
        return p.choose(*middle(cell(obj)), words, rest=1)

    p.click_component(p.component(12, 47), rest=1.2)
    t.check(not p.carried(15), "all is put away", p.carried(15))
    p.shot("bank")
    p.click_component(p.component(12, 25), rest=.5)  # as they are, not as notes
    if not with_words(p, 12, "Enable Notes"):
        p.click_component(p.component(12, 25), rest=.5)
    had = held()
    withdraw(379, "Withdraw-1")
    t.check(p.slot(379, 15), "Withdraw-1")
    withdraw(995, "Withdraw-X")
    p.rest(.4)
    p.type("123\n", 1.2)
    t.check((995, 123) in p.carried(15).values(), "Withdraw-X, typed", p.carried(15))
    withdraw(556, "Withdraw-All")
    t.check((556, had[556]) in p.carried(15).values(), "Withdraw-All")
    order = [c["child"] for c in (cell(995), cell(882))]
    p.a.drag(middle(cell(995)), middle(cell(882)), steps=15)
    p.rest(1.2)
    t.check([c["child"] for c in (cell(995), cell(882))] != order, "an item is dragged to another place")
    p.click_component(p.component(12, 42), rest=.8)
    p.type("lob", 1.2)
    p.shot("bank_search")
    t.check(set(held()) == {379}, "search", held())
    p.key("escape", .8)
    p.key("escape", .8)
    t.check(p.until(lambda: not p.components(12), 3), "Escape closes it")


@step
def items(t):
    p = t.hand
    t.settle("0_50_50_30_20", "logs 2", "knife 1", "bronze_axe 1")
    p.item_row(1511, "Drop", rest=1.5)
    t.check(p.items("Logs"), "one is dropped")
    p.item("Logs", "Take")
    t.check(p.until(lambda: len([1 for o, _ in p.carried().values() if o == 1511]) == 2, 6), "and taken up again")
    a, b = p.slot(1511), p.slot(1351)
    p.a.drag(middle(b), [middle(b)[0], middle(b)[1] + 108], steps=14)
    p.rest(1)
    t.check(p.slot(1351)["child"] != b["child"], "dragged in the inventory")
    p.item_row(1351, "Wield", rest=1.2)
    t.check(not p.slot(1351), "wielded")
    p.tab("Worn Equipment")
    p.click_component(with_words(p, 387, "View equipment stats"), rest=1.2)
    t.check(p.components(84), "the equipment window")
    p.shot("equipment")
    p.key("escape", .8)


# ---- skills ----

def make(t, words, name):
    """The window that asks how many: its first choice, with Space."""
    p = t.hand
    t.check(p.until(lambda: p.components(270), 6), name + ": the window that asks how many")
    p.shot("make_" + name)
    p.key("space", 1)


@step
def woodcutting_and_fire(t):
    p = t.hand
    t.settle("0_49_50_57_40", "bronze_axe 1", "tinderbox 1", levels=("woodcutting 40", "firemaking 40"))
    xp = t.xp("woodcutting")
    p.loc("Tree", "Chop down") or p.loc("Oak tree", "Chop down")
    t.check(p.until(lambda: t.xp("woodcutting") > xp, 40), "a log is chopped", p.said()[-2:])
    p.shot("chop")
    p.stand_still()
    log = p.slot(1511) or p.slot(1521)
    xp = t.xp("firemaking")
    if t.check(log, "it is in the inventory"):
        p.use_item(590)
        p.click_component(log, rest=1)
        t.check(p.until(lambda: t.xp("firemaking") > xp, 30), "it burns", p.said()[-2:])
        p.rest(1)
        p.shot("fire")


@step
def cooking(t):
    p = t.hand
    t.settle("0_50_50_9_15", "raw_shrimps 4", levels=("cooking 60",))
    xp = t.xp("cooking")
    p.use_item(317)
    p.loc("Cooking range", "Use") or p.loc("Range", "Use") or p.loc("Stove", "Use")
    make(t, "Cook", "cook")
    t.check(p.until(lambda: t.xp("cooking") > xp, 12), "shrimps are cooked", p.said()[-2:])


@step
def fishing(t):
    p = t.hand
    t.settle("0_48_50_15_28", "net 1", levels=("fishing 60",))
    xp = t.xp("fishing")
    p.npc("Fishing spot", "Small Net") or p.npc("Fishing spot", "Net")
    t.check(p.until(lambda: t.xp("fishing") > xp, 40), "a fish is caught", p.said()[-2:])
    p.shot("fish")


@step
def mining_and_smithing(t):
    p = t.hand
    t.settle("0_50_49_29_11", "bronze_pickaxe 1", levels=("mining 60", "smithing 60"))
    xp = t.xp("mining")
    p.loc("Copper rocks", "Mine")
    t.check(p.until(lambda: t.xp("mining") > xp, 40), "ore is mined", p.said()[-2:])
    p.shot("mine")
    t.settle("0_50_50_25_56", "copper_ore 2", "tin_ore 2")
    xp = t.xp("smithing")
    p.loc("Furnace", "Smelt")
    make(t, "Smelt", "smelt")
    t.check(p.until(lambda: t.xp("smithing") > xp, 12), "a bar is smelted", p.said()[-2:])
    t.settle("0_49_53_52_33", "hammer 1", "bronze_bar 5")
    xp = t.xp("smithing")
    p.loc("Anvil", "Smith")
    if t.check(p.until(lambda: p.components(312), 8), "the smith's window"):
        p.rest(.5)
        p.shot("smith")
        dagger = next(c for c in p.components(312) if any(o.startswith("Smith") for o in c["ops"]))
        p.click_component(dagger, rest=1)
        t.check(p.until(lambda: t.xp("smithing") > xp, 12), "a dagger is smithed", p.said()[-2:],
                not_ours="the server's script smithing_anvil asks for an anvil that it does not know any more")


@step
def fletching(t):
    p = t.hand
    t.settle("0_50_50_30_20", "logs 3", "knife 1", levels=("fletching 60",))
    xp = t.xp("fletching")
    p.use_item(946)
    p.click_component(p.slot(1511), rest=1)
    make(t, "Make", "fletch")
    t.check(p.until(lambda: t.xp("fletching") > xp, 12), "a log is cut", p.said()[-2:])


@step
def agility(t):
    p = t.hand
    t.settle("0_38_53_42_45", levels=("agility 60",))
    xp = t.xp("agility")
    p.loc("Log balance", "Walk-across")
    t.check(p.until(lambda: t.xp("agility") > xp, 25), "over the log", (p.tile(), p.said()[-2:]))
    p.shot("agility")


# ---- a fight ----

@step
def fight(t):
    p = t.hand
    levels = tuple("%s 50" % s for s in ("attack", "strength", "defence", "hitpoints", "ranged", "magic", "prayer"))
    t.settle("0_50_50_50_42", "bronze_sword 1", "shortbow 1", "bronze_arrow 100", "mindrune 100", "airrune 100",
             "lobster 3", levels=levels)
    p.item_row(1277, "Wield")

    def attack(words, skill, name, seconds=36):
        xp, spell = t.xp(skill), p.game(chat_lines=0)["armed"]
        for again in range(3):  # somebody else may have it, or it goes behind a wall
            if again and spell:
                p.tab("Magic")
                p.click_component(with_words(p, 218, "Wind Strike"))
            p.npc("Goblin", words, rest=.6)
            if p.until(lambda: t.xp(skill) > xp, seconds / 3):
                break
        t.check(t.xp(skill) > xp, name, p.said()[-2:])
        p.shot("fight_" + name.split()[0])
        p.rest(2)

    attack("Attack", "hitpoints", "melee")
    p.item_row(841, "Wield")
    p.item_row(882, "Wield")
    attack("Attack", "ranged", "arrows")
    p.tab("Magic")
    p.click_component(with_words(p, 218, "Wind Strike"))
    t.check("Wind Strike" in p.game()["armed"], "a spell is armed", p.game()["armed"])
    attack("Cast", "magic", "spell")
    p.tab("Prayer")
    p.click_component(p.component(541, 9), rest=1)
    p.shot("prayer")
    t.check("Deactivate" in p.component(541, 9)["ops"], "a prayer is on", p.component(541, 9)["ops"])
    p.click_component(p.component(541, 9), rest=1)
    p.tab("Inventory")
    p.item_row(379, "Eat", rest=1.5)
    t.check("You eat" in " ".join(p.said()[-4:]), "a lobster is eaten", p.said()[-3:])
    t.settle("0_50_50_22_18", levels=("hitpoints 1", "defence 1", "attack 1", "strength 1"))
    p.say("::tele 0_50_52_27_39", 2)
    p.npc("Dark wizard", "Attack")
    t.check(p.until(lambda: "you are dead" in " ".join(p.said()[-5:]), 60), "dead")
    t.check(p.until(lambda: p.tile()[:2] == (3222, 3218), 15), "and back in Lumbridge", p.tile())
    p.say("::setlevel hitpoints 60", .5)
    p.shot("after_death")


# ---- the interface ----

@step
def tabs(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    for name in ("Combat Options", "Skills", "Quest List", "Worn Equipment", "Prayer", "Magic", "Chat-channel",
                 "Friends List", "Account Management", "Logout", "Settings", "Emotes", "Music Player", "Inventory"):
        t.check(p.tab(name), name)
        p.shot("tab_" + name.split()[0])
    p.tab("Emotes")
    seen = p.player()["animation"]
    p.click_component(next(c for c in p.components(216) if c["ops"] and not c.get("scrolled_out")), rest=.8)
    t.check(p.until(lambda: p.player()["animation"] != seen, 3), "an emote")
    p.shot("emote")
    p.tab("Quest List")
    name = next((c for c in p.components(399) if c.get("text", "").startswith("Sheep") and not c.get("scrolled_out")), None)
    if t.check(name, "a quest in the list"):
        p.click_component(name, rest=1.5)
        t.check(with_words(p, 782, "Sheep"), "its journal", sorted({c["group"] for c in p.components()}))
    p.shot("journal")
    p.key("escape", .6)


@step
def hotkeys(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    for key, group in (("f1", 593), ("f2", 320), ("f3", 629), ("f4", 387), ("f5", 541), ("f6", 218), ("f7", 707), ("f8", 429),
                       ("f9", 109), ("f10", 116), ("f11", 216), ("f12", 239), ("escape", 149)):
        p.key(key, .6)
        t.check(p.components(group), key)


@step
def window(t):
    """Its size by its corner, and how large the interface is drawn."""
    p = t.hand
    t.settle("0_50_50_22_18")
    wide, high = (int(n) for n in t.options.window.split("x"))
    for w, h in ((1300, 800), (900, 900), (300, 200)):
        now = p.resize(w, h)
        t.check(now == (w, h) if w > 765 else now[0] >= 765 and now[1] >= 503, "%dx%d" % (w, h), now)
        p.shot("window_%dx%d" % (w, h))
        c = with_words(p, p.frame(), "Skills")
        inside = c["rect"][0] + c["rect"][2] <= now[0] and c["rect"][1] + c["rect"][3] <= now[1]
        t.check(inside, "the tabs are inside it", c["rect"])
    plain = p.resize(max(wide, 1300), max(high, 840))  # so that two thirds of it are no less than the least

    def scale(percent):
        if not t.open_all_settings():
            return None
        t.find_setting("scal")
        if percent == "100%":
            p.click_component(with_words(p, 134, "Reset interface scaling"), rest=2)
        else:
            box = next(c for c in p.components(134) if c["ops"] == ["Select", "Input"])
            p.click_component(box, rest=.8)
            row = next(c for c in p.components(134) if c.get("text") == percent and c["component"] == 29)
            p.click_component(row, rest=2)
        t.close_windows()
        now = p.a.hello()["surface"]
        return now["w"], now["h"]

    now = scale("150%")
    t.check(now and abs(now[0] - plain[0] / 1.5) < 2, "the interface at 150 percent", (plain, now))
    p.shot("window_150_percent")
    t.check(p.tab("Skills") and p.components(320), "a tab opens there")
    here = p.tile()
    p.walk(here[0], here[1] - 3)
    t.check(p.tile() != here, "and one walks by the ground", p.tile())
    t.check(scale("100%") == plain, "back at 100 percent")
    p.resize(wide, high)


@step
def world_map(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    p.click_component(with_words(p, 160, "Floating World Map"), rest=2.5)
    if not t.check(p.components(595), "it is open"):
        return
    box = max((c["rect"] for c in p.components(595) if c["kind"] == 25), key=lambda r: r[2] * r[3], default=[200, 60, 400, 400])
    x, y = box[0] + box[2] // 2, box[1] + box[3] // 2
    p.shot("map")
    p.a.drag([x, y], [x + 120, y + 60], steps=10)
    p.rest(1)
    p.shot("map_dragged")
    for i, notches in enumerate((2, 2, 2, -3, -3)):
        p.a.wheel(x, y, notches)
        p.shot("map_zoom_%d" % i)
        t.check(chat_plate_is_there(p, "map_zoom_%d" % i), "the rest of the interface is there, zoom %d" % i)
    p.key("escape", 1)
    t.check(not p.components(595), "Escape closes it")


def chat_plate_is_there(p, name):
    """The brown of the chat box, and not black: a GPU that has no room for a picture leaves it out."""
    import struct, zlib
    data = open("%s/%s.png" % (p.shots, name), "rb").read()
    w, h = struct.unpack(">II", data[16:24])
    at, raw = 8, b""
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        raw += data[at + 8:at + 8 + n] if kind == b"IDAT" else b""
        at += n + 12
    raw = zlib.decompress(raw)
    row = bytearray(w * 3)
    for y in range(h - 60):
        line, kind = bytearray(raw[y * (w * 3 + 1) + 1:(y + 1) * (w * 3 + 1)]), raw[y * (w * 3 + 1)]
        for i in range(w * 3):
            a, b, c = line[i - 3] if i > 2 else 0, row[i], row[i - 3] if i > 2 else 0
            if kind == 4:
                q = a + b - c
                d = (abs(q - a), abs(q - b), abs(q - c))
                guess = a if d[0] <= d[1] and d[0] <= d[2] else b if d[1] <= d[2] else c
            else:
                guess = (0, a, b, (a + b) // 2)[kind]
            line[i] = (line[i] + guess) & 255
        row = line
    return sum(row[3 * 300:3 * 303]) > 9 * 40


@step
def settings(t):
    p = t.hand
    t.settle("0_50_50_22_18")

    def layout(word):
        t.open_settings_tab()
        p.click_component(with_words(p, 116, "Display"), rest=.8)
        p.click_component(p.component(116, 27, 4), rest=.8)
        rows = [c for c in p.components(116) if word in c.get("text", "") and c["component"] != 27]
        p.click_component(rows[-1], rest=3)

    for word, frame in (("Fixed", 548), ("Modern", 164), ("Resizable - Classic", 161)):
        layout(word)
        t.check(p.frame() == frame, "the layout " + word, p.frame())
        says = [c.get("text", "") for c in p.components(116) if c["component"] == 27]
        t.check(any(word in text for text in says), "and the drop-down goes on saying so", says)
        p.shot("layout_%d" % frame)
    t.open_settings_tab()
    p.click_component(with_words(p, 116, "All Settings"), rest=1.5)
    if not t.check(p.components(134), "all settings"):
        return
    seen = {}
    for i, c in enumerate([c for c in p.components(134) if c["component"] == 24 and c["ops"]]):
        p.click_component(c, rest=1.2)
        p.shot("settings_%d" % i)
        seen[c["ops"][0]] = " ".join(sorted(c.get("text", "") for c in p.components(134) if c["component"] not in (24, 25)))
    t.check(len(seen) >= 8 and len(set(seen.values())) == len(seen), "each page is another", sorted(seen))
    t.find_setting("tile highlight")
    p.shot("settings_search")
    t.check(with_words(p, 134, "Tile highlight colour"), "search finds a setting")
    p.key("escape", .8)
    if p.components(134):
        p.key("escape", .8)
    t.check(not p.components(134), "Escape closes them")


@step
def text_fields(t):
    """With the cursor in a field, one click elsewhere does what it says: the field does not swallow it. (The name of a
    new character is new_player's, the title's fields are title's.)"""
    p = t.hand
    t.settle("0_50_50_22_18")
    here = p.tile()
    p.type("not sent")
    spot = p.a.call("tile_to_screen", x=here[0] + 1, z=here[1] + 3)
    p.click(spot["x"], spot["y"], rest=.5)
    t.check(p.until(lambda: p.tile() != here, 5), "one click on the ground walks while a line is typed")
    for _ in "not sent":
        p.key("backspace", .05)

    t.settle("2_50_50_8_19", "lobster 5", "logs 3")

    def page():
        return " ".join(sorted(c.get("text", "") for c in p.components(134) if c["component"] not in (24, 25)))

    t.open_all_settings()
    t.find_setting("tile")
    found = page()
    t.check("tile" in found.lower(), "the search of All Settings is typed into")
    last = [c for c in p.components(134) if c["component"] == 24 and c["ops"]][-1]
    p.click_component(last, rest=1.2)
    t.check(page() != found, "one click on a page beside it opens that page", last["ops"])
    p.shot("field_settings")
    t.close_windows()

    p.loc("Bank booth", "Bank")
    if t.check(p.until(lambda: p.components(12), 8), "the bank"):
        p.click_component(p.component(12, 47), rest=1.2)
        p.click_component(p.component(12, 42), rest=.8)
        p.type("lob", 1.2)
        lobster = next((c for c in p.components(12) if c["component"] == 12 and c.get("obj") == 379), None)
        if t.check(lobster, "its search is typed into"):
            p.click_component(lobster, rest=1.2)
            t.check(p.slot(379, 15), "one click takes what was found")
        p.shot("field_bank")
        p.key("escape", .8)
    t.close_windows()

    p.tab("Friends List")
    p.click_component(next(c for c in p.components(429) if c["ops"] == ["Add Friend"]))
    if t.check(p.until(lambda: with_words(p, 162, "Enter name of friend"), 4), "the chat asks for a name"):
        p.type("abc")
        p.tab("Inventory")
        t.check(p.components(149), "one click opens another tab")
        p.shot("field_friend")
        p.key("return", .6)  # nobody is called so
    t.close_windows()


@step
def exchange(t):
    p = t.hand
    t.settle("0_49_54_28_31", "coins 5000", "logs 5")
    p.npc("Grand Exchange Clerk", "Exchange")
    if not t.check(p.until(lambda: p.components(465), 8), "it is open"):
        return
    p.rest(.6)
    p.shot("exchange")
    sell = with_words(p, 465, "Create Sell offer")
    if t.check(sell, "an empty offer"):
        p.click_component(sell, rest=1)
        logs = next((c for c in p.components(467) if c.get("obj") == 1511), None)
        if t.check(logs, "what one carries"):
            p.click_component(logs, rest=1)
            p.shot("exchange_offer")
            confirm = with_words(p, 465, "Confirm")
            if t.check(confirm, "the offer can be confirmed"):
                p.click_component(confirm, rest=2)
                p.shot("exchange_made")
        t.check(p.until(lambda: with_words(p, 465, "Repeat Offer"), 5), "it stands in the window")
        p.shot("exchange_made")
        tick = p.game()["tick"]
        p.rest(1.5)
        t.check(p.game()["logged_in"] and p.game()["tick"] > tick, "the server is still understood")


# ---- far and long ----


@step
def house(t):
    """One's own, and in it something that is built."""
    p = t.hand
    t.settle("0_50_50_22_18", levels=("construction 50",))
    p.say("::pohbuy", 1)
    p.say("::pohbuild", 5)
    t.check(p.player().get("instance"), "in the house", p.player())
    p.shot("house")
    if t.check(p.loc("Small Plant space 2", "Build"), "a place for a plant") and \
            t.check(p.until(lambda: p.components(458), 6), "what can be built"):
        p.shot("house_menu")
        first = min((c for c in p.components(458) if c["ops"] and c["ops"][0] != "Close"), key=lambda c: c["rect"][1])
        p.click_component(first, rest=3)
        t.check("You build" in " ".join(p.said()[-3:]), "it is built", p.said()[-3:])
        p.shot("house_built")
    t.wake_chat()
    p.say("::pohleave", 3)
    t.check(not p.player().get("instance"), "outside again", p.player())


@step
def fight_caves(t):
    """A piece of the map made for one player: in, the first wave, and out by the door."""
    p = t.hand
    t.settle("0_50_50_22_18", levels=("hitpoints 90", "defence 90", "attack 90", "strength 90"))
    p.say("::fightcave 1", 5)
    for _ in range(4):  # heard now, done when the wave is over
        p.loc("Cave entrance", "Leave", rest=.5)
        if p.until(lambda: "logout request" in " ".join(p.said()[-4:]), 4):
            break
    t.check(p.until(lambda: p.player().get("instance") and "Wave: 1" in " ".join(p.said()[-7:]), 8), "in it",
            (p.player(), p.said()[-3:]))

    def is_over():
        return "has been paused" in " ".join(p.said()[-6:])

    x, z, _ = p.tile()
    p.walk(x - 8, z - 14, seconds=30, near=3)  # into the middle: from the door one does not see all of it
    p.shot("fight_caves")
    end = time.time() + 90
    while not is_over() and time.time() < end:
        p.npc("Tz-Kih", "Attack", tries=1)
        p.until(is_over, 5)
    t.check(is_over(), "the first wave comes and is beaten", p.said()[-3:])
    if p.player().get("instance"):
        p.walk(x, z, seconds=30, near=2)
        p.loc("Cave entrance", "Leave", rest=3)
    t.check(not p.player().get("instance"), "out by the door", (p.tile(), p.said()[-3:]))


PLACES = {"falador": "0_46_52_20_50", "wilderness": "0_48_55_16_10", "karamja": "0_45_49_44_20", "canifis": "0_54_54_38_30",
          "ardougne": "0_41_51_38_40", "desert": "0_51_47_40_30", "prifddinas": "0_51_94_0_40", "zanaris": "0_37_69_20_30",
          "gnomes": "0_38_53_20_40", "sewer": "0_48_154_30_20", "kourend": "0_25_57_40_30"}


@step
def places(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    for name, where in PLACES.items():
        p.say("::tele " + where, .1)
        level, sx, sz, x, z = (int(n) for n in where.split("_"))
        t.check(p.until(lambda: p.tile() == (sx * 64 + x, sz * 64 + z, level) and not p.game()["map_loading"], 12),
                name, p.tile())
        p.rest(1)
        p.shot("place_" + name)


@step
def boat(t):
    p = t.hand
    t.settle("0_47_49_42_57")
    p.say("::vesselspawn 3", 3)
    p.say("::vesselboard", 4)
    t.check(p.tile()[0] >= 6400, "aboard", p.tile())
    p.say("::helm", 2)
    w, h = p.a.hello()["surface"]["w"], p.a.hello()["surface"]["h"]
    rows = [r["text"] for r in p.rows(w // 3, h // 4)]
    t.check("Set heading" in rows, "the helm", rows)
    p.close_menu()
    p.shot("boat")


@step
def lost_link(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    t.client.proxy.refuses = True
    t.client.proxy.cut()
    p.rest(1)
    p.shot("lost_link")
    t.client.proxy.refuses = False
    # A server that is started with --dev logs one out whose link was cut: the client then logs in afresh, to the
    # welcome screen, or is at the title. Any other server takes one back, and nothing is seen of it.
    def back():
        return p.game()["screen"] == "title" or p.components(378, "CLICK HERE TO PLAY")
    p.until(back, 20)
    t.check(p.game()["screen"] in ("game", "title"), "it knows what became of it")
    t.check(p.login("anna"), "and one is in the game again")


@step
def another_player(t):
    p = t.hand
    t.settle("0_50_50_22_18")
    p.tab("Logout")
    p.click_component(p.component(182, 8), rest=1)
    t.check(p.until(lambda: p.game()["screen"] == "title", 10), "logged out")
    p.shot("logged_out")
    t.check(p.login("bert"), "in as another")
    p.rest(1)
    t.check(p.player()["name"] == "bert", "who it is", p.player())
    p.shot("another_player")
    p.tab("Logout")
    p.click_component(p.component(182, 8), rest=1.5)
    t.check(p.login("anna"), "and back")


@step
def follow_and_trade(t):
    """Two players, each with a hand of its own: one follows the other, then a whole trade and a declined one."""
    coins, whip, trade, confirm, side = 995, 4151, 335, 334, 336
    t.world.save("cara", 3223, 3222, carries=("coins 5000", "logs 1"))
    p = t.hand
    t.settle("0_50_50_22_22", "coins 1000", "abyssal_whip")
    client = t.world.client("cara", window=t.options.window)
    try:
        other = attach(t.world.folder, "cara")
        if not t.check(other.login("cara"), "the other one is in"):
            return
        found = p.until(lambda: p.players("cara"), 5)
        rows = [r["text"] for r in p.rows(*found[0]["screen"])] if found else []
        p.close_menu()
        t.check(all(any(r.startswith(w) for r in rows) for w in ("Follow", "Trade with", "Report")), "the options", rows)
        t.check(p.use("players", "cara", "Follow"), "Follow")
        other.walk(3222, 3226, near=0)
        p.rest(3)
        here, there = p.tile(), other.tile()
        t.check(max(abs(here[0] - there[0]), abs(here[1] - there[1])) == 1, "behind them", (here, there))
        p.shot("followed")

        def press(hand, group, component, rest=1.5):
            hand.click_component([c for c in hand.components(group)
                                  if c["component"] == component and c.get("child", -1) < 0][0], rest=rest)

        def text(hand, group, component):
            return [c.get("text", "") for c in hand.components(group) if c["component"] == component]

        def both_in(group):
            return p.until(lambda: p.components(group) and other.components(group), 8)

        t.check(p.use("players", "cara", "Trade with", rest=2), "Trade with")
        line = [c for c in other.components(162) if "wishes to trade with you." in str(c.get("text", ""))]
        if not t.check(line, "the request is in the other's chatbox"):
            return
        x, y, _, h = line[-1]["rect"]
        t.check(other.choose(x + 60, y + h // 2, "Accept trade", rest=3), "accepted from there")
        t.check(both_in(trade), "the first window at both")
        t.check(p.item_row(whip, "Offer", group=side, rest=1), "the whip is offered")
        t.check(other.item_row(coins, "Offer-X", group=side, rest=1), "Offer-X")
        other.type("1234")
        other.key("return", rest=2)
        p.shot("trade_first")
        other.shot("trade_first_other")
        theirs = 28  # trademain:other_offer; 25 is one's own
        seen = [hand.carried(trade, theirs) for hand in (p, other)]
        t.check((coins, 1234) in seen[0].values() and (whip, 1) in seen[1].values(), "each sees what the other offers", seen)
        p.rest(4)
        press(p, trade, 10)
        t.check(text(other, trade, 30) == ["Other player has accepted."], "the other is told", text(other, trade, 30))
        press(other, trade, 10)
        t.check(both_in(confirm), "the second window at both")
        p.shot("trade_second")
        press(p, confirm, 13)
        press(other, confirm, 13)
        t.check(not p.components(confirm) and "Accepted trade." in " ".join(map(str, p.said())), "done", p.said()[-3:])
        p.tab("Inventory")
        other.tab("Inventory")
        mine = sum(n for o, n in p.carried().values() if o == coins)
        theirs = sum(n for o, n in other.carried().values() if o == coins)
        t.check(theirs == 5000 - 1234 and (whip, 1) in other.carried().values(), "the other has the whip and paid", other.carried())
        p.use("players", "cara", "Trade with", rest=2)
        other.use("players", "anna", "Trade with", rest=2)
        t.check(both_in(trade) and p.item_row(coins, "Offer-All", group=side, rest=1), "once more")
        press(other, trade, 13)
        t.check("Other player declined trade." in " ".join(map(str, p.said())), "declined", p.said()[-3:])
        t.check(sum(n for o, n in p.carried().values() if o == coins) == mine, "and the coins are back", p.carried())
        p.shot("trade_declined")
    finally:
        client.end()
        t.world.clients.remove(client)


@step
def plugins(t):
    p = t.restart(plugins=True)
    t.check(p.login("anna"), "in the game, with plugins")
    p.say("::tele 0_50_50_45_40", 2.5)
    p.a.request("plugin_press", title="Manage")
    p.rest(1)
    names = ("Tile Indicator (C)", "NPC Indicators", "Ground Items", "XP Tracker", "Loot Tracker", "Loot Beams", "Item Stats",
             "FPS and Memory", "Entity Highlighter", "Quest Helper")
    for name in names:
        page = p.a.request("plugin_window")["page"]
        row = next((e for e in page if e.get("text") == name), None)
        if t.check(row, name):
            p.a.request("plugin_page_input", x=p.a.request("plugin_window")["size"][0] - 55, y=row["rect"][1] - 8)
            p.rest(.7)
    p.rest(2)
    rail = [e["title"] for e in p.a.request("plugin_window")["rail"]]
    t.check({"XP Tracker", "Loot Tracker", "Quest Helper"} <= set(rail), "their entries on the rail", rail)
    p.shot("plugins")
    p = t.restart()
    t.check(p.login("anna"), "and without them again")


BUSY = {"exchange": "0_49_54_28_31", "varrock": "0_50_53_12_30", "falador": "0_46_52_20_50", "lumbridge": "0_50_50_22_18",
        "draynor": "0_48_50_10_45", "al kharid": "0_51_49_30_30"}


def footprint(pid):
    """MB, as macOS counts it. 0 elsewhere."""
    if sys.platform != "darwin":
        return 0
    said = subprocess.run(["footprint", str(pid)], capture_output=True, text=True).stdout
    found = re.search(r"Footprint: ([\d.]+) (KB|MB|GB)", said)
    return round(float(found[1]) * {"KB": 1 / 1024, "MB": 1, "GB": 1024}[found[2]]) if found else 0


@step
def busy_place(t):
    """Minutes among people, walking, turning and going elsewhere: what is late, and what it takes of the memory."""
    p, places = t.hand, list(BUSY.items())
    t.settle(places[0][1])
    dice, late, frames, sizes = random.Random(5), 0, 0, []
    end, k = time.time() + t.options.minutes * 60, 0
    while time.time() < end:
        name, where = places[k % len(places)]
        t.close_windows()
        p.say("::tele " + where, 2.5)
        level, sx, sz, x, z = (int(n) for n in where.split("_"))
        t.check(p.tile()[:2] == (sx * 64 + x, sz * 64 + z), "%s, round %d" % (name, k // len(places) + 1), p.tile())
        stay = min(end, time.time() + 40)
        while time.time() < stay:
            p.click(dice.randrange(250, 650), dice.randrange(150, 450), rest=0)
            way = dice.choice(("left", "right"))
            p.a.key(way, action="down")
            for _ in range(10):
                began = time.time()
                p.a.wait(frames=10)
                late += max(0, round((time.time() - began - .2) / .02 - 1.4))  # to ask costs up to a frame
                frames += 10
            p.a.key(way, action="up")
        sizes.append(footprint(t.client.process.pid))
        k += 1
    p.shot("busy_place")
    print("        %d frames, %d late; MB after each place: %s" % (frames, late, " ".join(str(n) for n in sizes)))
    t.check(late < frames / 100, "less than one frame in a hundred is late", late)
    round_one, last = sizes[:len(places)], sizes[-len(places):]
    if len(sizes) > len(places):
        t.check(max(last) < max(round_one) * 1.15, "it takes no more memory in the last round", sizes)


def main():
    options = ap.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("ended from outside"))  # and with it the client and the server
    t = Play(options)
    began = time.time()
    try:
        t.begin()
        wanted = [f for f in STEPS if not options.only or any(w in f.__name__ for w in options.only)]
        if title not in wanted:
            t.hand.login("anna")
            t.hand.look_down()
        for f in wanted:
            t.name = f.__name__
            if f is busy_place and options.minutes <= 0:
                continue
            print(t.name, flush=True)
            try:
                f(t)
            except Exception as wrong:
                traceback.print_exc()
                t.check(False, "it broke off", repr(wrong))
            if t.client.process.poll() is not None:
                t.failed.append("%s: THE CLIENT IS GONE, code %s: %s/client.log" % (t.name, t.client.process.returncode,
                                                                                  t.client.own))
                print("  FAIL the client is gone: it is started again")
                t.begin_again()
    finally:
        t.world.stop()
    print("\nplay_through: %d good, %d failed, %d known, %.1f minutes; pictures in %s/shots" % (
        t.good, len(t.failed), len(t.known), (time.time() - began) / 60, t.world.folder))
    for kind, ones in (("FAIL  ", t.failed), ("known ", t.known)):
        for one in ones:
            print("  " + kind + one)
    sys.exit(min(len(t.failed), 100))


if __name__ == "__main__":
    main()
