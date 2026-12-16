import subprocess
def rd(p): return open(p,newline='',encoding='utf-8').read().replace('\r\n','\n')
def wr(p,s):
    if b'\r\n' in subprocess.check_output(['git','show','HEAD:'+p]): s=s.replace('\n','\r\n')
    open(p,'w',newline='',encoding='utf-8').write(s)
p='tools/devstore_serve_check.py'; s=rd(p)
fn='''REFUSED_LOC = "server/scripts/osrs243/general/configs/flower.loc"
REFUSED_SPAWN = "server/scripts/osrs243/areas/area_quidamortem/configs/quidamortem.spawn"


def refused(a, scratch):
    """A labelled revision's session (--world osrs243): its client is Jagex's
    cache, so a hand client edit is refused by the build in a sentence naming
    the record and the key, and nothing is published. The service stays up and
    the next build is right: the refused build once left its memo behind, and
    the server's builder pointing into the layout it freed."""
    session = os.path.join(scratch, "refused")
    log = os.path.join(scratch, "refused.log")
    shutil.rmtree(session, ignore_errors=True)
    if os.path.exists(log):
        os.remove(log)
    loc = os.path.join(a.tree, REFUSED_LOC)
    spawn = os.path.join(a.tree, REFUSED_SPAWN)
    loc_text = read(loc)
    spawn_text = read(spawn)
    s = Service(a, session, log)
    first = s.ask([])
    check(first.get("outcome") == "built", "refused: the first build answers (%s)" % first.get("outcome"))
    base = s.current()
    try:
        # One build published first, so the service holds its server builder.
        write(spawn, spawn_text + "man 3211 3233 0\\n")
        time.sleep(2.1)
        check(s.ask([REFUSED_SPAWN]).get("outcome") == "built" and s.current() == base + 1,
              "refused: a spawn row builds generation %d" % (base + 1))
        edit(a.tree, REFUSED_LOC, r"(?s)(\\[blueflower\\]\\n.*?\\nname=)[^\\n]*", lambda m: m.group(1) + "Refused flower")
        answer = s.ask([REFUSED_LOC])
        message = answer.get("message", "")
        check(answer.get("outcome") == "failed" and s.current() == base + 1,
              "refused: a client edit publishes nothing (%s)" % answer.get("outcome"))
        check("loc blueflower (id " in message and "`name`" in message and "make this change in a world" in message,
              "refused: the answer names the record and the key: %s" % message)
        write(loc, loc_text)
        write(spawn, spawn_text)
        time.sleep(2.1)
        answer = s.ask([REFUSED_LOC, REFUSED_SPAWN])
        check(answer.get("outcome") == "built" and s.current() == base + 2,
              "refused: put back, the same service builds (%s: %s)" % (answer.get("outcome"), answer.get("message", "")))
        s.close()
        rc, verdict = verify(a, session, log)
        check(verdict == "ok", "refused: generation %d is a build from nothing (%s)" % (s.current(), verdict))
    finally:
        write(loc, loc_text)
        write(spawn, spawn_text)


def main():
'''
s=s.replace("def main():\n",fn,1)
s=s.replace('"reverted between sessions; catch-up: both")','"reverted between sessions; catch-up: both; refused: a labelled revision\'s client edit (--world osrs243)")')
s=s.replace('if a.only in ("sequence", "pipe", "reverted", "pulled"):\n        {"sequence": sequence, "pipe": pipe, "reverted": reverted, "pulled": pulled}',
 'if a.only in ("sequence", "pipe", "reverted", "pulled", "refused"):\n        {"sequence": sequence, "pipe": pipe, "reverted": reverted, "pulled": pulled, "refused": refused}')
assert "\"refused\": refused" in s and "def refused" in s and "--world osrs243)\"" in s
wr(p,s)
p='src/maped/devstore.mk'; s=rd(p)
i=s.index("DEVSTORE_PIPE_DIR = "); 
s=s.rstrip('\n')+'''

# A client edit in a labelled revision's session (--only refused): the service
# refuses it in a sentence naming the record and the key, and the same service
# builds right once it is put back. Its own private copy of the tree.
DEVSTORE_REFUSED_DIR = $(abspath $(OBJ_DIR))/tmp/devstore_refused
.PHONY: test-devstore-serve-refused
test-devstore-serve-refused: torirspack sscompile
	@$(MAKE) --no-print-directory maped-world-tools-stamp
	$(if $(filter Windows_NT,$(OS)),python,python3) $(REPO_ROOT)/tools/devstore_serve_check.py --only refused \\
		--torirspack $(abspath $(TORIRSPACK_BIN)) --sscompile $(abspath $(SSC_BIN)) --repo $(REPO_ROOT) \\
		--tree $(DEVSTORE_REFUSED_DIR)/tree --sync-from $(TORIRSSERVER_CONTENT_DIR) --cache-base $(TORIRSSERVER_CACHE_BASE) \\
		--world osrs243 --scratch $(DEVSTORE_REFUSED_DIR)/scratch \\
		--python $(if $(filter Windows_NT,$(OS)),python,python3)
'''
wr(p,s)
p='tools/check_maped.expect'; s=rd(p)
s=s.replace("test-devstore-serve-pipe slow timeout=5400\n","test-devstore-serve-pipe slow timeout=5400\ntest-devstore-serve-refused slow timeout=1800\n")
wr(p,s)
