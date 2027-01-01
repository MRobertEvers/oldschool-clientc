#!/usr/bin/env python3
"""The rules of v4/README.md that a machine can check. `make -C v4 check`.

  memory      no malloc, calloc, realloc, strdup or free: ToriMem, on the right group
  io          the game asks for IO in the queue (scheduler/io_queue.h): it opens no file, is handed no
              function that does IO, and neither names nor calls v3's executor (README rule 8)
  startup     the files that say what this client is are opened by revision/revision.c alone, for the
              platform: Revision_Load is called in platform/ (and by tests)
  rules       the game reads what a plugin can change from GameCore.rules, not from the Revision
  telemetry   no print, getenv or clock of one's own: a source of src/telemetry
  layers      a module includes none beside or above it, and the platform only the headers that
              tools/layers.py lists for it (README rule 1)
  past game   the platform names no plugin host, no panel and no world of v3's: what it wants of them GameCore says
  read only   painter/ writes nothing of World (tools/boundaries.py, READ_ONLY)
  world       only World calls v3's functions of the world, and reads what it has inside (boundaries.py, WORLD_CALLERS)
  player data GameCore calls none of v3's functions for what playerdata/ has (boundaries.py, PLAYER_DATA_CALL)
  settings    only settings/ touches what the player has set where v3's script operations have it (boundaries.py,
              SETTINGS_FIELD); and whoever may have changed one calls GameCore_HandleSettingsChanges directly behind it
  varps       whoever lets a varp be written calls GameCore_HandleVarpChanges directly behind it, in the same function
  tree        only Interface calls v3's functions of the component tree, and those that boundaries.py lists
              with the reason (TREE_CALLERS); nobody reads what is in its tree past it (V3_TREE_USERS)
  v3 app      nothing of src/app or src/main
  callbacks   no function pointer in a header, but for those agreed: what one side has to know of the other
              is data (AGREED_CALLS)
  order       no call that fills a variable in one argument (f(&count)) and reads it in another: C does not say which
              comes first, and GCC for 32-bit Windows begins with the last
  names       a function says what it does and to what: no verb alone, no `x_of`, `of_x` or `tell_of_x`, and
              no word that says nothing (REFUSED_WORDS), in the names of files and structs either
  format      the repository's .clang-format (v4/tools/format.py writes it)
  readme      README.md has every module, in its layer, and names nothing that is gone (v4/tools/readme.py)
"""
import os, re, subprocess, sys

V4 = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
# What a directory may include of v4 besides itself. game/ sees all; platform/ sees game/.
RAW_MEM = re.compile(r"(?<![\w.>])(malloc|calloc|realloc|strdup|strndup|free)\s*\(")
RAW_SAY = re.compile(r"(?<!\w)(printf|puts|perror|getenv|clock_gettime|gettimeofday)\s*\(|fprintf\s*\(\s*(stderr|stdout)|fputs\s*\([^;]*(stderr|stdout)")
# These may: before there is a client.
SAYS_AND_ASKS = {
    "platform/config.c": "the command line: a usage error, and the variables that go with it",
    "platform/web/io_web.c": "the page says in a variable where the cache comes from",
}
RAW_FILE = re.compile(r"(?<!\w)(fopen|freopen|opendir|mkdir|unlink|rename)\s*\(")
# A pointer to a function that is given requests, and v3's executor called by its name.
IO_CALL = re.compile(r"\(\s*\*\s*\w+\s*\)\s*\([^;{]*?\b(?:IoQueue|ToriRS_IO\w+|Platform\w*_IO)\b|(?<!\w)Platform\w*_IO_\w+\s*\(", re.S)
# v3's readers that open files by their path.
PATH_READER = re.compile(r"(?<!\w)(BootManifest_LoadFile|\w+_LoadSources|uibuilder_manifest_from_(?:sources|revconfig_inis?)|CreateTask_UITreeBuild\w*|revconfig_load_fields_from_ini(?:_prefixed)?)\s*\(")
LOADS_REVISION = re.compile(r"(?<!\w)Revision_Load\s*\(")
# Their copies in GameCore.rules hold; only what makes the copies, or goes back to them, reads these.
CHANGEABLE = re.compile(r"revision->(features\b|profile\.camera\b)")
MAKES_RULES = ("game/game_core.c", "game/plugin_exec_settings.c")
INC = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
# What draws, and what a machine is, are the platform's alone. The core may have v3's plain data and rules
# (left), but no graphics library, no vertex format, no window and no renderer.
OUTSIDE = re.compile(r'^\s*#\s*include\s+["<]((?:core/|render/trspk_|es3/|gl[0-9]/|gles[0-9]/|webgl[0-9]?/|d3d[0-9]*/|metal/|opengl\w*/|GL/|GLES[0-9]/|EGL/|OpenGL/|SDL|platform/)[^">]*)[">]', re.M)
PLAIN = ("platform/client_scale.h", "platform/platform_worker_thread.h", "platform/device_caps.h", "platform/text_input_gate.h",
         "platform/platform_credential_form.h")
