"""Is v4/README.md true of the code? check_v4.py asks it. What a machine can see of that:

  the drawing of the layers and the tables have every module once, in its layer (layers.py), and no other
  a function, a type or a file that stands in backticks is there
  how many of v3's files a module needs, `pointer/` (36: ...), is what dependencies.py has for it
"""

import pathlib
import re
import subprocess

from dependencies import MOST
from layers import LAYERS

V4 = pathlib.Path(__file__).resolve().parents[1]
ROOT = V4.parent
# What a build makes, and a name that stands for any: `x_alone_test.c`.
MADE = ("v4/build/", "x_", "compile_commands.json")


def find_folders():
    """The modules that there are: a folder with code in it. An empty one is left over from another branch."""
    return {p.name for p in V4.iterdir() if p.name not in ("build", "test", "tools") and any(p.glob("*.[ch]"))}


def read_drawing(text):
    """The layers of the drawing, from above. A row that is further in goes on with the one before."""
    drawing = re.search(r"^## The layers\n+((?: {4}.*\n)+)", text, re.M).group(1)
    layers = []
    for row in drawing.splitlines():
        names = row.split()
        if "/" in row or "'" in row:  # platform/ and game/ with what they do, and v3's libraries
            continue
        if row.startswith("      "):
            layers[-1] += names
        else:
            layers.append(names)
    return layers


def read_tables(text):
    """The folders in the first column of each table that has some."""
    tables = []
    for table in re.findall(r"(?:^\|.*\n)+", text, re.M):
        folders = re.findall(r"^\| `(\w+)/` \|", table, re.M)
        if folders:
            tables.append(folders)
    return tables


def find_faults():
    """(line, what is wrong) of each."""
    text = (V4 / "README.md").read_text(encoding="utf-8")
    faults = []

    def add(word, what):
        faults.append((text[: max(text.find(word), 0)].count("\n") + 1, what))

    layers = [set(layer) for layer in reversed(LAYERS)]
    for folder in sorted(find_folders() ^ set().union(*layers, {"game", "platform"})):
        add("## The layers", f"{folder}/ is in layers.py or in v4/, and not in both")
    for where, found, wanted in (
        ("the drawing", read_drawing(text), layers),
        ("the tables", read_tables(text), [{"platform", "game"}] + layers),
    ):
        if len(found) != len(wanted):
            add("## The layers", f"{where}: {len(found)} layers, and layers.py has {len(wanted)}")
            continue
        for names, layer in zip(found, wanted):
            for name in sorted(layer - set(names)):
                add("## The layers", f"{where}: {name} is missing in its layer")
            for name in sorted(set(names) - layer):
                add(name, f"{where}: {name} is not in this layer")
            for name in sorted({n for n in names if names.count(n) > 1}):
                add(name, f"{where}: {name} stands there twice")

    for name, count in re.findall(r"`(\w+)/`\s\((\d+):", text):
        if MOST.get(name) != int(count):
            add(f"({count}:", f"{name} needs {MOST.get(name)} of v3's files, not {count}")

    files = subprocess.run(["git", "-C", str(ROOT), "ls-files", "v4"], capture_output=True, text=True).stdout.split("\n")
    words = set()
    for file in files:
        if file.endswith((".c", ".h", ".js", ".py")) and (ROOT / file).exists():
            words.update(re.findall(r"\w+", (ROOT / file).read_text(encoding="utf-8", errors="replace")))
    for quoted in re.findall(r"`([^`\n]+)`", text):
        for name in re.findall(r"\b[A-Z]\w*_\w+", quoted):
            if name not in words:
                add(name, f"{name} is not in the code")
        for file in re.findall(r"(?<![\w./-])[\w./-]*\w\.(?:c|h|js|py|sh|md|txt|ini|patch)\b", quoted):
            if not file.startswith(MADE) and not any((at / file).exists() for at in (ROOT, V4)):
                add(file, f"{file}: there is no such file")
    return faults
