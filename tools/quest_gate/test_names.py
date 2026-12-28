#!/usr/bin/env python3
"""Every content name a test or the driver passes as a literal exists.

`make -C src check-test-names`. A name the content no longer has is not an
error at run time in most of its places: `::setvar` answers a chat line,
`t.var.server` answers "not_found" and a caller's `or -1` swallows it, a pcall
eats the rest -- so a renamed variable leaves a test that passes, or fails far
away, having tested nothing (varb19574_..., varp8023_barbarian_vial_smash, the
hotspot varbits: three rounds of it in December 2026). This reads the Lua and
the world's id tables, and runs nothing.

WHAT IS CHECKED, in test/**/*.lua and script/plugins/quest_driver/*.lua:

  * a literal that reaches a symbol lookup. The lookups are the driver's own
    (api_drive.symbol(kind, name), api_drive.component(name), ...); which verb
    takes which name where is READ FROM THE DRIVER, not listed here: a
    function whose parameter reaches a lookup needs a name of that kind, and
    so does its caller, up to the literal. A test's own helpers count the same
    way. A parameter that is looked up as two kinds takes a name of either.
  * a cheat line ("::give NAME", "::setvar NAME ^constant", "::complete NAME",
    ...): the cheat exists (torirs_server_world.c's own, or a [debugproc] of
    the world), and each argument it types as a name is one. What the engine
    refuses whatever the name -- a varp that carries varbits, a level outside
    1..99 -- is told too.
  * any literal spelled as a variable (varp_..., varbit_..., varc_...), passed
    or not, and any of the retired id-carrying spellings (varp8023_...,
    varb19273_...).
  * a name built from a literal part and a part this cannot read ("varbit_x_"
    .. slot, string.format("...%d", n)): at least one name of the kind fits.

A name joined of two parts that each vary ("connection" .. a .. "_" .. b) is
held loosely: one of the joins must exist, since the loop need not use all.

A name that is meant not to exist says so on its line or the line above, and
so does a lookup that is a question (is this an obj?) and not a need:
    -- names-exempt: <why>
    -- names-exempt: /^[#%]/ <why>        (only the names this matches)
A test that runs on another world than the tree's own names it in its head:
    -- names-world: torirs
What could not be read (a name computed from a run's own answer) is counted at
the end, never passed over in silence; --unread lists it.
"""

import argparse
import collections
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.append(HERE)
sys.path.append(os.path.dirname(HERE))

import lua_ast  # noqa: E402
import world_files  # noqa: E402  (the world and its lists)

DRIVER_DIR = os.path.join(REPO, "script", "plugins", "quest_driver")
DRIVER_PARTS = os.path.join(REPO, "src", "plugin", "torirs_plugin_drive_parts.h")
CHEATS_C = os.path.join(REPO, "src", "torirsserver", "torirs_server_world.c")
EXEMPT = re.compile(r"names-exempt:\s*(?:/((?:[^/\\]|\\.)+)/)?")
WORLD = re.compile(r"names-world:\s*(\w+)")

PACKS = ("obj", "npc", "loc", "seq", "spotanim", "varp", "varbit", "varc", "inv", "stat", "dbrow", "enum")
VAR = ("varp", "varbit")
SPELLED = re.compile(r"(varp|varbit|varc)_[a-z0-9_]+\Z")
RETIRED = re.compile(r"(?:varp|varb|varbit|varc)\d+_[a-z0-9_]+")

# The engine's own cheats (handle_cheat): the arguments that are names. A
# cheat not listed takes none, or is content's and typed by its [debugproc].
ENGINE_ARGS = {
    "setvar": (VAR, "value"), "give": (("obj",),), "wield": (("obj",),), "setlevel": (("stat",),),
    "spawn": (("npc",),), "kill": (("npc",),), "transmog": (("npc",),), "talk": (("npc",),),
    "charge": (("obj",),), "blowpipe": (("obj",),), "useon": (("obj",), ("obj",)),
}
# What those take in a name's place.
WORDS = {"transmog": ("off",), "blowpipe": ("none",)}
# A [debugproc] parameter's type -> the kind its argument names.
PROC_TYPES = {"obj": "obj", "namedobj": "obj", "npc": "npc", "loc": "loc", "stat": "stat", "seq": "seq",
              "spotanim": "spotanim", "inv": "inv", "dbrow": "dbrow", "interface": "interface",
              "component": "component", "varp": "varp", "enum": "enum"}
# The lookups the plugin API answers itself: (argument index -> kinds); "kind"
# marks symbol()'s first argument, which names the kind of its second.
LOOKUPS = {"symbol": {1: "kind"}, "component": {0: ("component",)}, "model_pose": {0: ("component",)},
           "cheat": {0: ("cheat line",)}}
LINE = "cheat line"
WHOLE_CHEAT = re.compile(r"::~?[A-Za-z]\w*(?: +[\w^:.,#~-]+)*\Z")

# Words a flow-blind reading meets where a name is wanted: the driver's own
# answers and the names of the kinds. No content name is one of them.
NOT_NAMES = frozenset("""ok timeout refused not_found no_row not_visible unsupported covered mismatch died
null npc obj loc""".split())

