import io, sys
p = "C:/Users/mrobe/Documents/git_repos/occ-maped-pk12/tools/scripts_move.py"
s = io.open(p, encoding="utf-8", newline="").read()


def sub(a, b, n=1):
    global s
    assert s.count(a) == n, (s.count(a), a)
    s = s.replace(a, b)


sub('''TEXT = {"rs2",''', '''# Two record files of one feature and name, no record in both: the second joins
# the first (old path -> the old path of the file it joins). Any other two
# files for one path are a problem the plan stops on.
JOINS = {
    "scripts/skill_prayer/torirs_extras/curses/curses.varp": "scripts/skill_prayer/torirs_extras/curses/curses.varp",
    "scripts/skill_summoning/torirs_extras/summoning.varp": "scripts/skill_summoning/torirs_extras/summoning.varp",
}

TEXT = {"rs2",''')

sub('''fails, listing them, when two files would take one path, when a file has no
feature, or when a list names a file that is not there.''', '''fails, listing them, when two files would take one path (but JOINS: records of
one feature that stood in two files of one name), when a file has no feature, or
when a list names a file that is not there.''')

# prose: per line
sub('''            rest = body[len("server/scripts/"):]
            if not rest:
                return False if code else head + layout.SCRIPTS + "/"
            world, _, after = rest.partition("/")
            if world in self.worlds or PLACEHOLDER.match(world):
                got = self._world_path(world, after)
''', '''            rest = body[len("server/scripts/"):]
            if not rest:
                return False if code else head + layout.SCRIPTS + "/"
            world, _, after = rest.partition("/")
            if world in self.worlds or PLACEHOLDER.match(world):
                if not after and not code:     # "the osrs243 scripts": no one folder holds them
                    return head + "scripts/<feature>/" + rest
                got = self._world_path(world, after)
''')
sub('''        parts = body.split("/")
        if parts[0] == "configs" and len(parts) > 2 and body in self.moved:''', '''        if body == "server/scripts" or body.endswith("/server/scripts"):
            return None if code or OTHER_TREE.search(body) else body[:-len("server/scripts")] + layout.SCRIPTS
        parts = body.split("/")
        if parts[0] == "configs" and len(parts) > 2 and body in self.moved:''')

sub('''        """(new text, [(line, old, new)], [(line, what a person must look at)])."""
        done, hand = [], []''', '''        """(new text, [(line, old, new)], [(line, what a person must look at)]).
        `code`: not a document; a comment line of a program is prose too."""
        done, hand = [], []''')
sub('''            if "/" not in line or len(line) > 20000:
                out.append(line)
                continue

            def sub(m):
                tok = m.group(0)
                got = self.token(tok, line, own, code)
                follow = line[m.end():m.end() + 1]
                if got is False or (got and tok.endswith("/") and "server/scripts/" in tok and follow and follow in "%${"):
                    hand.append((n, line.strip()[:300]))
                    return tok
''', '''            if "/" not in line or len(line) > 20000:
                out.append(line)
                continue
            program = code and not COMMENT_LINE.match(line)

            def sub(m):
                tok = m.group(0)
                got = self.token(tok, line, own, program)
                follow = line[m.end():m.end() + 1]
                if got is False or (got and tok.endswith("/") and "server/scripts/" in tok and follow and follow in "%${"):
                    if program:
                        hand.append((n, line.strip()[:300]))
                    return tok      # prose of a place older than the worlds' folders stays as history
''')
sub('''            if re.search(r"server/scripts(?![\\w/])|[\\"']server[\\"']\\s*[,/]\\s*[\\"']scripts[\\"']", new):
                hand''', '''            if program and re.search(r"server/scripts(?![\\w/])|[\\"']server[\\"']\\s*[,/]\\s*[\\"']scripts[\\"']", new):
                hand''')
sub('''DOTS = re.compile(r"[.]+$")
''', '''DOTS = re.compile(r"[.]+$")
COMMENT_LINE = re.compile(r"^\\s*(//|/\\*|\\*|#|;)")
''')

# joins in make_plan
sub('''    for new, olds in sorted(taken.items()):
        if len(olds) > 1:
            problems''', '''    joins = {}
    for new, olds in sorted(taken.items()):
        into = JOINS.get(olds[0]) or JOINS.get(olds[-1])
        if len(olds) == 2 and into in olds:
            other = olds[0] if olds[1] == into else olds[1]
            both = record_names(read(os.path.join(args.content, into))) & \\
                record_names(read(os.path.join(args.content, other)))
            if both:
                problems.append("%s: %s and %s both state %s" % (new, into, other, ", ".join(sorted(both))))
            joins[other] = into
        elif len(olds) > 1:
            problems''')
sub('''            elif moved.get(s):
                lists.append((f, n, s, moved[s]))''', '''            elif s in joins:
                lists.append((f, n, s, "-"))
            elif moved.get(s):
                lists.append((f, n, s, moved[s]))''')
