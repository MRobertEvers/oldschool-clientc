#!/usr/bin/env python3
"""The rules of v4/README.md that a machine can check. `make -C v4 check`.

  memory      no malloc, calloc, realloc, strdup or free: ToriMem, on the right group
  io          the game asks for IO in the queue (scheduler/io_queue.h): it opens no file, is handed no
              function that does IO, and calls no executor (README rule 8)
  startup     the files that say what this client is are opened by revision/revision.c alone, for the
              platform: Revision_Load is called in platform/ (and by tests)
  rules       the game reads what a plugin can change from GameCore.rules, not from the Revision
  telemetry   no print, getenv or clock of one's own: a source of src/telemetry
  layers      a module includes no other module (README rule 1)
  past game   the platform names no plugin host, no panel and no world of v3's: what it wants of them GameCore says
  read only   painter/ writes nothing of World (tools/boundaries.py, READ_ONLY)
  world       only World calls v3's functions of the world, and reads what it has inside (boundaries.py, WORLD_CALLERS)
  v3 app      nothing of src/app or src/main
  callbacks   no function pointer in a header, but for those agreed: what one side has to know of the other
              is data (AGREED_CALLS)
  format      the repository's .clang-format (v4/tools/format.py writes it)
"""
import os, re, subprocess, sys

V4 = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
# What a directory may include of v4 besides itself. game/ sees all; platform/ sees game/.
RAW_MEM = re.compile(r"(?<![\w.>])(malloc|calloc|realloc|strdup|strndup|free)\s*\(")
RAW_SAY = re.compile(r"(?<!\w)(printf|puts|perror|getenv|clock_gettime|gettimeofday)\s*\(|fprintf\s*\(\s*(stderr|stdout)|fputs\s*\([^;]*(stderr|stdout)")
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
PLAIN = ("platform/client_scale.h", "platform/platform_worker_thread.h", "platform/platform_io.h", "platform/device_caps.h", "platform/text_input_gate.h")
# What GameCore owns, and the platform is told of by GameCore alone.
PAST_GAME = re.compile(r"(plugin/(torirs_plugin_(host|panel|api)|plugin_panel)|world/(game_world|world)\.h|ui/uitree\.h|cs2vm2/)")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from layers import MAY
import boundaries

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

SRC = os.path.join(os.path.dirname(V4), "src")
defined = {}  # struct -> the header of v3 that has it
for at, dirs, names in os.walk(SRC):
    dirs[:] = [x for x in dirs if not x.startswith("build") and x not in ("test", "editor", "torirsserver", "torirsmaped", "web")]
    for name in names:
        if name.endswith(".h"):
            with open(os.path.join(at, name), encoding="utf-8", errors="replace") as f:
                for t in re.findall(r"^struct (\w+)\s*\n?\{", f.read(), re.M):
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
    for name in sorted(os.listdir(os.path.join(V4, d))):
        if not name.endswith((".c", ".h")):
            continue
        path = "%s/%s" % (d, name)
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
            # A usage error before the client exists is the command line's own.
            if RAW_SAY.search(code) and path != "platform/config.c":
                bad.append((path, i, "telemetry", line.strip()))
        if name.endswith(".h") and d != "platform":
            calls = {m.group(1): text[: m.start()].count("\n") + 1 for m in CALL.finditer(text)}
            for call, i in calls.items():
                if call not in AGREED_CALLS.get(path, ()):
                    bad.append((path, i, "callback", "a function pointer: %s" % (call or "without a name")))
            for call in AGREED_CALLS.get(path, set()) - calls.keys():
                bad.append(("tools/check_v4.py", 0, "mended", "take %s: %s out of AGREED_CALLS" % (path, call)))
        for m in IO_CALL.finditer(text) if d != "platform" else ():
            bad.append((path, text[: m.start()].count("\n") + 1, "io", " ".join(m.group(0).split())))
        for inc in OUTSIDE.findall(text) if d != "platform" else ():
            if inc not in PLAIN and not os.path.exists(os.path.join(V4, inc)):
                bad.append((path, text[: text.index(inc)].count("\n") + 1, "platform's", inc))
        for m in re.finditer(r"^struct (\w+);", text, re.M):
            if m.group(1) in defined:
                names_v3(path, text[: m.start()].count("\n") + 1, d, defined[m.group(1)], "struct %s (%s)" % (m.group(1), defined[m.group(1)]))
        # A file is named for what is in it: "part" says only that it belongs to something.
        if re.search(r"(^|_)parts?[_.]", name):
            bad.append((path, 1, "name", "a file is no \"part\""))
        for inc in INC.findall(text):
            i = text[: text.index('"%s"' % inc)].count("\n") + 1
            top = inc.split("/")[0]
            if not os.path.exists(os.path.join(V4, inc)) and os.path.exists(os.path.join(SRC, inc)):
                names_v3(path, i, d, inc, inc)
            if d == "platform" and PAST_GAME.match(inc):
                bad.append((path, i, "past game", inc))
            if re.match(r"(app/|main/|app\.h)", inc):
                bad.append((path, i, "v3 app", inc))
            if not os.path.exists(os.path.join(V4, inc)) or top == d:
                continue
            if d == "game" or top in MAY.get(d, ()):
                continue
            bad.append((path, i, "layers", inc))
# v3's own audits: a walk of the whole interface is metered, and no switch is in a protothread.
for tool in ("tree_walk_audit.py", "pt_switch_audit.py"):
    for d in MAY.keys() | {"game"}:
        found = subprocess.run([sys.executable, os.path.join(V4, "..", "tools", tool), os.path.join(V4, d)], capture_output=True, text=True).stdout
        if "total 0" not in found:
            bad.append((d, 0, tool, found.strip().split("\n")[0]))
said = subprocess.run([sys.executable, os.path.join(V4, "tools", "format.py"), "--check"], capture_output=True, text=True)
if said.returncode:
    bad.append(("tools/format.py", 0, "format", "run it: " + said.stdout.strip().split("\n")[-1]))
for row in sorted(boundaries.OWED - owed):
    bad.append(("tools/boundaries.py", 0, "mended", "take %s: %s out of OWED" % row))
for row in bad:
    print("v4/%s:%d: %s: %s" % row)
if owed:
    print("check_v4: %d places where a module names what is not its own are still to be mended (tools/boundaries.py)" % len(owed))
print("check_v4: %s" % ("%d to fix" % len(bad) if bad else "PASS"))
sys.exit(1 if bad else 0)