LIMIT = 4000


# ---------------------------------------------------------------- the content

class Content:
    def __init__(self, tree, world=None):
        self.world = world = world or world_files.world(tree)
        pack = os.path.join(tree, "pack", self.world)
        self.names = {kind: self._pack(os.path.join(pack, kind + ".pack")) for kind in PACKS}
        self.names["interface"] = set()
        self.names["component"] = set()
        # A world on top of the tree's own keeps only the interfaces it adds.
        tables = {os.path.join(tree, "pack", w, "3_interfaces.pack") for w in (world, world_files.world(tree))}
        for line in (line for table in sorted(tables) for line in open(table, encoding="utf-8")):
            m = re.match(r'\d+=(\S+)(?:\s+file\("([^"]+)"\))?', line)
            if not m:
                continue
            self.names["interface"].add(m.group(1))
            members = os.path.join(tree, "interfaces", (m.group(2) or m.group(1)) + ".compack")
            if os.path.isfile(members):
                self.names["component"].update(
                    m.group(1) + ":" + member for member in self._pack(members))
        self.tree = tree
        self.bare = {}
        self.constants = set()
        self.procs = {}
        for rel in world_files.listed("script", tree, (".rs2", ".constant"), world):
            text = open(os.path.join(tree, rel), encoding="utf-8", errors="replace").read()
            if rel.endswith(".constant"):
                self.constants.update(re.findall(r"^\s*\^(\w+)\s*=", text, re.M))
                continue
            for name, params in re.findall(r"^\[debugproc,([^\]]+)\](?:\(([^)]*)\))?", text, re.M):
                self.procs[name.lstrip("~")] = [PROC_TYPES.get(p.split()[0]) for p in params.split(",") if p.strip()]
        # A varp that carries varbits: `::setvar` refuses to write one whole.
        self.carriers = set()
        for rel in world_files.listed("varbit", tree, None, world):
            self.carriers.update(re.findall(r"^basevar=(\S+)", open(os.path.join(tree, rel), encoding="utf-8",
                                                                    errors="replace").read(), re.M))
        self.engine = set(re.findall(r'(?:strn?cmp|sscanf)\(\s*text,\s*"([a-z]+)', open(CHEATS_C, encoding="utf-8").read()))
        self.spoken = {kind: self._spoken(tree, kind) for kind in ("obj", "npc")}

    @staticmethod
    def _pack(path):
        """The names of an `id=name` table; one of our own, which has no id, is
        its name alone."""
        out = set()
        for line in open(path, encoding="utf-8"):
            words = line.partition("=")[2].split() if "=" in line else line.split()
            if words and not words[0].startswith(("#", ";", "//")):
                out.add(words[0])
        return out

    def _spoken(self, tree, kind):
        """Display names, underscored: the engine's cheats take an obj or an npc
        "by the name a player would say it out loud" (cheat_id_from_name)."""
        out = set()
        for rel in world_files.listed(kind, tree, None, self.world):
            for name in re.findall(r"^name=(.+)$", open(os.path.join(tree, rel), encoding="utf-8",
                                                       errors="replace").read(), re.M):
                out.add(re.sub(r"[^a-z0-9]+", "_", name.lower().replace("'", "")).strip("_"))
        return out

    def has(self, kinds, name):
        return any(name in self.names[k] for k in kinds)

    def fits(self, kinds, pattern):
        return any(pattern.match(name) for k in kinds for name in self.names[k])

    def near(self, kinds, name):
        """A few present names that share the longest tail or head: a hint, never a verdict."""
        tail = re.sub(r"^(?:varp|varb|varbit|varc)\d*_", "", name)
        hits = []
        for kind in kinds:
            if kind not in self.bare:
                self.bare[kind] = [(re.sub(r"^(?:varp|varbit|varc)_(?:torirs_)?", "", have), have)
                                   for have in self.names[kind]]
            hits += [have for bare, have in self.bare[kind]
                     if tail and (have.endswith(tail) or (len(bare) > 6 and tail.endswith(bare)))]
        return sorted(hits, key=len)[:3]


# ------------------------------------------------------------- abstract values
#
# A value is a list of atoms. Text is ("text", parts, where): parts a tuple of
# strings and holes, a hole None (unread) or a parameter atom. The rest:
# ("param", func, index, path), ("table", Table), ("func", Func),
# ("ns", path) -- a field of the driver's root, or of api_drive.

NONE = ()


class Func:
    def __init__(self, node, scope, unit):
        self.node, self.unit = node, unit
        self.scope = Scope(scope, self, unit)
        self.wants = {}      # (index, path) -> set of kinds, or of ("kindof", index, path)
        self.callers = []    # calls whose callee is this function
        for i, name in enumerate(node[2]):
            if name == "t" or name == "QD":
                self.scope.names[name] = Sym([("ns", ())])
            else:
                self.scope.names[name] = Sym([("param", self, i, ())])


class From(int):
    """Every whole key from this one up."""