sub('''    return tree, moved, kinds, splits, lists, refs, hand, left, problems


def plan(args):
    tree, moved, kinds, splits, lists, refs, hand, left, problems = make_plan(args)''', '''    tables = organize_tables(tree, args.repo) if args.repo else []
    return Plan(tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems)


Plan = collections.namedtuple("Plan", "tree moved kinds splits joins lists refs hand left tables problems")


def record_names(text):
    return set(re.findall(r"^\\[([^\\]]+)\\]", text, re.M))


def organize_tables(tree, repo):
    """The organize mapping's homes (tools/organize_data/): each table's
    (folder, `configs/<file>`) columns as (feature, file), [(file, new text,
    lines changed)]. A column that names no file (`stay`, `=unused`, `=type:name`)
    stays."""
    out = []
    top = os.path.join(repo, "tools/organize_data")
    for dp, dn, fn in os.walk(top):
        world = "osrs1" if "/osrs1" in dp.replace(os.sep, "/") else "osrs243"
        for f in sorted(fn):
            if not f.endswith(".tsv") or world not in tree.worlds:
                continue
            path = os.path.join(dp, f)
            lines = read(path).split("\\n")
            head = lines[0].split("\\t")
            pairs = [(head.index(a), head.index(b)) for a, b in (
                ("home_folder", "home_file"), ("new_home_folder", "new_home_file"), ("folder", "file"))
                if a in head and b in head]
            homes = [i for i, h in enumerate(head) if h in ("home", "fallback_home")]
            n = 0
            for k, line in enumerate(lines[1:], 1):
                r = line.split("\\t")
                for a, b in pairs:
                    if len(r) > max(a, b) and r[b].startswith("configs/"):
                        got = layout.split(tree.server_path(world, r[a] + "/" + r[b]), tree.worlds)
                        r[a], r[b] = got[0], got[2]
                        n += 1
                for a in homes:
                    if len(r) > a and "/configs/" in r[a] and not r[a].startswith("server/"):
                        got = layout.split(tree.server_path(world, r[a]), tree.worlds)
                        r[a] = got[0] + "/" + got[2]
                        n += 1
                lines[k] = "\\t".join(r)
            if n:
                out.append((os.path.relpath(path, repo).replace(os.sep, "/"), "\\n".join(lines), n))
    return out


def plan(args):
    tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems = make_plan(args)''')
sub('''    tsv("splits.tsv", ("old", "records", "new"), splits)
''', '''    tsv("splits.tsv", ("old", "records", "new"), splits)
    tsv("joins.tsv", ("old", "joins"), sorted(joins.items()))
    tsv("tables.tsv", ("table", "homes"), [(f, n) for f, text, n in tables])
''')
sub('''"scripts_move plan: %d file(s) move, %d go, %d split, %d list''', '''"scripts_move plan: %d file(s) move (%d join another), %d go, %d split, %d list''')
sub('''"%d to change by hand in %d file(s), %d problem(s)" % (
               sum(1 for n in moved.values() if n), sum(''', '''"%d to change by hand in %d file(s), %d organize table(s) (%d homes), %d problem(s)" % (
               sum(1 for n in moved.values() if n), len(joins), sum(''')
sub('''               len(hand), len({h[:2] for h in hand}), len(problems))]''', '''               len(hand), len({h[:2] for h in hand}), len(tables), sum(t[2] for t in tables), len(problems))]''')
sub('''        elif s:
            entries.append((sub.get(s, s), notes))
            notes = []''', '''        elif sub.get(s) == "-":     # its records joined a file the list names already
            notes = []
        elif s:
            entries.append((sub.get(s, s), notes))
            notes = []''')
sub('''    tree, moved, kinds, splits, lists, refs, hand, left, problems = make_plan(args)
    assert not''', '''    tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems = make_plan(args)
    assert not''')
sub('''    tree, moved, kinds, splits, lists, refs, hand, left, problems = make_plan(args)
    for p''', '''    tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems = make_plan(args)
    for p''')
sub('''    # 2. the files
    for old, new in moved.items():
        s = os.path.join(c, old)''', '''    for f, text, n in tables:
        write(os.path.join(args.repo, f), rw.rewrite("", text, False)[0])
    # 2. the files
    for old, new in sorted(moved.items(), key=lambda m: m[0] in joins):
        s = os.path.join(c, old)''')
sub('''        os.makedirs(os.path.dirname(d), exist_ok=True)
        assert not''', '''        os.makedirs(os.path.dirname(d), exist_ok=True)
        if old in joins:
            write(d, read(d).rstrip("\\n") + "\\n\\n" + read(s).strip("\\n") + "\\n")
            os.remove(s)
            continue
        assert not''')
sub('''    return 1 if moved or refs or problems else 0''', '''    return 1 if moved or refs or problems or tables else 0''')
io.open(p, "w", encoding="utf-8", newline="").write(s)
