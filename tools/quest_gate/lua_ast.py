#!/usr/bin/env python3
"""A Lua 5.4 reader for the static checks: source text to a small tree.

Only what a reader of names needs: every expression and statement, each with
its line; no code is run. Nodes are tuples whose first item is the kind and
second the line:

  expressions  ("str", line, text) ("num", line) ("nil"|"true"|"false"|"dots", line)
               ("name", line, name) ("index", line, base, key)
               ("call", line, callee, [args]) ("method", line, base, name, [args])
               ("func", line, [params], block) ("table", line, [(key|None, value)])
               ("bin", line, op, a, b) ("un", line, op, a)
  statements   ("local", line, [names], [exprs]) ("assign", line, [targets], [exprs])
               ("expr", line, call) ("return", line, [exprs])
               ("fornum", line, name, [exprs], block) ("forin", line, [names], [exprs], block)
               ("localfunc", line, name, func) ("block", line, [stmts])
               ("cond", line, [exprs], [blocks])     -- if / while / repeat / do

A number's value is kept only when it is a whole one: ("num", line, 3).
"""

import re

TOKEN = re.compile(r"""
    (?P<ws>[ \t\r]+)
  | (?P<nl>\n)
  | (?P<longcomment>--\[(?P<ceq>=*)\[.*?\](?P=ceq)\])
  | (?P<comment>--[^\n]*)
  | (?P<longstr>\[(?P<seq>=*)\[.*?\](?P=seq)\])
  | (?P<str>"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')
  | (?P<num>0[xX][0-9a-fA-F.]+(?:[pP][+-]?\d+)?|\d+\.?\d*(?:[eE][+-]?\d+)?|\.\d+(?:[eE][+-]?\d+)?)
  | (?P<name>[A-Za-z_]\w*)
  | (?P<op>\.\.\.|\.\.|==|~=|<=|>=|<<|>>|//|::|[-+*/%^\#&~|<>=(){}\[\];:,.])
""", re.X | re.S)

KEYWORDS = frozenset("""and break do else elseif end false for function goto if in local nil not or
repeat return then true until while""".split())

ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "a": "\a", "b": "\b", "f": "\f", "v": "\v",
           "\\": "\\", '"': '"', "'": "'", "\n": "\n"}


def unescape(body):
    if "\\" not in body:
        return body

    def one(m):
        text = m.group(1)
        if text[0] == "x":
            return chr(int(text[1:], 16))
        if text[0].isdigit():
            return chr(int(text))
        if text[0] == "u":
            return chr(int(text[2:-1], 16))
        if text[0] == "z":
            return ""
        return ESCAPES.get(text, text)
    return re.sub(r"\\(x[0-9a-fA-F]{2}|\d{1,3}|u\{[0-9a-fA-F]+\}|z\s*|.|\n)", one, body, flags=re.S)


class LuaError(Exception):
    pass


def tokenize(text, path):
    """([(kind, value, line)], {line: comment text})"""
    tokens = []
    comments = {}
    line = 1
    at = 0
    if text.startswith("#"):
        at = text.index("\n")
    size = len(text)
    match = TOKEN.match
    while at < size:
        m = match(text, at)
        if m is None:
            raise LuaError("%s:%d: cannot read %r" % (path, line, text[at:at + 20]))
        kind = m.lastgroup
        value = m.group()
        if kind == "nl":
            line += 1
        elif kind == "name":
            tokens.append(("kw" if value in KEYWORDS else "name", value, line))
        elif kind == "op":
            tokens.append(("op", value, line))
        elif kind == "str":
            tokens.append(("str", unescape(value[1:-1]), line))
            line += value.count("\n")
        elif kind == "num":
            tokens.append(("num", value, line))
        elif kind == "comment":
            comments[line] = value
        elif kind in ("longstr", "seq"):
            inner = value[value.index("[", 1) + 1:value.rindex("]", 0, -1)]
            tokens.append(("str", inner[1:] if inner.startswith("\n") else inner, line))
            line += value.count("\n")
        elif kind in ("longcomment", "ceq"):
            line += value.count("\n")
        at = m.end()
    tokens.append(("eof", "", line))
    return tokens, comments