def meets(have, want):
    """May a key `have` be the key `want`? None is a key that was not read."""
    if have is None or want is None:
        return True
    if isinstance(want, From):
        return not isinstance(have, str) and have >= int(want)
    if isinstance(have, From):
        return meets(want, have)
    return have == want


class Table:
    __slots__ = ("items", "scope")

    def __init__(self, items, scope):
        self.items, self.scope = items, scope


class Sym:
    """One local or global: the expressions ever given to it, and to its fields."""
    __slots__ = ("atoms", "exprs", "fields", "busy", "memo", "loose")

    def __init__(self, atoms=()):
        self.atoms = list(atoms)
        self.exprs = []      # (expr, scope, how): how None | "key" | "value"
        self.fields = {}     # path of keys -> [(expr, scope)]
        self.loose = None    # is one of those paths unread in part? asked after loading
        self.busy = False
        self.memo = None

    def given(self, keys):
        """What was assigned to this path; a key neither side could read fits any."""
        if not any(k is None or isinstance(k, From) for k in keys):
            out = list(self.fields.get(keys, ()))
            paths = [p for p in self.fields if any(k is None or isinstance(k, From) for k in p)] if self.wild() else ()
        else:
            out, paths = [], self.fields
        for path in paths:
            if len(path) == len(keys) and all(meets(a, b) for a, b in zip(path, keys)):
                out += self.fields[path]
        return out

    def wild(self):
        if self.loose is None:
            self.loose = any(k is None or isinstance(k, From) for p in self.fields for k in p)
        return self.loose


class Scope:
    __slots__ = ("up", "names", "func", "unit")

    def __init__(self, up, func=None, unit=None):
        self.up, self.names = up, {}
        self.func = func or (up.func if up else None)
        self.unit = unit or (up.unit if up else None)

    def find(self, name):
        scope = self
        while scope is not None:
            sym = scope.names.get(name)
            if sym is not None:
                return sym
            scope = scope.up
        return None


class Unit:
    """One file (the driver's parts share the driver's scope)."""
    def __init__(self, path, scope):
        self.path = os.path.relpath(path, REPO)
        self.scope = Scope(scope, None, self)
        self.exempt = {}         # line -> None (every name) or a pattern
        self.world = None        # another world than the tree's own


