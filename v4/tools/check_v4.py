#!/usr/bin/env python3
"""The rules of v4/README.md that a machine can check. `make -C v4 check`.

  memory      no malloc, calloc, realloc, strdup or free: ToriMem, on the right group
  telemetry   no print, getenv or clock of one's own: a source of src/telemetry
  layers      a module includes no other module (README rule 1)
  v3 app      nothing of src/app or src/main
  format      the repository's .clang-format (v4/tools/format.py writes it)
"""
import os, re, subprocess, sys

V4 = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
# What a directory may include of v4 besides itself. game/ sees all; platform/ sees game/.
# The layers, from below. A module may call those in a lower layer, and none beside or above it. GameCore (game/) is over
# all of them and coordinates; the platform is over GameCore.
LAYERS = (
    ("timing", "device", "worker", "revision", "compare"),
    ("scheduler", "configs", "session"),
    ("world", "scene", "scripts"),
    ("interface", "painter", "worldbuilder", "sound", "minimap", "overlays", "worldmap", "maploading", "title", "plugins"),
)
MAY = {}
for i, layer in enumerate(LAYERS):
    MAY.update((module, tuple(sum(LAYERS[:i], ()))) for module in layer)
MAY["platform"] = ("game", "scene", "plugins", "worker")
RAW_MEM = re.compile(r"(?<![\w.>])(malloc|calloc|realloc|strdup|strndup|free)\s*\(")
RAW_SAY = re.compile(r"(?<!\w)(printf|puts|perror|getenv|clock_gettime|gettimeofday)\s*\(|fprintf\s*\(\s*(stderr|stdout)|fputs\s*\([^;]*(stderr|stdout)")
INC = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
# What draws, and what a machine is, are the platform's alone. The core may have v3's plain data and rules
# (left), but no graphics library, no vertex format, no window and no renderer.
OUTSIDE = re.compile(r'^\s*#\s*include\s+["<]((?:core/|render/trspk_|es3/|gl[0-9]/|gles[0-9]/|webgl[0-9]?/|d3d[0-9]*/|metal/|opengl\w*/|GL/|GLES[0-9]/|EGL/|OpenGL/|SDL|platform/)[^">]*)[">]', re.M)
PLAIN = ("platform/platform_worker_thread.h", "platform/platform_worker_io.h", "platform/platform_io.h", "platform/device_caps.h", "platform/text_input_gate.h")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import boundaries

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
            # A usage error before the client exists is the command line's own.
            if RAW_SAY.search(code) and path != "platform/config.c":
                bad.append((path, i, "telemetry", line.strip()))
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
            if re.match(r"(app/|main/|app\.h)", inc):
                bad.append((path, i, "v3 app", inc))
            if not os.path.exists(os.path.join(V4, inc)) or top == d:
                continue
            if d == "game" or inc in ("game/game_host.h", "game/game_config.h") or top in MAY.get(d, ()):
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
