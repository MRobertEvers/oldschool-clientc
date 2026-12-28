#!/usr/bin/env python3
"""check-torimem-links: every rule that links code reaching ToriMem links the core.

A file reaches ToriMem directly (ToriMem_*) or through the task machinery's
static inlines in asyncio.h / task_runner.h (task_free ends the task's group).
Test rules spell their sources out, so a rule that compiles such a file without
$(TORIMEM_SRCS) fails to link, but only when someone next builds that test.
This dry-runs every make target and names those rules. Run from src/.

    check_links.py [<object base>] [<target> ...]      no target: every one

One make answers for many targets, so the makefile is read a few times and not
once a target. `make -k` goes on past a target it has no rule for; one that
stops the makefile itself ($(error): an argument or a cache it needs) ends the
run, and that group is asked again in halves. A miss names the program that is
linked: its name is in the rule.

A rule may have the core from an object that was itself linked, or archived,
from it (maped_test_client.o, server_test_core.o, torirspack_ssc.o): the dry run
prints how each was made, so a file made with the core counts as the core.

Nothing is built or run: dry_shell.sh is make's SHELL, because `make -n` by
itself still runs every recipe line that names $(MAKE)."""
import glob, os, re, subprocess, sys, tempfile, functools
HERE = os.path.dirname(os.path.abspath(__file__))
NEEDS = re.compile(r'\bToriMem_|\btask_free\(|ToriRS_TaskQueue_|TaskRunner_[A-Z]|TASK_AWAIT|PT_TASK_|ToriRS_TaskMem\(')
srcs = subprocess.run(['git', 'ls-files', '*.c', '*.h'], capture_output=True, text=True).stdout.split()
by_base = {}
for s in srcs:
    if s.endswith('.c'):
        by_base.setdefault(os.path.basename(s)[:-2], []).append(s)
@functools.lru_cache(None)
def needs(path):
    try:
        return bool(NEEDS.search(open(path, errors='ignore').read()))
    except OSError:
        return False
makefiles = ['makefile'] + sorted(glob.glob('maped/*.mk') + glob.glob('platform/*.mk'))
targets = sorted({t for f in makefiles
                  for t in re.findall(r'^([a-zA-Z0-9_.-]+):(?!=)', open(f, errors='ignore').read(), re.M)})
if sys.argv[2:]:
    targets = sys.argv[2:]
def made_by(words):
    """The file a compile, link or archive command writes, or None."""
    if '-o' in words[:-1]:
        return words[words.index('-o') + 1]
    for i, word in enumerate(words[:-2]):
        if os.path.basename(word).endswith('ar') and re.fullmatch(r'-?[rcsqDU]+', words[i + 1]):
            return words[i + 2]
    return None
def dry_run(group):
    """(what make would run for the targets of `group`, those it would not), or
    None when one of them stopped it. Its output goes to a file, not a pipe:
    dry_shell.sh tells the two apart."""
    with tempfile.TemporaryFile('w+', errors='replace') as out:
        r = subprocess.run(['make', '-k', '-n', *group, 'PLATFORM_OBJ_BASE=' + objbase, 'OBJVERIFY_SKIP=1',
                            'SHELL=' + os.path.join(HERE, 'dry_shell.sh')],
                           stdout=out, stderr=subprocess.PIPE, text=True, errors='replace')
        if re.search(r'^[^\n]*\*\*\* .*Stop\.$', re.sub(r'^make\[\d+\].*$', '', r.stderr, flags=re.M), re.M):
            return None
        refused = [t for t in group if re.search(r"^make: .*[`'\[]%s['\]]" % re.escape(t), r.stderr, re.M)]
        out.seek(0)
        return out.read(), refused
objbase = sys.argv[1] if len(sys.argv) > 1 else 'build_torimem'
def sources_of(obj):
    """The sources an object may be made from: the one it mirrors where a tree keeps
    its objects in a build/ of its own, else every source of its name. None for a
    source with a mem/torirs_mem.h of its own in shim/ (toribench's painter, which
    is a copy of ours over malloc): there is no core for it to miss."""
    mirrored = re.sub(r'/build/(?!.*/build/)', '/', obj)[:-2] + '.c'
    if mirrored != obj[:-2] + '.c' and os.path.exists(mirrored):
        own = os.path.join(os.path.dirname(mirrored), 'shim', 'mem', 'torirs_mem.h')
        return [] if os.path.exists(own) else [mirrored]
    return by_base.get(os.path.basename(obj)[:-2], [])
def first_miss(words):
    """The first source or object of a link that reaches ToriMem, or None."""
    for tok in words:
        if tok.endswith('.c'):
            p = tok
            for pre in (os.getcwd() + '/', 'src/'):
                if p.startswith(pre):
                    p = p[len(pre):]
            if needs(p):
                return tok
        elif tok.endswith('.o'):
            for p in sources_of(tok):
                if needs(p):
                    return tok
    return None
def read_run(text):
    """The links of a dry run that lack the core: {program: a source that needs it}."""
    carriers = set()
    misses = {}
    for line in re.sub(r'\\\n', ' ', text).split('\n'):
        for cmd in re.split(r' (?:&&|;) ', line):
            # a continuation line starts with tabs: " \t\t-o x" must read as " -o x"
            words = cmd.split()
            if words[:1] == ['mv'] and words[-2] in carriers:
                carriers.add(words[-1])
            if '-c' in words:
                continue
            # A prelink from a response file (GNU Make 4's maped_prelink) does
            # not say what is in it: whole programs' objects, the core's too.
            packed = '-r' in words and any(w.startswith('@') for w in words)
            if packed or 'torirs_mem' in cmd or not carriers.isdisjoint(words):
                if made_by(words):
                    carriers.add(made_by(words))
            elif '-o' in words and first_miss(words):
                misses[made_by(words)] = first_miss(words)
    return misses
missing = {}
unread = []
def check(group):
    answer = dry_run(group)
    if answer is not None:
        missing.update(read_run(answer[0]))
        unread.extend(answer[1])
    elif len(group) == 1:
        unread.append(group[0])
    else:
        check(group[:len(group) // 2])
        check(group[len(group) // 2:])
targets = [t for t in targets if not t.startswith('.')]
if targets:
    check(targets)
for program, source in sorted(missing.items()):
    print('check-torimem-links: %s links %s without $(TORIMEM_SRCS)' % (program, source))
if unread:
    print('check-torimem-links: %d target(s) make would not dry-run (an argument or a cache they need): %s'
          % (len(unread), ' '.join(unread)))
print('check-torimem-links: %d link(s) missing the core' % len(missing))
sys.exit(1 if missing else 0)
