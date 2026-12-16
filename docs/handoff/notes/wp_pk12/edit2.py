import io
p = "C:/Users/mrobe/Documents/git_repos/occ-maped-pk12/tools/scripts_move.py"
s = io.open(p, encoding="utf-8", newline="").read()


def sub(a, b, n=1):
    global s
    assert s.count(a) == n, (s.count(a), a)
    s = s.replace(a, b)


a = s.index("# Records to take out of a file two features share")
b = s.index("# Two record files of one feature and name")
s = s[:a] + '''# Records to take out of a file two features share: (old path, record name, new
# path). The rs2012 port's records are named by number, so these are the ones the
# Tormented Demons alone use, found by following the references: their npcs' and
# scripts' seqs, spotanims, objs and locs, and those records' own (39: 3 npcs,
# 15 seqs, 14 objs, 7 spotanims). One both bosses use, or neither, stays.
TD = "scripts/bosses/boss_tormented_demons/torirs_extras/rs2012_tormented_demons."
SPLITS = [
    ("scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.npc", r"rs2012_tormented_demon_(magic|melee|ranged)$", TD + "npc"),
    ("scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.spotanim", r"rs2012_td_", TD + "spotanim"),
    ("scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.seq", r"rs2012_seq_(660|1091[7-9]|1092[0-35-9]|1096[15])$", TD + "seq"),
    ("scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012.obj",
     r"rs2012_obj_(6746|12158|12159|12160|12163|12176|1447[2-7]|2026[89])$", TD + "obj"),
]
''' + s[b:]
sub('''    kept, taken, lead = [], [], []
    into = kept
    for line in text.split("\\n"):
        m = re.match(r"^\\[([^\\]]+)\\]", line)
        if m:
            into''', '''    kept, taken, lead = [], [], []
    into = None
    for line in text.split("\\n"):
        m = re.match(r"^\\[([^\\]]+)\\]", line)
        if m:
            if into is None:        # what stands before the first record is the file's
                kept, lead = lead, []
            into''')
sub('''        elif line.startswith("//"):
            lead.append(line)      # a comment run goes with what follows it
        else:
            into += lead + [line]
            lead = []
    into += lead''', '''        elif line.startswith("//") or into is None:
            lead.append(line)      # a comment run goes with what follows it
        else:
            into += lead + [line]
            lead = []
    into += lead''')
io.open(p, "w", encoding="utf-8", newline="").write(s)

p = "C:/Users/mrobe/Documents/git_repos/occ-maped-pk12/tools/test_scripts_move.py"
s = io.open(p, encoding="utf-8", newline="").read()
sub('''import content_layout as layout  # noqa: E402
''', '''import content_layout as layout  # noqa: E402
import scripts_move  # noqa: E402
''')
sub('''
        # two files for one path, a file''', '''        kept, taken = scripts_move.split_records("// the port\\n[a]\\nx=1\\n\\n// of b\\n[b]\\nx=2\\n\\n[c]\\nx=3\\n", r"[ab]$")
        check(kept == "// the port\\n[c]\\nx=3\\n" and taken == "[a]\\nx=1\\n\\n// of b\\n[b]\\nx=2\\n",
              "a split keeps the file's header, and a record's comment with the record: %r %r" % (kept, taken))

        # records of one feature in two files of one name: one file, one list line; the same record in both: refused
        shutil.rmtree(c)
        shutil.rmtree(r)
        fixture(c, r)
        os.makedirs(os.path.join(c, "pack/torirs_extras"))
        X = "scripts/skill_prayer/torirs_extras/curses/curses.varp"
        write(c, X, "// server's\\n[drain]\\nscope=temp\\n")
        write(c, "scripts/skill_prayer/torirs_extras/curses/curses.varp", "// client's\\n[mask]\\nclientcode=default\\n")
        write(c, "pack/torirs_extras/varp.packsources", "// sorted.\\nconfigs/torirs_extras/curses.varp\\n" + X + "\\n")
        check(tool("plan", "--content", c, "--out", p)[0] == 0 and tool("apply", "--content", c, "--plan", p)[0] == 0,
              "two files of distinct records join")
        check(read(c, "scripts/skill_prayer/torirs_extras/curses/curses.varp") ==
              "// server's\\n[drain]\\nscope=temp\\n\\n// client's\\n[mask]\\nclientcode=default\\n", "the joined file")
        check(read(c, "pack/torirs_extras/varp.packsources") ==
              "// sorted.\\nscripts/skill_prayer/torirs_extras/curses/curses.varp\\n", "its one list line")
        shutil.rmtree(c)
        fixture(c, r)
        os.makedirs(os.path.join(c, "pack/torirs_extras"))
        write(c, X, "[mask]\\nscope=temp\\n")
        write(c, "scripts/skill_prayer/torirs_extras/curses/curses.varp", "[mask]\\nclientcode=default\\n")
        rc, out = tool("plan", "--content", c, "--out", p)
        check(rc == 1 and "both state mask" in out, "a record in both files stops the plan")

        # two files for one path, a file''')
sub('''        shutil.rmtree(c)
        shutil.rmtree(r)
        fixture(c, r)
        write(c, S + "player/scripts/login.rs2"''', '''        shutil.rmtree(c)
        fixture(c, r)
        write(c, S + "player/scripts/login.rs2"''')
io.open(p, "w", encoding="utf-8", newline="").write(s)