class Reader:
    def __init__(self, content):
        self.content = content
        self.root = {}           # driver root path -> Sym
        self.calls = []          # (node, scope, unit)
        self.texts = []          # (expr, scope, unit): whole string expressions
        self.found = {}          # (path, line, text) -> message
        self.checked = set()
        self.unread = set()
        self.driver_scope = Scope(None)
        self.funcs = {}
        self.memo = {}
        self.tables = {}
        self.wanted = {}         # (unit, line, parts, group) -> kinds
        self.groups, self.met = {}, set()
        self.worlds = {}
        self.other = NOT_NAMES
        self.cut = False

    # ---- collecting

    def load(self, path, scope=None):
        text = open(path, encoding="utf-8").read()
        tree, comments = lua_ast.parse(text, os.path.relpath(path, REPO))
        unit = Unit(path, self.driver_scope)
        if scope is not None:       # a driver part: its chunk-scope locals are every part's
            unit.scope.names = scope.names
        for line, comment in comments.items():
            m = EXEMPT.search(comment)
            if m:
                pattern = re.compile(m.group(1)) if m.group(1) else None
                unit.exempt[line] = unit.exempt[line + 1] = pattern
            m = WORLD.search(comment)
            if m:
                unit.world = m.group(1)
        self.block(tree, unit.scope, unit)
        return unit

    def block(self, block, scope, unit):
        for stmt in block[2]:
            kind = stmt[0]
            if kind == "local":
                for e in stmt[3]:
                    self.expr(e, scope, unit)
                for i, name in enumerate(stmt[2]):
                    sym = scope.names.get(name)
                    if sym is None:
                        sym = scope.names[name] = Sym()
                    if i < len(stmt[3]):
                        sym.exprs.append((stmt[3][i], scope, None))
            elif kind == "localfunc":
                sym = scope.names.setdefault(stmt[2], Sym())
                sym.exprs.append((stmt[3], scope, None))
                self.expr(stmt[3], scope, unit)
            elif kind == "assign":
                for e in stmt[3]:
                    self.expr(e, scope, unit)
                for i, target in enumerate(stmt[2]):
                    if i < len(stmt[3]):
                        self.assign(target, stmt[3][i], scope, unit)
            elif kind == "expr":
                self.expr(stmt[2], scope, unit)
            elif kind == "return":
                for e in stmt[2]:
                    self.expr(e, scope, unit)
                if scope.func is not None:
                    scope.func.returns = getattr(scope.func, "returns", [])
                    if stmt[2]:
                        scope.func.returns.append((stmt[2][0], scope))
            elif kind == "fornum":
                for e in stmt[3]:
                    self.expr(e, scope, unit)
                inner = Scope(scope)
                start = stmt[3][0][2] if stmt[3][0][0] == "num" else None
                inner.names[stmt[2]] = Sym([("range", From(start))] if start else [None])
                self.block(stmt[4], inner, unit)
            elif kind == "forin":
                for e in stmt[3]:
                    self.expr(e, scope, unit)
                inner = Scope(scope)
                source = stmt[3][0]
                over = source[3][0] if source[0] == "call" and source[2][0] == "name" and \
                    source[2][2] in ("ipairs", "pairs") and source[3] else None
                for i, name in enumerate(stmt[2]):
                    sym = inner.names[name] = Sym()
                    if over is not None and i < 2:
                        if i == 1 or source[2][2] == "pairs":
                            sym.exprs.append((over, scope, "key" if i == 0 else "value"))
                self.block(stmt[4], inner, unit)
            elif kind == "cond":
                for e in stmt[2]:
                    self.expr(e, scope, unit)
                for body in stmt[3]:
                    self.block(body, Scope(scope), unit)

    def assign(self, target, value, scope, unit):
        if target[0] == "name":
            sym = scope.find(target[2])
            if sym is None:
                top = scope
                while top.up is not None and top.up is not self.driver_scope:
                    top = top.up
                sym = top.names.setdefault(target[2], Sym())
            sym.exprs.append((value, scope, None))
            return
        if target[0] != "index":
            return
        self.expr(target[2], scope, unit)
        if target[3][0] != "str":
            self.expr(target[3], scope, unit)
        keys, base = [], target
        while base[0] == "index":
            keys.append(self.key(base[3], scope))
            base = base[2]
        keys.reverse()
        if base[0] != "name":
            return
        sym = scope.find(base[2])
        if base[2] == "QD" or (base[2] == "t" and (sym is None or ("ns", ()) in sym.atoms)):
            if None not in keys:
                self.root.setdefault(tuple(keys), Sym()).exprs.append((value, scope, None))
            return
        if sym is not None:
            sym.fields.setdefault(tuple(keys), []).append((value, scope))

    @staticmethod
    def key(expr, scope):
        """The key an index names: a string, a whole number, From(n) for a loop's
        variable that starts at n, or None."""
        if expr[0] in ("str", "num"):
            return expr[2]
        if expr[0] == "name" and scope is not None:
            sym = scope.find(expr[2])
            if sym is not None and sym.atoms and isinstance(sym.atoms[0], tuple) and sym.atoms[0][0] == "range":
                return sym.atoms[0][1]
        return None

    def expr(self, e, scope, unit, inner=False):
        """Record the calls, functions and string expressions under `e`."""
        kind = e[0]
        if kind == "str" or (kind == "bin" and e[2] == ".."):
            if not inner:
                self.texts.append((e, scope, unit))
            if kind == "bin":
                for side in e[3:]:
                    self.expr(side, scope, unit, side[0] == "str" or (side[0] == "bin" and side[2] == ".."))
        elif kind == "bin":
            self.expr(e[3], scope, unit)
            self.expr(e[4], scope, unit)
        elif kind == "un":
            self.expr(e[3], scope, unit)
        elif kind == "index":
            self.expr(e[2], scope, unit)
            if e[3][0] != "str":
                self.expr(e[3], scope, unit)
        elif kind == "call":
            self.expr(e[2], scope, unit)
            for a in e[3]:
                self.expr(a, scope, unit)
            self.calls.append((e, scope, unit))
        elif kind == "method":
            self.expr(e[2], scope, unit)
            for a in e[4]:
                self.expr(a, scope, unit)
        elif kind == "table":
            for key, value in e[2]:
                if key is not None:
                    self.expr(key, scope, unit)
                self.expr(value, scope, unit)
        elif kind == "func":
            func = Func(e, scope, unit)
            self.funcs[id(e)] = func
            self.block(e[3], func.scope, unit)

    # ---- values

    def value(self, e, scope, depth=0):
        """The atoms `e` may be. Kept once read whole: a reading cut short (a
        cycle, the depth) is kept too when it started at the top, where a
        second reading would be cut at the same places."""
        if e[0] in ("str", "table", "func"):
            return self.read(e, scope, depth)
        key = (id(e), id(scope))
        have = self.memo.get(key)
        if have is not None:
            return have
        cut, self.cut = self.cut, False
        out = list(dict.fromkeys(self.read(e, scope, depth), None)) if depth < 40 else []
        if depth >= 40:
            self.cut = True
        if not self.cut or depth == 0:
            self.memo[key] = out
        self.cut = self.cut or cut
        return out

    def read(self, e, scope, depth):
        kind = e[0]
        if kind == "str":
            return [("text", (e[2],), (scope.unit, e[1]))]
        if kind == "table":
            key = (id(e), id(scope))
            return [self.tables.setdefault(key, ("table", Table(e[2], scope)))]
        if kind == "func":
            return [("func", self.funcs[id(e)])]
        if kind == "name":
            if e[2] == "api_drive":
                return [("ns", ("api_drive",))]
            if e[2] == "QD":
                return [("ns", ())]
            sym = scope.find(e[2])
            if sym is None:
                return [("builtin", e[2])]
            return self.sym(sym, depth)
        if kind == "index":
            key = self.key(e[3], scope)
            out = []
            base, keys = e, []
            while base[0] == "index":
                keys.append(self.key(base[3], scope))
                base = base[2]
            if base[0] == "name" and base[2] != "QD":
                sym = scope.find(base[2])
                if sym is not None and sym.fields:
                    keys.reverse()
                    for value, at in sym.given(tuple(keys)):
                        out += self.value(value, at, depth + 1) if depth < 12 else []
            for atom in self.value(e[2], scope, depth + 1) if depth < 12 else []:
                out += self.field(atom, key, depth + 1)
            return out[:LIMIT]
        if kind == "bin":
            if e[2] == "..":
                return self.join(self.value(e[3], scope, depth + 1), self.value(e[4], scope, depth + 1),
                                 (scope.unit, e[1]))
            if e[2] == "or":
                return self.value(e[3], scope, depth + 1) + self.value(e[4], scope, depth + 1)
            if e[2] == "and":
                return self.value(e[4], scope, depth + 1)
            return [None]
        if kind == "call":
            return self.result(e, scope, depth + 1)
        if kind == "method" and e[3] == "format":
            return self.format(self.value(e[2], scope, depth + 1), e[4], scope, (scope.unit, e[1]), depth)
        if kind in ("nil", "false"):
            return []
        return [None]

    def sym(self, sym, depth):
        if sym.memo is not None:
            return sym.memo
        if sym.busy or depth > 24:
            self.cut = True
            return []
        sym.busy = True
        out = list(sym.atoms)
        for e, scope, how in sym.exprs:
            if how is None:
                out += self.value(e, scope, depth + 1)
                continue
            for atom in self.value(e, scope, depth + 1):
                if how == "key":
                    out += self.keys(atom)
                else:
                    out += self.field(atom, None, depth + 1)
            if how == "value":
                out += self.loose(e, scope, depth + 1)
        sym.busy = False
        out = list(dict.fromkeys(out))[:LIMIT]
        if not self.cut or depth == 0:
            sym.memo = out
        return out

    def loose(self, e, scope, depth):
        """The elements a table was given one at a time (X[#X + 1] = v)."""
        out = []
        if e[0] == "name":
            sym = scope.find(e[2])
            if sym is not None:
                for path, given in sym.fields.items():
                    if len(path) == 1:
                        for value, at in given:
                            out += self.value(value, at, depth)
        return out

    @staticmethod
    def keys(atom):
        if atom is None:
            return [None]
        if atom[0] == "param":
            return [("param", atom[1], atom[2], atom[3] + ("<key>",))]
        if atom[0] == "table":
            return [("text", (k[2],), (atom[1].scope.unit, k[1])) for k, _ in atom[1].items if k is not None and k[0] == "str"]
        return []

    def field(self, atom, key, depth):
        if atom is None:
            return [None]
        if atom[0] == "param":
            return [("param", atom[1], atom[2], atom[3] + (key,))] if len(atom[3]) < 5 else [None]
        if atom[0] == "range":
            return [None]
        if atom[0] == "ns":
            path = atom[1] + (key,)
            if key is None or isinstance(key, From):
                return [None]
            out = [("ns", path)]
            sym = self.root.get(path)
            if sym is not None:
                out += self.sym(sym, depth)
            return out
        if atom[0] == "table":
            out, at = [], 0
            for k, value in atom[1].items:
                if k is None:
                    at += 1
                    name = at
                else:
                    name = self.key(k, None)
                if meets(name, key):
                    out += self.value(value, atom[1].scope, depth + 1) if depth < 12 else []
            return out
        return [None]

    def join(self, left, right, line):
        out = []
        if len(left) > 1 and len(right) > 1:
            line += (object(),)      # which of these joins the loop makes is not read
        for a in left or [None]:
            for b in right or [None]:
                where = line
                for side in (a, b):
                    if len(where) < 3 and side is not None and side[0] == "text" and len(side[2]) > 2:
                        where = line + side[2][2:]
                out.append(("text", self.parts(a) + self.parts(b), where))
                if len(out) >= 400:
                    return out
        return out

    @staticmethod
    def parts(atom):
        if atom is None:
            return (None,)
        if atom[0] == "text":
            return atom[1]
        if atom[0] == "param":
            return (atom,)
        return (None,)

    def format(self, formats, args, scope, line, depth):
        out = []
        for atom in formats:
            if atom is None or atom[0] != "text" or len(atom[1]) != 1 or atom[1][0] is None:
                out.append(None)
                continue
            pieces = re.split(r"%[-+ #0]*\d*(?:\.\d+)?([a-zA-Z%])", atom[1][0])
            parts, at = [pieces[0]], 0
            for i in range(1, len(pieces), 2):
                if pieces[i] == "%":
                    parts.append("%")
                else:
                    got = self.value(args[at], scope, depth + 1) if at < len(args) and depth < 10 else []
                    at += 1
                    parts += self.parts(got[0]) if len(got) == 1 else (None,)
                parts.append(pieces[i + 1])
            out.append(("text", tuple(parts), line))
        return out

    def result(self, e, scope, depth):
        out = []
        for callee in self.value(e[2], scope, depth):
            if callee is None:
                out.append(None)
            elif callee[0] == "builtin":
                if callee[1] in ("tostring", "assert") and e[3]:
                    out += self.value(e[3][0], scope, depth)
                else:
                    out.append(None)
            elif callee[0] == "func":
                func = callee[1]
                if depth > 8:
                    out.append(None)
                    continue
                for value, at in getattr(func, "returns", []):
                    for atom in self.value(value, at, depth + 1):
                        out += self.substitute(atom, func, e, scope, depth + 1)
            elif callee[0] == "ns":
                if e[2][0] == "index":
                    out.append(None)
            else:
                out.append(None)
        base = e[2]
        if base[0] == "index" and self.key(base[3], scope) == "format" and base[2][0] == "name" and base[2][2] == "string" \
                and e[3]:
            return self.format(self.value(e[3][0], scope, depth), e[3][1:], scope, (scope.unit, e[1]), depth)
        # The suite's `verb("sail", "helm")`: the driver's function by name.
        if base[0] == "name" and base[2] == "verb":
            names = [self.key(a, scope) for a in e[3]]
            if names and None not in names:
                return self.field(("ns", tuple(names[:-1])), names[-1], depth)
        return out[:LIMIT]

    def substitute(self, atom, func, call, scope, depth):
        """A returned atom in the caller's terms."""
        if atom is None:
            return [None]
        if atom[0] == "param" and atom[1] is func:
            return self.argument(call[3], atom[2], atom[3], scope, depth)
        if atom[0] == "text" and any(isinstance(p, tuple) for p in atom[1]):
            parts = ()
            for p in atom[1]:
                if isinstance(p, tuple) and p[1] is func:
                    got = self.argument(call[3], p[2], p[3], scope, depth)
                    parts += self.parts(got[0]) if len(got) == 1 else (None,)
                else:
                    parts += (p,)
            return [("text", parts, atom[2])]
        return [atom]

    def argument(self, args, index, path, scope, depth=0):
        if index >= len(args):
            return []
        atoms = self.value(args[index], scope, depth)
        first = True
        for key in path:
            nxt = []
            for atom in atoms:
                nxt += self.keys(atom) if key == "<key>" else self.field(atom, key, depth + 1)
            if first and key is None:
                nxt += self.loose(args[index], scope, depth + 1)
            first = False
            atoms = nxt
        return atoms

    # ---- what a call needs

    def run(self):
        targets = []
        for e, scope, unit in self.calls:
            args = e[3]
            for callee in self.value(e[2], scope):
                if callee is None:
                    continue
                if callee[0] == "ns" and callee[1][-1:] == ("exec",) and len(callee[1]) == 1 and len(args) >= 2:
                    for verb in self.value(args[1], scope):
                        if verb is not None and verb[0] == "func":
                            targets.append((verb[1], args[2:], scope, unit))
                elif callee == ("builtin", "pcall") and args:
                    for verb in self.value(args[0], scope):
                        if verb is not None and verb[0] == "func":
                            targets.append((verb[1], args[1:], scope, unit))
                elif callee[0] == "func":
                    targets.append((callee[1], args, scope, unit))
                elif callee[0] == "ns" and callee[1][:1] == ("api_drive",) and len(callee[1]) == 2:
                    self.lookup(callee[1][1], args, scope, unit)
        for e, scope, unit in self.texts:
            self.string(e, scope, unit)
        for func, args, scope, unit in targets:
            func.callers.append((args, scope, unit))
        # Wants travel from a lookup up through the callers until nothing new.
        work = [f for f in self.funcs.values() if f.wants]
        sent = set()
        while work:
            func = work.pop()
            for args, scope, unit in func.callers:
                for (index, path), kinds in list(func.wants.items()):
                    mark = (id(args), id(func), index, path, frozenset(kinds))
                    if mark in sent:
                        continue
                    sent.add(mark)
                    named = set()
                    for kind in kinds:
                        if isinstance(kind, tuple):
                            for atom in self.argument(args, kind[1], kind[2], scope):
                                if atom is not None and atom[0] == "text" and len(atom[1]) == 1 and atom[1][0]:
                                    named.add(atom[1][0])
                                elif atom is not None and atom[0] == "param":
                                    named.add(("kindof", atom[2], atom[3]))
                        else:
                            named.add(kind)
                    if named:
                        self.pending(self.argument(args, index, path, scope), named, unit, args, index, work)
        self.settle()

    def lookup(self, name, args, scope, unit):
        spec = LOOKUPS.get(name)
        if spec is None or (args and unit.exempt.get(args[0][1], 0) is None):
            return
        for index, kinds in spec.items():
            if kinds == "kind":
                kinds = set()
                for atom in self.value(args[0], scope) if args else []:
                    if atom is not None and atom[0] == "text" and len(atom[1]) == 1 and atom[1][0]:
                        kinds.add(atom[1][0])
                    elif atom is not None and atom[0] == "param":
                        kinds.add(("kindof", atom[2], atom[3]))
            if index < len(args) and kinds:
                self.pending(self.value(args[index], scope), set(kinds), unit, args, index, None)

    def pending(self, atoms, kinds, unit, args, index, work):
        """Atoms wanted as `kinds`: a parameter passes the want on, a text is held to it."""
        line = args[index][1] if index < len(args) else 0
        for atom in atoms:
            if atom is None:
                self.unread.add((unit.path, line))
            elif atom[0] == "param":
                have = atom[1].wants.setdefault((atom[2], atom[3]), set())
                if not kinds <= have:
                    have |= kinds
                    if work is not None:
                        work.append(atom[1])
            elif atom[0] == "text":
                plain = {k for k in kinds if isinstance(k, str)}
                if LINE in plain:
                    self.cheat(atom[1], atom[2][1], atom[2][0], atom[2][2:])
                    if work is not None:
                        work += [p[1] for p in atom[1] if isinstance(p, tuple)]
                elif plain:
                    self.wanted.setdefault((atom[2][0], atom[2][1], atom[1], atom[2][2:]), set()).update(plain)

    def families(self):
        """The supply families t.player.drink takes in an obj's place (combat.lua)."""
        sym = self.root.get(("SUPPLY_FAMILIES",))
        return {k[1][0] for atom in (self.sym(sym, 0) if sym else []) for k in self.keys(atom) if k}

    def settle(self):
        self.other = NOT_NAMES | self.families()
        for (unit, line, parts, group), kinds in self.wanted.items():
            self.judge(unit, line, parts, sorted(k for k in kinds if k in self.content.names), group)
        for group, missed in self.groups.items():
            if group not in self.met:
                self.report(*missed)

    def of(self, unit):
        """The content of the world this file runs on."""
        if unit.world is None:
            return self.content
        if unit.world not in self.worlds:
            self.worlds[unit.world] = Content(self.content.tree, unit.world)
        return self.worlds[unit.world]

    @staticmethod
    def exempt(unit, line, name):
        return line in unit.exempt and (unit.exempt[line] is None or unit.exempt[line].search(name) is not None)

    def judge(self, unit, line, parts, kinds, group=()):
        if not kinds:
            return
        content = self.of(unit)
        if len(parts) == 1:
            name = parts[0]
            if not name or name in self.other:
                return
            self.checked.add((unit.path, line, name))
            if content.has(kinds, name):
                self.met.update(group)
            elif group:
                self.groups.setdefault(group[0], (unit, line, name, kinds))
            else:
                self.report(unit, line, name, kinds)
            return
        if not any(isinstance(p, str) and p for p in parts):
            self.unread.add((unit.path, line))
            return
        pattern = re.compile("".join(re.escape(p) if isinstance(p, str) else r".*" for p in parts) + r"\Z")
        shown = "".join(p if isinstance(p, str) else "<?>" for p in parts)
        self.checked.add((unit.path, line, shown))
        if content.fits(kinds, pattern):
            self.met.update(group)
        elif group:
            self.groups.setdefault(group[0], (unit, line, shown, kinds))
        else:
            self.report(unit, line, shown, kinds)

    def report(self, unit, line, name, kinds, why=None):
        if self.exempt(unit, line, name):
            return
        text = why or "no %s named '%s'" % (" or ".join(kinds), name)
        near = self.of(unit).near(kinds, name) if why is None else []
        self.found[(unit.path, line, name)] = text + (" (near: %s)" % ", ".join(near) if near else "")

    # ---- strings read where they stand

    def string(self, e, scope, unit):
        if e[0] == "str":
            text, line = e[2], e[1]
            if WHOLE_CHEAT.match(text):
                self.cheat((text,), line, unit)
            elif SPELLED.match(text):
                self.judge(unit, line, (text,), [text.split("_", 1)[0]])
            elif RETIRED.search(text):
                self.retired(text, line, unit)
            elif "%" in text and re.match(r"(varp|varbit|varc)_[a-z0-9_%]+\Z", text):
                pieces = tuple(x for p in re.split(r"%[^a-zA-Z]*[a-zA-Z]", text) for x in (p, None))[:-1]
                self.judge(unit, line, pieces, [text.split("_", 1)[0]])
            elif RETIRED_FORMAT.search(text):
                self.retired(text, line, unit)
            return
        first = e
        while first[0] == "bin" and first[2] == "..":
            first = first[3]
        if first[0] == "str" and first[2].startswith("::"):
            return      # held where it is run: a cheat line and prose about one read alike here
        # Each literal of a join: a whole name beside prose, or the head of one.
        stack = [e]
        while stack:
            part = stack.pop()
            if part[0] == "bin" and part[2] == "..":
                stack += part[3:]
            elif part[0] == "str":
                if RETIRED.search(part[2]):
                    self.retired(part[2], part[1], unit)
                elif SPELLED.match(part[2]):
                    kind = part[2].split("_", 1)[0]
                    if not self.of(unit).has((kind,), part[2]):
                        self.judge(unit, part[1], (part[2], None), [kind])
                    else:
                        self.checked.add((unit.path, part[1], part[2]))

    def retired(self, text, line, unit):
        for name in RETIRED.findall(text) or [text]:
            kinds = ["varbit"] if name.startswith("varb") else [name[:4]]
            near = self.of(unit).near(kinds, name)
            self.report(unit, line, name, kinds, "'%s' is a retired spelling (a name carries no id)%s" % (
                name, " (near: %s)" % ", ".join(near) if near else ""))

    def cheat(self, parts, line, unit, group=()):
        """One `::` line, its holes kept as holes: each argument is a tuple of parts."""
        content = self.of(unit)
        words, word = [], []
        for part in parts:
            if not isinstance(part, str):
                word.append(part)
                continue
            for i, piece in enumerate(re.split(r"\s+", part)):
                if i:
                    words.append(tuple(word))
                    word = []
                if piece:
                    word.append(piece)
        words.append(tuple(word))
        words = [w for w in words if w]
        head = words[0]
        if len(head) != 1 or not isinstance(head[0], str):
            self.unread.add((unit.path, line))
            return
        if not head[0].startswith("::"):
            head = ("::" + head[0],)
        name = head[0][2:].lstrip("~")
        if name in ENGINE_ARGS:
            kinds = ENGINE_ARGS[name]
        elif name in content.procs:
            kinds = tuple((k,) if k else None for k in content.procs[name])
        elif name in content.engine:
            kinds = ()
        else:
            self.report(unit, line, "::" + name, (), "no cheat '::%s': not the engine's, and no [debugproc] of the world"
                        % name)
            return
        self.checked.add((unit.path, line, "::" + name))
        plain = [w[0] if len(w) == 1 and isinstance(w[0], str) else None for w in words[1:]]
        if name == "setvar" and plain and plain[0] in content.carriers:
            self.report(unit, line, plain[0], (), "%s carries varbits: ::setvar refuses it; name the varbit" % plain[0])
        if name == "setlevel" and len(plain) > 1 and (plain[1] or "").lstrip("-").isdigit() and \
                not 1 <= int(plain[1]) <= 99:
            self.report(unit, line, plain[1], (), "::setlevel refuses level %s (1..99)" % plain[1])
        for want, arg in zip(kinds, words[1:]):
            if want is None:
                continue
            if want == "value":
                if len(arg) == 1 and isinstance(arg[0], str) and arg[0].startswith("^"):
                    self.checked.add((unit.path, line, arg[0]))
                    if arg[0][1:] not in content.constants:
                        self.report(unit, line, arg[0], (), "no .constant declares %s" % arg[0])
                continue
            if len(arg) == 1 and isinstance(arg[0], tuple):
                _, func, index, path = arg[0]
                func.wants.setdefault((index, path), set()).update(want)
            elif arg == (None,):
                self.unread.add((unit.path, line))
            elif len(arg) == 1 and (arg[0].lstrip("-").isdigit() or arg[0] in WORDS.get(name, ())):
                continue
            elif len(arg) == 1 and name in ENGINE_ARGS and want[0] in content.spoken and \
                    arg[0].lower() in content.spoken[want[0]]:
                self.checked.add((unit.path, line, arg[0]))
            else:
                self.judge(unit, line, arg, list(want), group)