BINARY = {"or": (1, 1), "and": (2, 2), "<": (3, 3), ">": (3, 3), "<=": (3, 3), ">=": (3, 3),
          "~=": (3, 3), "==": (3, 3), "|": (4, 4), "~": (5, 5), "&": (6, 6), "<<": (7, 7), ">>": (7, 7),
          "..": (9, 8), "+": (10, 10), "-": (10, 10), "*": (11, 11), "/": (11, 11), "//": (11, 11),
          "%": (11, 11), "^": (14, 13)}
UNARY = 12


class Parser:
    def __init__(self, tokens, path):
        self.t = tokens
        self.i = 0
        self.path = path

    def fail(self, want):
        kind, value, line = self.t[self.i]
        raise LuaError("%s:%d: wanted %s, read %r" % (self.path, line, want, value or kind))

    def at(self, value):
        tok = self.t[self.i]
        return tok[1] == value and tok[0] in ("op", "kw")

    def take(self, value):
        if self.at(value):
            self.i += 1
            return True
        return False

    def need(self, value):
        if not self.take(value):
            self.fail(repr(value))

    def name(self):
        kind, value, _ = self.t[self.i]
        if kind != "name":
            self.fail("a name")
        self.i += 1
        return value

    def block(self, *ends):
        out = []
        line = self.t[self.i][2]
        while True:
            kind, value, at = self.t[self.i]
            if kind == "eof" or (kind == "kw" and value in ends):
                return ("block", line, out)
            if self.take(";"):
                continue
            if kind == "kw" and value == "return":
                self.i += 1
                exprs = []
                if not (self.t[self.i][0] == "eof" or self.at(";") or
                        (self.t[self.i][0] == "kw" and self.t[self.i][1] in ("end", "else", "elseif", "until"))):
                    exprs = self.exprs()
                self.take(";")
                out.append(("return", at, exprs))
                continue
            out.append(self.statement())

    def statement(self):
        kind, value, line = self.t[self.i]
        if kind == "kw":
            if value == "local":
                self.i += 1
                if self.take("function"):
                    name = self.name()
                    return ("localfunc", line, name, self.body(line, False))
                names = [self.attrib()]
                while self.take(","):
                    names.append(self.attrib())
                return ("local", line, names, self.exprs() if self.take("=") else [])
            if value == "function":
                self.i += 1
                target = ("name", line, self.name())
                method = False
                while self.at(".") or self.at(":"):
                    method = self.at(":")
                    self.i += 1
                    target = ("index", line, target, ("str", line, self.name()))
                    if method:
                        break
                return ("assign", line, [target], [self.body(line, method)])
            if value == "if":
                self.i += 1
                tests, blocks = [self.expr()], []
                self.need("then")
                blocks.append(self.block("elseif", "else", "end"))
                while True:
                    if self.take("elseif"):
                        tests.append(self.expr())
                        self.need("then")
                        blocks.append(self.block("elseif", "else", "end"))
                    elif self.take("else"):
                        blocks.append(self.block("end"))
                        self.need("end")
                        break
                    else:
                        self.need("end")
                        break
                return ("cond", line, tests, blocks)
            if value == "while":
                self.i += 1
                test = self.expr()
                self.need("do")
                body = self.block("end")
                self.need("end")
                return ("cond", line, [test], [body])
            if value == "repeat":
                self.i += 1
                body = self.block("until")
                self.need("until")
                body[2].append(("cond", line, [self.expr()], []))
                return ("cond", line, [], [body])
            if value == "do":
                self.i += 1
                body = self.block("end")
                self.need("end")
                return ("cond", line, [], [body])
            if value == "for":
                self.i += 1
                names = [self.name()]
                if self.take("="):
                    exprs = self.exprs()
                    self.need("do")
                    body = self.block("end")
                    self.need("end")
                    return ("fornum", line, names[0], exprs, body)
                while self.take(","):
                    names.append(self.name())
                self.need("in")
                exprs = self.exprs()
                self.need("do")
                body = self.block("end")
                self.need("end")
                return ("forin", line, names, exprs, body)
            if value == "break":
                self.i += 1
                return ("cond", line, [], [])
            if value == "goto":
                self.i += 1
                self.name()
                return ("cond", line, [], [])
        if self.take("::"):
            self.name()
            self.need("::")
            return ("cond", line, [], [])
        first = self.suffixed()
        if self.at("=") or self.at(","):
            targets = [first]
            while self.take(","):
                targets.append(self.suffixed())
            self.need("=")
            return ("assign", line, targets, self.exprs())
        if first[0] not in ("call", "method"):
            self.fail("a statement")
        return ("expr", line, first)

    def attrib(self):
        name = self.name()
        if self.take("<"):
            self.name()
            self.need(">")
        return name

    def exprs(self):
        out = [self.expr()]
        while self.take(","):
            out.append(self.expr())
        return out

    def body(self, line, method):
        self.need("(")
        params = ["self"] if method else []
        if not self.take(")"):
            while True:
                if self.take("..."):
                    params.append("...")
                else:
                    params.append(self.name())
                if not self.take(","):
                    break
            self.need(")")
        block = self.block("end")
        self.need("end")
        return ("func", line, params, block)

    def expr(self, limit=0):
        kind, value, line = self.t[self.i]
        if value in ("not", "-", "#", "~") and kind in ("op", "kw"):
            self.i += 1
            left = ("un", line, value, self.expr(UNARY))
        else:
            left = self.simple()
        while True:
            kind, value, line = self.t[self.i]
            power = BINARY.get(value) if kind in ("op", "kw") else None
            if power is None or power[0] <= limit:
                return left
            self.i += 1
            left = ("bin", line, value, left, self.expr(power[1]))

    def simple(self):
        kind, value, line = self.t[self.i]
        if kind == "num":
            self.i += 1
            return ("num", line, int(value)) if value.isdigit() else ("num", line, None)
        if kind == "str":
            return self.string()
        if kind == "kw" and value in ("nil", "true", "false"):
            self.i += 1
            return (value, line)
        if self.take("..."):
            return ("dots", line)
        if self.at("{"):
            return self.table()
        if self.take("function"):
            return self.body(line, False)
        return self.suffixed()

    def string(self):
        _, value, line = self.t[self.i]
        self.i += 1
        return ("str", line, value)

    def table(self):
        line = self.t[self.i][2]
        self.need("{")
        items = []
        while not self.take("}"):
            if self.at("["):
                self.i += 1
                key = self.expr()
                self.need("]")
                self.need("=")
                items.append((key, self.expr()))
            elif self.t[self.i][0] == "name" and self.t[self.i + 1][:2] == ("op", "="):
                key = ("str", self.t[self.i][2], self.name())
                self.need("=")
                items.append((key, self.expr()))
            else:
                items.append((None, self.expr()))
            if not (self.take(",") or self.take(";")):
                self.need("}")
                break
        return ("table", line, items)

    def suffixed(self):
        kind, value, line = self.t[self.i]
        if self.take("("):
            base = self.expr()
            self.need(")")
        else:
            base = ("name", line, self.name())
        while True:
            kind, value, line = self.t[self.i]
            if kind == "str":
                base = ("call", line, base, [self.string()])
            elif kind != "op":
                return base
            elif value == ".":
                self.i += 1
                base = ("index", line, base, ("str", line, self.name()))
            elif value == "[":
                self.i += 1
                key = self.expr()
                self.need("]")
                base = ("index", line, base, key)
            elif value == "{":
                base = ("call", line, base, [self.table()])
            elif value == "(":
                self.i += 1
                args = [] if self.at(")") else self.exprs()
                self.need(")")
                base = ("call", line, base, args)
            elif value == ":":
                self.i += 1
                name = self.name()
                if self.t[self.i][0] == "str":
                    args = [self.string()]
                elif self.at("{"):
                    args = [self.table()]
                else:
                    self.need("(")
                    args = [] if self.at(")") else self.exprs()
                    self.need(")")
                base = ("method", line, base, name, args)
            else:
                return base


def parse(text, path="<text>"):
    """(block, {line: comment}) of one Lua chunk; LuaError names the line it cannot read."""
    tokens, comments = tokenize(text, path)
    parser = Parser(tokens, path)
    tree = parser.block()
    if parser.t[parser.i][0] != "eof":
        parser.fail("the end of the file")
    return tree, comments