# What GameCore owns, and the platform is told of by GameCore alone.
PAST_GAME = re.compile(r"(plugin/(torirs_plugin_(host|panel|api)|plugin_panel)|world/(game_world|world)\.h|ui/uitree\.h|cs2vm2/)")
# But for a struct that v3's part of the platform fills in, in the plugins' words: GameCore is handed it as data.
FILLS_FOR_GAME = {("platform/status_report.c", "plugin/torirs_plugin_api.h")}  # perf/client_monitor.h, ToriRS_ClientMonitor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from layers import MAY, PLATFORM_HEADERS
import boundaries
import readme

# A module calls nobody back. The function pointers in the headers of all but the platform, whose own drivers are tables.
# Besides these the game answers v3's scripts (HostExec) and v3's component tree (UITreeHost), with v3's own types.
AGREED_CALLS = {
    # Pure calculations that the platform hands in: a model's vertices, as its renderer sends them.
    "worker/vertex_maker.h": {"measure_bytes", "make_vertices"},
    # The clock.
    "scheduler/scheduler_host.h": {"now_us"},
    "game/game_host.h": {"now_us"},
}
CALL = re.compile(r"\(\s*\*\s*(?:const\s+)?(\w*)\s*\)\s*\(")

# What may write a varp: playerdata/ notes it, and GameCore has to take the note there and then.
VARP_WRITE = re.compile(r"\b(PlayerData_(?:Set|Sync|Reset)Varps?(?:Long|Optimistic)?|RS_CS2Host_ScriptWriteVar\w+|RS_CS2Host_Exec)\s*\([^;]*;")

# What may change a setting that somebody has to be told of.
SETTINGS_WRITE = re.compile(r"\b(Settings_(?:SetVolume|SetWorkerThreadAllowed|ToggleTitleMusic|ApplySavedRows|NoteScriptRequest))\s*\([^;]*;")

# Words that leave the reader where they were.
REFUSED_WORDS = {"thing", "things", "part", "parts", "stuff", "own", "about", "hands"}
# After a module's name one verb is enough only if what it is done to is the module's own object: Scene_Free.
VERBS_ALONE = set("New Free Init Reset Clear Open Close Begin End Start Stop Step Update Load Connect Reconnect Logout".split())
VERBS = set("""accept add adjust advance allocate answer append apply arm ask assign attach bind blend block bring build calculate
call cancel change check choose clamp classify collect come compare compute continue convert copy count create decide decode
delete describe destroy detach disable discard dispatch do draw drop enable encode ensure escape evaluate exists expand export
extract fade feed fetch fill filter find finish fit flush focus follow forget format forward freeze gather get give go handle
has hear hide hit hold import insert install invalidate is join keep know launch leave lend let list listen look make mark
match measure merge mix move need note notify offer pack paint parse pass pause peek perform pick place play poll pop pose
post prepare present press print process produce pull pump push put queue raise read receive record recover redraw refresh
register release reload remember remove rename replace replay report request resend resize resolve restart restore resume retry
return revert run save say scale scan seek select send set settle share shift show skip sort spawn split store submit
suspend swap switch sync take tell test toggle track transform translate trim try turn unload unlock unpack unregister
use validate visit wait walk want watch weigh wipe wrap write""".split())
FUNCTION = re.compile(r"^[A-Za-z_][\w \*]*\n(\w+)\(", re.M)
TAG = re.compile(r"^(?:struct|enum) (\w+)\n\{", re.M)


FILLED = re.compile(r"\w\s*\([^()]*&\s*(\w+)\s*[,)]")


