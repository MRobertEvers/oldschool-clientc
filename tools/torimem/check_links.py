#!/usr/bin/env python3
"""check-torimem-links: every rule that links code reaching ToriMem links the core.

A file reaches ToriMem directly (ToriMem_*) or through the task machinery's
static inlines in asyncio.h / task_runner.h (task_free ends the task's group).
Test rules spell their sources out, so a rule that compiles such a file without
$(TORIMEM_SRCS) fails to link, but only when someone next builds that test.
This dry-runs every make target and names those rules. Run from src/.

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
missing = 0
unread = []
for t in targets:
    if t.startswith('.'):
        continue
    text = dry_run(t)
    if text is None:
        unread.append(t)
        continue
    text = re.sub(r'\\\n', ' ', text)
    for cmd in text.split('\n'):
        # a continuation line starts with tabs: " \t\t-o x" must read as " -o x"
        cmd = ' ' + re.sub(r'\s+', ' ', cmd) + ' '
        if ' -o ' not in cmd or ' -c ' in cmd or 'torirs_mem' in cmd:
            continue
        hit = None
        for tok in cmd.split():
            if tok.endswith('.c'):
                p = tok
                for pre in (os.getcwd() + '/', 'src/'):
                    if p.startswith(pre):
                        p = p[len(pre):]
                if needs(p):
                    hit = tok; break
            elif tok.endswith('.o'):
                for p in by_base.get(os.path.basename(tok)[:-2], []):
                    if needs(p):
                        hit = tok; break
                if hit:
                    break
        if hit:
            print('check-torimem-links: %s links %s without $(TORIMEM_SRCS)' % (t, hit))
            missing += 1
            break
if unread:
    print('check-torimem-links: %d target(s) make would not dry-run (an argument or a cache they need): %s'
          % (len(unread), ' '.join(unread)))
print('check-torimem-links: %d rule(s) missing the core' % missing)
sys.exit(1 if missing else 0)