RETIRED_FORMAT = re.compile(r"\b(?:varp|varb|varbit|varc)%d_")


def driver_files():
    listed = re.findall(r'"plugins/(quest_driver/\w+\.lua)"', open(DRIVER_PARTS, encoding="utf-8").read())
    parts = [os.path.join(os.path.dirname(DRIVER_DIR), rel) for rel in listed]
    rest = sorted(set(glob.glob(os.path.join(DRIVER_DIR, "*.lua"))) - set(parts))
    return parts + rest


def test_files():
    return sorted(glob.glob(os.path.join(REPO, "test", "**", "*.lua"), recursive=True))


def check(tree, only=None):
    content = Content(tree)
    reader = Reader(content)
    for path in driver_files():
        reader.load(path, reader.driver_scope)
    for path in test_files():
        reader.load(path)
    reader.run()
    found = reader.found
    if only:
        found = {k: v for k, v in found.items() if any(o in k[0] for o in only)}
    return reader, found


def main():
    sys.setrecursionlimit(20000)
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("files", nargs="*", help="report only on paths holding one of these")
    parser.add_argument("--content", default=world_files.CONTENT, help="the content tree")
    parser.add_argument("--unread", action="store_true", help="list the arguments this could not read")
    args = parser.parse_args()
    reader, found = check(args.content, args.files)
    for (path, line, _), text in sorted(found.items()):
        print("%s:%d: %s" % (path, line, text))
    if args.unread:
        for path, line in sorted(reader.unread):
            print("unread %s:%d" % (path, line))
    print("check-test-names: %d finding(s); %d name(s) held to %s, %d argument(s) computed at run time"
          % (len(found), len(reader.checked), reader.content.world, len(reader.unread)))
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