def split_arguments(text, start):
    """The arguments of the call whose bracket is open before `start`."""
    arguments, depth, begin = [], 0, start
    for i in range(start, min(len(text), start + 4000)):
        if text[i] in "([{":
            depth += 1
        elif text[i] in ")]}" and depth == 0:
            return arguments + [text[begin:i]]
        elif text[i] in ")]}":
            depth -= 1
        elif text[i] == "," and depth == 0:
            arguments.append(text[begin:i])
            begin = i + 1
    return arguments


def find_unordered_arguments(text):
    """(where, variable) of each call that fills a variable in one argument and reads it in another."""
    for call in re.finditer(r"\b(\w+)\s*\(", text):
        arguments = split_arguments(text, call.end()) if call.group(1) not in ("for", "while", "if", "switch") else ()
        for i, argument in enumerate(arguments):
            for filled in FILLED.finditer(argument):
                reads = re.compile(r"(?<![&\w.>])%s\b(?!\s*[.(]|->)" % filled.group(1))
                if any(reads.search(re.sub(r"&\s*\w+", "", other)) for other in arguments[:i] + arguments[i + 1 :]):
                    yield call.start(), filled.group(1)


def words_of_name(name):
    return [w.lower() for w in re.findall(r"[A-Z]+(?![a-z])|[A-Z]?[a-z]+|\d+", name)]


def bad_name(name):
    """What is wrong with the name of a function, or None."""
    words, module, rest = words_of_name(name), "", name
    if name[0].isupper() and "_" in name:
        module, rest = name.split("_", 1)
    does = words_of_name(rest)
    if not does or name == "main":
        return None
    if "tell_of" in name or does[-1] == "of" or does[0] == "of":
        return "says of what, and not what is done"
    if REFUSED_WORDS & set(words):
        return "the word \"%s\" says nothing" % (REFUSED_WORDS & set(words)).pop()
    if (not module and len(does) == 1) or (module and len(does) == 1 and does[0] in VERBS and rest not in VERBS_ALONE):
        return "one word: say to what it is done"
    return None


SRC = os.path.join(os.path.dirname(V4), "src")
defined = {}  # struct -> the header of v3 that has it
theirs = set()  # functions that v3 declares or calls: their names are v3's
for at, dirs, names in os.walk(SRC):
    dirs[:] = [x for x in dirs if not x.startswith("build") and x not in ("test", "editor", "torirsserver", "torirsmaped", "web")]
    for name in names:
        if name.endswith(".h"):
            with open(os.path.join(at, name), encoding="utf-8", errors="replace") as f:
                text = f.read()
                theirs.update(re.findall(r"^(?:\w[\w \*]*[ \*])?(\w+)\(", text, re.M))
                for t in re.findall(r"^struct (\w+)\s*\n?\{", text, re.M):
                    defined.setdefault(t, os.path.relpath(os.path.join(at, name), SRC))
own = {m: re.compile("^(" + "|".join((boundaries.SHARED + " " + what).split()) + ")") for m, what in boundaries.OWN.items()}
owed = set()


def names_v3(path, i, module, header, what):
    """`what` it names, of v3's `header`."""
    if module not in own or own[module].match(header):
        return
    if (module, header) in boundaries.OWED:
        owed.add((module, header))
    else:
        bad.append((path, i, "not its own", what))


bad = []


def strip(text):
    blank = lambda m: re.sub(r"[^\n]", " ", m.group(0))
    text = re.sub(r"/\*.*?\*/", blank, text, flags=re.S)
    return re.sub(r"//[^\n]*", blank, text)


