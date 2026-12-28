#!/usr/bin/env python3
"""check-torimem-links: every rule that links code reaching ToriMem links the core.

A file reaches ToriMem directly (ToriMem_*) or through the task machinery's
static inlines in asyncio.h / task_runner.h (task_free ends the task's group).
Test rules spell their sources out, so a rule that compiles such a file without
$(TORIMEM_SRCS) fails to link, but only when someone next builds that test.
This dry-runs every make target and names those rules. Run from src/.

    check_links.py [<object base>] [<target> ...]      no target: every one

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
def dry_run(target):
    """What make would run for `target`, or None when it has no answer. Its
    output goes to a file, not a pipe: dry_shell.sh tells the two apart."""
    with tempfile.TemporaryFile('w+', errors='replace') as out:
        r = subprocess.run(['make', '-n', target, 'PLATFORM_OBJ_BASE=' + objbase, 'OBJVERIFY_SKIP=1',
                            'SHELL=' + os.path.join(HERE, 'dry_shell.sh')],
                           stdout=out, stderr=subprocess.DEVNULL)
        out.seek(0)
        return out.read() if r.returncode == 0 else None
objbase = sys.argv[1] if len(sys.argv) > 1 else 'build_torimem'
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
            for p in by_base.get(os.path.basename(tok)[:-2], []):
                if needs(p):
                    return tok
    return None
def read_run(text):
    """The first link of a dry run that lacks the core, or None."""
    carriers = set()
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
                return first_miss(words)
    return None
missing = 0
unread = []
for t in targets:
    if t.startswith('.'):
        continue
    text = dry_run(t)
    if text is None:
        unread.append(t)
        continue
    hit = read_run(text)
    if hit:
        print('check-torimem-links: %s links %s without $(TORIMEM_SRCS)' % (t, hit))
        missing += 1
if unread:
    print('check-torimem-links: %d target(s) make would not dry-run (an argument or a cache they need): %s'
          % (len(unread), ' '.join(unread)))
print('check-torimem-links: %d rule(s) missing the core' % missing)
sys.exit(1 if missing else 0)