for d in sorted(os.listdir(V4)):
    if d in ("build", "tools", "test") or not os.path.isdir(os.path.join(V4, d)):
        continue
    # Folders in it too: platform/web and the like.
    for path in sorted(os.path.relpath(os.path.join(at, name), V4) for at, _, names in os.walk(os.path.join(V4, d)) for name in names):
        name = os.path.basename(path)
        if not name.endswith((".c", ".h")):
            continue
        text = strip(open(os.path.join(V4, path), encoding="utf-8").read())
        for i, line in enumerate(text.split("\n"), 1):
            code = re.sub(r'"(\\.|[^"\\])*"', '""', line)
            if RAW_MEM.search(code):
                bad.append((path, i, "memory", line.strip()))
            if d != "platform" and RAW_FILE.search(code):
                bad.append((path, i, "io", line.strip()))
            if (PATH_READER.search(code) and path != "revision/revision.c") or (LOADS_REVISION.search(code) and d not in ("platform", "revision")):
                bad.append((path, i, "startup", line.strip()))
            if d == "game" and CHANGEABLE.search(code) and path not in MAKES_RULES:
                bad.append((path, i, "rules", line.strip()))
            for m in re.finditer(r"\bstruct (%s)\s*\*" % boundaries.READ_ONLY[d], code) if d in boundaries.READ_ONLY else ():
                bad.append((path, i, "read only", "struct %s without const" % m.group(1)))
            if d not in boundaries.WORLD_CALLERS:
                for m in re.finditer(boundaries.WORLD_CALL, code):
                    if m.group(1) not in boundaries.WORLD_CALCULATIONS:
                        bad.append((path, i, "world", "%s: a function of v4/world/ does this" % m.group(1)))
                for m in re.finditer(boundaries.WORLD_INSIDE, code):
                    bad.append((path, i, "world", "GameWorld.%s is World's own" % m.group(1)))
                if "GameWorld_GetV3World" in code and path not in boundaries.V3_WORLD_USERS:
                    bad.append((path, i, "world", "GameWorld_GetV3World is for v3's own functions (V3_WORLD_USERS)"))
            for m in re.finditer(boundaries.TREE_CALL, code):
                if not re.fullmatch(boundaries.TREE_CALLERS.get(d, (r"(?!)",))[0], m.group(1)):
                    bad.append((path, i, "tree", "%s: a function of v4/interface/ does this" % m.group(1)))
            if d != "interface" and "Interface_GetTree(" in code and path not in boundaries.V3_TREE_USERS:
                bad.append((path, i, "tree", "Interface_GetTree is for v3's own functions (V3_TREE_USERS)"))
            if d != "interface" and re.search(r"Interface_GetTree\([^;]*?\)\s*->|\btree->\w", code) and d not in boundaries.TREE_CALLERS:
                bad.append((path, i, "tree", "what is in the interface's tree is its own"))
            if d != "platform" and re.search(r"\bPlatform\w*_IO\b", code):
                bad.append((path, i, "io", "v3's executor is the platform's: put a request into the queue"))
            for m in re.finditer(boundaries.PLAYER_DATA_CALL, code) if d == "game" else ():
                if m.group(1) not in boundaries.PLAYER_DATA_CALCULATIONS:
                    bad.append((path, i, "player data", "%s: a function of v4/playerdata/ does this" % m.group(1)))
            if "PlayerData_GetV3Data" in code and d != "playerdata" and path not in boundaries.V3_PLAYER_DATA_USERS:
                bad.append((path, i, "player data", "PlayerData_GetV3Data is for v3's own functions (V3_PLAYER_DATA_USERS)"))
            if d not in ("settings", "platform"):
                for m in list(re.finditer(boundaries.SETTINGS_FIELD, code)) + list(re.finditer(boundaries.SETTINGS_CALL, code)):
                    bad.append((path, i, "settings", "%s: a function of v4/settings/ does this" % m.group(1)))
                for call, only in boundaries.SETTINGS_FOR_V3.items():
                    if call + "(" in code and path != only:
                        bad.append((path, i, "settings", "%s is for %s alone" % (call, only)))
            if RAW_SAY.search(code) and path not in SAYS_AND_ASKS:
                bad.append((path, i, "telemetry", line.strip()))
        if name.endswith(".h") and d != "platform":
            calls = {m.group(1): text[: m.start()].count("\n") + 1 for m in CALL.finditer(text)}
            for call, i in calls.items():
                if call not in AGREED_CALLS.get(path, ()):
                    bad.append((path, i, "callback", "a function pointer: %s" % (call or "without a name")))
            for call in AGREED_CALLS.get(path, set()) - calls.keys():
                bad.append(("tools/check_v4.py", 0, "mended", "take %s: %s out of AGREED_CALLS" % (path, call)))
        for m in VARP_WRITE.finditer(text) if d == "game" else ():
            if not re.match(r"\s*GameCore_HandleVarpChanges\(", text[m.end() :]):
                bad.append((path, text[: m.start()].count("\n") + 1, "varps", "%s: GameCore_HandleVarpChanges has to be next" % m.group(1)))
        for m in SETTINGS_WRITE.finditer(text) if d == "game" else ():
            if not re.match(r"\s*GameCore_HandleSettingsChanges\(", text[m.end() :]):
                bad.append((path, text[: m.start()].count("\n") + 1, "settings", "%s: GameCore_HandleSettingsChanges has to be next" % m.group(1)))
        for m in IO_CALL.finditer(text) if d != "platform" else ():
            bad.append((path, text[: m.start()].count("\n") + 1, "io", " ".join(m.group(0).split())))
        for inc in OUTSIDE.findall(text) if d != "platform" else ():
            if inc not in PLAIN and not os.path.exists(os.path.join(V4, inc)):
                bad.append((path, text[: text.index(inc)].count("\n") + 1, "platform's", inc))
        for m in re.finditer(r"^struct (\w+);", text, re.M):
            if m.group(1) in defined:
                names_v3(path, text[: m.start()].count("\n") + 1, d, defined[m.group(1)], "struct %s (%s)" % (m.group(1), defined[m.group(1)]))
        for inc in INC.findall(text):
            i = text[: text.index('"%s"' % inc)].count("\n") + 1
            top = inc.split("/")[0]
            if not os.path.exists(os.path.join(V4, inc)) and os.path.exists(os.path.join(SRC, inc)):
                names_v3(path, i, d, inc, inc)
            if d == "platform" and PAST_GAME.match(inc) and (path, inc) not in FILLS_FOR_GAME:
                bad.append((path, i, "past game", inc))
            if re.match(r"(app/|main/|app\.h)", inc):
                bad.append((path, i, "v3 app", inc))
            if not os.path.exists(os.path.join(V4, inc)) or top == d:
                continue
            if d == "game" or (inc in PLATFORM_HEADERS if d == "platform" else top in MAY.get(d, ())):
                continue
            bad.append((path, i, "layers", inc))
for at, dirs, names in os.walk(V4):
    dirs[:] = sorted(d for d in dirs if not (at == V4 and d in ("build", "tools", "test")))
    for name in sorted(names):
        if not name.endswith((".c", ".h")):
            continue
        path = os.path.relpath(os.path.join(at, name), V4)
        text = strip(open(os.path.join(at, name), encoding="utf-8").read())
        # A file is named for what is in it.
        if REFUSED_WORDS & set(words_of_name(name)):
            bad.append((path, 1, "name", "no file is called that"))
        for m in FUNCTION.finditer(text):
            wrong = bad_name(m.group(1)) if m.group(1) not in theirs else None
            if wrong:
                bad.append((path, text[: m.start(1)].count("\n") + 1, "name", "%s: %s" % (m.group(1), wrong)))
        for at_call, variable in find_unordered_arguments(text):
            bad.append((path, text[:at_call].count("\n") + 1, "order", "%s is filled in one argument and read in another" % variable))
        for m in TAG.finditer(text):
            if REFUSED_WORDS & set(words_of_name(m.group(1))):
                bad.append((path, text[: m.start(1)].count("\n") + 1, "name", m.group(1)))
# v3's own audits: a walk of the whole interface is metered, and no switch is in a protothread.
for tool in ("tree_walk_audit.py", "pt_switch_audit.py"):
    for d in MAY.keys() | {"game"}:
        found = subprocess.run([sys.executable, os.path.join(V4, "..", "tools", tool), os.path.join(V4, d)], capture_output=True, text=True).stdout
        if "total 0" not in found:
            bad.append((d, 0, tool, found.strip().split("\n")[0]))
said = subprocess.run([sys.executable, os.path.join(V4, "tools", "format.py"), "--check"], capture_output=True, text=True)
if said.returncode:
    bad.append(("tools/format.py", 0, "format", "run it: " + said.stdout.strip().split("\n")[-1]))
bad += [("README.md", i, "readme", what) for i, what in readme.find_faults()]
for row in sorted(boundaries.OWED - owed):
    bad.append(("tools/boundaries.py", 0, "mended", "take %s: %s out of OWED" % row))
for row in bad:
    print("v4/%s:%d: %s: %s" % row)
if owed:
    print("check_v4: %d places where a module names what is not its own are still to be mended (tools/boundaries.py)" % len(owed))
print("check_v4: %s" % ("%d to fix" % len(bad) if bad else "PASS"))
sys.exit(1 if bad else 0)
