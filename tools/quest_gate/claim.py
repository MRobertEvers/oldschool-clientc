#!/usr/bin/env python3
"""Cross-machine claims on the quest queue, batch branches, and the content lock.

Several machines run the quest loop against one origin (branch v3). A batch
must not author a quest another machine is authoring. v3 carries the claim
ledger: a claim is a QUEUE.tsv row with status `claimed` and owner
`<batch>@<host>`. Everything else a batch produces -- content, fixes, tests,
evidence, docs -- lives on the batch branch `<batch>` (the same name in both
repos) and reaches v3 through one PR per batch (docs/QUEST_ORCHESTRATOR.md).
This tool is the only writer of the ledger and of test/quests/CONTENT_LOCK
(the lock is kept for the older serialised-content model; a batch branch
does not take it).

Usage
-----
    claim.py status                           who holds what on origin/v3, the lock,
                                              and each batch branch's state
    claim.py pr-sync                          release the leftover claims of every batch
                                              whose branch is merged into origin/v3
                     [--closed <batch>...]    ... and of batches whose PR was closed unmerged
    claim.py batch <batch> <test_id>...       claim rows for a batch
                     [--reopened]             ... and rows green on v3 that the batch branch
                                              reopened (seam pass after a content/grader fix)
    claim.py release <batch> [<test_id>...]   put the batch's still-claimed rows back
                     [--stale] [--note TEXT]  (another host's batch, claim > 24 h old; the
                                              note lands in last_failure for the next taker)
    claim.py done <batch> [--pr N] [--no-build]
                                              finish a batch: merge origin/v3 into the
                                              branch in both repos (pack/<rev>/*.names tables are
                                              unioned, then the pack is rebuilt), push both branches,
                                              print the PR table; with --pr, stamp the v3
                                              claims with the PR number
    claim.py content-lock <pass>              take the content lock
    claim.py content-unlock <pass> [--stale]  release it
    claim.py merge-tsv <path>...              resolve a conflicted QUEUE/BATCHES/PARITY.tsv
                                              row by row during a git merge

Every write to the ledger or the lock is a transaction on origin/v3 itself,
never on the checked-out branch, and nothing is checked out to make it: the
tool fetches, reads the one file from origin's tip, applies the change to a
copy under build/claim_ledger_tmp, and builds the commit with git plumbing
(hash-object, a private index, write-tree, commit-tree) on top of that tip,
then pushes it to v3. A rejected push (another machine pushed first)
re-reads origin's new copy and re-applies the change, so a row another
machine claimed in between is DROPPED (and named), never double-claimed --
at most four rounds. Never forces. (The first version added a full v3
worktree, 11,189 files, and ran a cloud machine out of disk.) When the checkout itself is
on v3 and level, it is fast-forwarded so the caller sees the claim.

Exit codes: 0 done (the final list is printed); 2 refused (unknown id, push
error, a merge the tool cannot resolve, `done` off its branch); 3 the
caller's request was not met: no requested row was claimable, a release
left another host's fresh claim in place, or the content lock is held by
another pass (its holder is printed).

Claim shape (queue.py owns the columns): status `claimed`, owner
`<batch>@<host>`, claimed_at = UTC ISO time, claim_prev = `<status>|<owner>`
before the claim; `release` restores claim_prev. A row the batch finished
needs no release -- its verdict (green/blocked/content_bug) arrives on v3
with the batch's PR and merge-tsv lets a verdict beat the claim.
Claimable statuses: todo, blocked, content_bug (never green, never a row
another batch holds). Batch names are unique across machines (mac1-b47); a
batch name another host already holds rows under is refused.

`batch --reopened`: a seam pass that reopens a row green on v3 (after a
content or grader fix) does so on the batch branch, where the row reads
non-green with owner `<batch>` (or `<batch>@<host>`). With --reopened the
tool reads the branch's QUEUE.tsv (origin/<batch> when the branch is on
origin, else the local ref) and a v3 row that is `green` becomes claimable
ONLY when the branch shows that row non-green and owned by this batch; it is
claimed the ordinary way, so claim_prev records `green|<old owner>` and
`release` puts the green back unchanged. A green row the branch did not
reopen, or another batch reopened, is still dropped. Without --reopened the
branch is not read and green is never claimable.

`merge-tsv`: for a file git left conflicted in a merge (stages 1/2/3 in the
index), writes one row per key (test_id when the header has it, else the
first column -- BATCHES.tsv's batch) and `git add`s it. A key only one side
changed takes that side; a key both sides changed takes, for QUEUE.tsv, the
stronger status (a verdict green/blocked/content_bug beats claimed beats
todo; between two claims the EARLIER claimed_at holds, as the pushed claim
is the one every other machine saw), and for every other TSV ours. Rows
only one side added are kept. Then `git commit --no-edit` finishes the merge.
"""

from __future__ import annotations

import argparse
import csv
import io
import os
import re
import shutil
import socket
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
# This directory holds queue.py, which shadows the stdlib `queue`; nothing
# here needs the stdlib one, so the local module is imported on purpose.
sys.path.insert(0, str(HERE))
import queue as quest_queue  # noqa: E402  (tools/quest_gate/queue.py)

REPO = HERE.parent.parent
QUEUE_REL = "test/quests/QUEUE.tsv"
LOCK_REL = "test/quests/CONTENT_LOCK"
SUBMODULE = "OSRS-Content"
# Our name tables (tools/name_ids.py): each revision folder's (pack/<rev>/;
# there is no pack/ root) and each world's own (configs/<world>/).
NAMES_GLOBS = ("osrs-content/pack/*/*.names", "osrs-content/configs/*/*.names")
REMOTE = "origin"
BRANCH = "v3"
WORKTREE_REL = "build/claim_v3_worktree"
PUSH_ROUNDS = 4
# Hyphens are allowed before the -bN suffix: a host named matthew-mbp-m4
# runs matthew-mbp-m4-b62, and the old [A-Za-z0-9_.]+ made status/pr-sync
# skip every one of its batch branches.
BATCH_NAME = re.compile(r"^[A-Za-z0-9_.-]+-b\d+$")

EXIT_OK, EXIT_REFUSED, EXIT_NOTHING = 0, 2, 3


class Refused(Exception):
    pass


def git(*args, check=True, repo=None):
    proc = subprocess.run(["git", "-C", str(repo or REPO)] + list(args),
                          capture_output=True, text=True)
    if check and proc.returncode != 0:
        raise Refused("git %s failed (%d): %s" % (" ".join(args), proc.returncode,
                                                 (proc.stderr or proc.stdout).strip()))
    return proc


def host_name(args) -> str:
    name = getattr(args, "host", None) or os.environ.get("QUEST_HOST") or socket.gethostname()
    return name.split(".")[0]


def upstream() -> str:
    return "%s/%s" % (REMOTE, BRANCH)


def current_branch(repo=None) -> str:
    return git("branch", "--show-current", repo=repo).stdout.strip()


# ------------------------------------------------------------------ the ledger commit

LEDGER_TMP_REL = "build/claim_ledger_tmp"


def git_env(args, env_extra=None, input_text=None, check=True):
    env = dict(os.environ)
    env.update(env_extra or {})
    proc = subprocess.run(["git", "-C", str(REPO)] + list(args), capture_output=True, text=True,
                          env=env, input=input_text)
    if check and proc.returncode != 0:
        raise Refused("git %s failed (%d): %s" % (" ".join(args), proc.returncode,
                                                 (proc.stderr or proc.stdout).strip()))
    return proc


def ledger_branch() -> str:
    """$QUEST_LEDGER_BRANCH lets a self-test aim the ledger at a throwaway branch."""
    return os.environ.get("QUEST_LEDGER_BRANCH") or BRANCH


def sync_checkout_to_v3() -> None:
    """After a push to v3: a checkout that sits on v3 and was level is
    fast-forwarded so the caller sees the ledger it just wrote. A batch
    branch is left alone (it merges v3 at `done`)."""
    if current_branch() != BRANCH or ledger_branch() != BRANCH:
        return
    if git("merge", "--ff-only", upstream(), check=False).returncode != 0:
        print("note: the checkout's v3 is not fast-forwardable to %s; it was left as is" % upstream(),
              file=sys.stderr)


def transact(rel_path: str, apply, message: str):
    """Run apply(root) on a copy of origin/<ledger branch>'s rel_path laid out
    under root (build/claim_ledger_tmp), and commit the changed file on top of
    origin's tip WITHOUT checking anything out: the blob, a tree built in a
    private index, commit-tree, push <commit>:<branch>. Nothing in the real
    checkout or its index is touched, whatever branch it is on, and no
    worktree is written to disk. A rejected push (another machine pushed
    first) fetches again and re-runs apply() on origin's new copy -- so a row
    another machine claimed in between is dropped and named, never
    double-claimed. At most PUSH_ROUNDS rounds; never forces."""
    branch = ledger_branch()
    remote_ref = "%s/%s" % (REMOTE, branch)
    root = REPO / LEDGER_TMP_REL
    try:
        for round_no in range(1, PUSH_ROUNDS + 1):
            git("fetch", REMOTE, branch)
            base = git("rev-parse", "FETCH_HEAD").stdout.strip()
            shutil.rmtree(root, ignore_errors=True)
            (root / rel_path).parent.mkdir(parents=True, exist_ok=True)
            shown = git("show", "%s:%s" % (base, rel_path), check=False)
            before = shown.stdout if shown.returncode == 0 else ""
            with open(root / rel_path, "w", encoding="utf-8", newline="") as handle:
                handle.write(before)
            result = apply(root)
            with open(root / rel_path, "r", encoding="utf-8", newline="") as handle:
                after = handle.read()
            if after == before:
                return result
            blob = git_env(["hash-object", "-w", "--stdin"], input_text=after).stdout.strip()
            index_env = {"GIT_INDEX_FILE": str(root / "index")}
            git_env(["read-tree", base], index_env)
            git_env(["update-index", "--add", "--cacheinfo", "100644,%s,%s" % (blob, rel_path)], index_env)
            tree = git_env(["write-tree"], index_env).stdout.strip()
            commit = git_env(["commit-tree", tree, "-p", base, "-m",
                              message if round_no == 1 else message + " (after another machine's push)"]).stdout.strip()
            push = git("push", REMOTE, "%s:refs/heads/%s" % (commit, branch), check=False)
            if push.returncode == 0:
                print("pushed: %s %s" % (commit[:9], git("log", "-1", "--format=%s", commit).stdout.strip()))
                git("fetch", REMOTE, check=False)
                sync_checkout_to_v3()
                return result
            text = push.stderr + push.stdout
            if not any(word in text for word in ("rejected", "non-fast-forward", "fetch first")):
                raise Refused("push failed: %s" % text.strip())
            print("push rejected (round %d): another machine pushed first -- re-reading %s and "
                  "re-checking" % (round_no, remote_ref), file=sys.stderr)
        raise Refused("push still rejected after %d rounds; nothing was pushed" % PUSH_ROUNDS)
    finally:
        shutil.rmtree(root, ignore_errors=True)


# ------------------------------------------------------------------ claims

def load_queue(root: Path):
    return quest_queue.load_rows(root / QUEUE_REL)


def save_queue(root: Path, rows) -> None:
    quest_queue.write_rows(root / QUEUE_REL, rows)


def origin_queue():
    """QUEUE.tsv as origin/v3 has it right now (after a fetch)."""
    git("fetch", REMOTE)
    text = git("show", "%s:%s" % (upstream(), QUEUE_REL)).stdout
    reader = csv.DictReader(io.StringIO(text), delimiter="\t")
    return [dict(r) for r in reader]


def batch_branch_queue(batch: str):
    """QUEUE.tsv as the batch branch has it: origin/<batch> when the branch is
    on origin (fetched first), else the local ref <batch>. Refused when
    neither exists -- --reopened has nothing to read then."""
    assert batch
    ref = None
    if git("ls-remote", "--heads", REMOTE, batch).stdout.strip():
        git("fetch", REMOTE, batch)
        ref = "%s/%s" % (REMOTE, batch)
    elif git("rev-parse", "--verify", "--quiet", "refs/heads/%s" % batch, check=False).returncode == 0:
        ref = "refs/heads/%s" % batch
    if ref is None:
        raise Refused("--reopened: no branch %s on %s and no local ref of that name" % (batch, REMOTE))
    text = git("show", "%s:%s" % (ref, QUEUE_REL)).stdout
    reader = csv.DictReader(io.StringIO(text), delimiter="\t")
    return ref, [dict(r) for r in reader]


def reopened_on_branch(branch_rows, test_id: str, batch: str) -> bool:
    """True when the batch branch's copy of the row is non-green and owned by
    `batch` (as `<batch>` or `<batch>@<host>`): the branch reopened it."""
    assert branch_rows is not None
    assert test_id
    assert batch
    row = quest_queue.find_row(branch_rows, test_id)
    if row is None:
        return False
    return row.get("status") != "green" and quest_queue.claim_batch(row.get("owner", "")) == batch


def claim_rows(rows, test_ids, owner: str, branch_rows=None):
    """Claim each of test_ids in `rows` (v3's ledger) for `owner`; returns
    (claimed, dropped). branch_rows is the batch branch's QUEUE.tsv, given
    only with --reopened: then a green row the branch reopened is claimable
    too. Every id must be in `rows` (cmd_batch refuses unknown ids first)."""
    assert rows is not None
    assert test_ids
    assert owner
    batch = quest_queue.claim_batch(owner)
    claimed, dropped = [], []
    for test_id in test_ids:
        row = quest_queue.find_row(rows, test_id)
        assert row is not None, test_id
        if row.get("status") == "claimed" and row.get("owner") == owner:
            claimed.append(test_id)
        elif row.get("status") in quest_queue.CLAIMABLE:
            quest_queue.claim_row(row, owner)
            claimed.append(test_id)
        elif (row.get("status") == "green" and branch_rows is not None
              and reopened_on_branch(branch_rows, test_id, batch)):
            quest_queue.claim_row(row, owner)
            claimed.append(test_id)
        else:
            why = ""
            if row.get("status") == "green" and branch_rows is not None:
                why = "; not reopened by %s on its branch" % batch
            dropped.append("%s (%s%s%s)" % (test_id, row.get("status"),
                                            " by " + row["owner"] if row.get("owner") else "", why))
    return claimed, dropped


def cmd_batch(args) -> int:
    owner = "%s@%s" % (args.batch, host_name(args))
    rows = origin_queue()
    branch_rows = None
    if args.reopened:
        ref, branch_rows = batch_branch_queue(args.batch)
        print("--reopened: reading %s's %s" % (ref, QUEUE_REL))
    unknown = [t for t in args.test_ids if quest_queue.find_row(rows, t) is None]
    if unknown:
        raise Refused("unknown test_id(s) in %s: %s" % (QUEUE_REL, ", ".join(unknown)))
    clash = sorted({r["owner"] for r in rows if r.get("status") == "claimed"
                    and quest_queue.claim_batch(r.get("owner", "")) == args.batch and r.get("owner") != owner})
    if clash:
        raise Refused("batch name %s is already claimed under %s: batch names are unique across "
                      "machines (<machine>-b<N>)" % (args.batch, ", ".join(clash)))

    outcome = {}

    def apply(wt):
        rows = load_queue(wt)
        claimed, dropped = claim_rows(rows, args.test_ids, owner, branch_rows)
        if claimed:
            save_queue(wt, rows)
        outcome["claimed"], outcome["dropped"] = claimed, dropped
        return outcome

    transact(QUEUE_REL, apply, "quests: claim %s on %s" % (args.batch, host_name(args)))
    for d in outcome["dropped"]:
        print("dropped: %s" % d)
    if not outcome["claimed"]:
        print("nothing left to claim for %s" % owner)
        return EXIT_NOTHING
    print("claimed by %s: %s" % (owner, " ".join(outcome["claimed"])))
    return EXIT_OK


def release_rows(rows, batch: str, me: str, test_ids, stale: bool, note: str, any_host: bool = False):
    released, refused = [], []
    for row in rows:
        if row.get("status") != "claimed" or quest_queue.claim_batch(row.get("owner", "")) != batch:
            continue
        if test_ids and row["test_id"] not in test_ids:
            continue
        row_host = row["owner"].split("@", 1)[1] if "@" in row["owner"] else ""
        if row_host != me and not any_host:
            age = quest_queue.claim_age_hours(row)
            if not stale or age is None or age <= quest_queue.STALE_CLAIM_HOURS:
                refused.append("%s (held by %s, %s h old)" % (
                    row["test_id"], row["owner"], "?" if age is None else "%.1f" % age))
                continue
        quest_queue.release_row(row)
        if note:
            row["last_failure"] = "released by %s: %s%s" % (
                batch, note, (" -- " + row["last_failure"]) if row.get("last_failure") else "")
        released.append("%s -> %s" % (row["test_id"], row["status"]))
    return released, refused


def cmd_release(args) -> int:
    me = host_name(args)
    outcome = {"released": [], "refused": []}

    def apply(wt):
        rows = load_queue(wt)
        released, refused = release_rows(rows, args.batch, me, args.test_ids, args.stale, args.note or "")
        if released:
            save_queue(wt, rows)
        outcome["released"], outcome["refused"] = released, refused
        return outcome

    transact(QUEUE_REL, apply, "quests: release %s on %s" % (args.batch, me))
    for r in outcome["refused"]:
        print("not released: %s -- another host's claim; --stale releases one older than %d h "
              "whose batch has no commits since (check git log first)" % (r, quest_queue.STALE_CLAIM_HOURS))
    if outcome["released"]:
        print("released: %s" % " ".join(outcome["released"]))
    elif not outcome["refused"]:
        print("released: nothing (no claimed row of %s%s)" % (
            args.batch, " matches " + " ".join(args.test_ids) if args.test_ids else " is left"))
    return EXIT_NOTHING if outcome["refused"] else EXIT_OK


# ------------------------------------------------------------------ status / pr-sync

def remote_batch_branches() -> dict:
    """{branch: sha} for every origin branch that looks like a batch name."""
    out = {}
    for line in git("ls-remote", "--heads", REMOTE).stdout.splitlines():
        sha, ref = line.split("\t", 1)
        name = ref[len("refs/heads/"):]
        if BATCH_NAME.match(name):
            out[name] = sha
    return out


def branch_merged(sha: str) -> bool:
    return git("merge-base", "--is-ancestor", sha, upstream(), check=False).returncode == 0


def cmd_status(args) -> int:
    rows = origin_queue()
    branches = remote_batch_branches()
    claimed = [r for r in rows if r.get("status") == "claimed"]
    lock = git("show", "%s:%s" % (upstream(), LOCK_REL), check=False).stdout.strip()
    print("origin/v3 at %s" % git("rev-parse", "--short", upstream()).stdout.strip())
    print("content lock: %s" % (lock or "free"))
    if not claimed:
        print("claimed rows: none")
    else:
        print("claimed rows (%d):" % len(claimed))
        by_batch = {}
        for r in claimed:
            by_batch.setdefault(r["owner"], []).append(r)
        for owner, rs in sorted(by_batch.items()):
            batch = quest_queue.claim_batch(owner)
            sha = branches.get(batch)
            state = "no branch on origin" if not sha else (
                "branch MERGED into v3" if branch_merged(sha) else "branch %s" % sha[:9])
            ages = [quest_queue.claim_age_hours(r) for r in rs]
            age = max(a for a in ages if a is not None) if any(a is not None for a in ages) else None
            print("  %-28s %2d row(s) %7s  %s" % (owner, len(rs),
                                                   "?" if age is None else "%.1f h" % age, state))
            for r in rs:
                print("      %-22s tier %s  prev=%s" % (r["test_id"], r.get("tier", ""), r.get("claim_prev", "")))
    others = sorted(b for b in branches if b not in {quest_queue.claim_batch(r["owner"]) for r in claimed})
    if others:
        print("batch branches with no claim left: %s" % ", ".join(
            "%s (%s)" % (b, "merged" if branch_merged(branches[b]) else "open") for b in others))
    return EXIT_OK


def cmd_pr_sync(args) -> int:
    rows = origin_queue()
    branches = remote_batch_branches()
    merged = {b for b, sha in branches.items() if branch_merged(sha)}
    closed = set(args.closed or [])
    settle = sorted({quest_queue.claim_batch(r["owner"]) for r in rows if r.get("status") == "claimed"}
                    & (merged | closed))
    if not settle:
        print("pr-sync: nothing to settle (no claimed row belongs to a merged%s batch)"
              % (" or --closed" if closed else ""))
        return EXIT_OK
    outcome = {"released": []}

    def apply(wt):
        rows = load_queue(wt)
        released = []
        for batch in settle:
            why = "PR merged into v3" if batch in merged else "PR closed unmerged"
            rel, _ = release_rows(rows, batch, "", None, False,
                                  "%s; the batch did not finish this row" % why, any_host=True)
            released += ["%s [%s]" % (x, batch) for x in rel]
        if released:
            save_queue(wt, rows)
        outcome["released"] = released
        return outcome

    transact(QUEUE_REL, apply, "quests: pr-sync -- leftover claims of %s released" % ", ".join(settle))
    print("settled: %s" % (" ".join(outcome["released"]) or "nothing (every row of %s already carries a verdict)" % ", ".join(settle)))
    return EXIT_OK


# ------------------------------------------------------------------ done

def union_names(ours: str, theirs: str, path: str) -> str:
    """A conflicted name table (`pack/<rev>/<ns>.names`), merged: origin's text as
    it stands, then every line of the batch's that names a record origin's
    does not, in the batch's order. Unpinned names store no id (the build
    numbers them, rscache_nameids.h), so appending them is the whole merge;
    a name the two pin at different ids is a real conflict and refuses."""
    def rows(text):
        out = {}
        for raw in text.splitlines():
            s = raw.strip()
            if not s or s.startswith(("//", "#", ";")):
                continue
            tok = s.split()[0]
            ident, _, name = tok.rpartition("=")
            out.setdefault(name, (ident or None, raw))
        return out

    mine, origin = rows(ours), rows(theirs)
    out = theirs if theirs.endswith("\n") or not theirs else theirs + "\n"
    for name, (ident, raw) in mine.items():
        if name in origin:
            if ident and origin[name][0] and ident != origin[name][0]:
                raise Refused("%s: `%s` is pinned at %s on the batch and %s on %s -- merge by hand"
                              % (path, name, ident, origin[name][0], upstream()))
            continue
        out += raw.rstrip("\n") + "\n"
    return out


def merge_v3_into_branch(repo: Path, label: str, union_globs, build_cmd=None) -> list:
    """git merge origin/v3 in `repo` (on its batch branch). Conflicts in the
    named globs (name tables) are unioned (union_names); TSV conflicts go
    through merge-tsv; anything else refuses with the merge aborted."""
    git("fetch", REMOTE, repo=repo)
    proc = git("merge", "--no-edit", upstream(), repo=repo, check=False)
    notes = []
    if proc.returncode == 0:
        return notes
    conflicted = [p for p in git("diff", "--name-only", "--diff-filter=U", repo=repo).stdout.split() if p]
    unresolved = []
    for path in conflicted:
        if any(Path(path).match(g) for g in union_globs):
            ours = git("show", ":2:%s" % path, repo=repo, check=False).stdout
            theirs = git("show", ":3:%s" % path, repo=repo, check=False).stdout
            with open(repo / path, "w", encoding="utf-8", newline="") as handle:
                handle.write(union_names(ours, theirs, path))
            git("add", "--", path, repo=repo)
            notes.append("%s: origin/v3's table plus the batch's new names" % path)
        elif path.endswith(".tsv") and repo == REPO:
            notes.append(merge_tsv(path))
        else:
            unresolved.append(path)
    if unresolved:
        git("merge", "--abort", repo=repo, check=False)
        raise Refused("%s: merging %s conflicts outside what `done` resolves: %s -- merge by hand "
                      "on the batch branch, then run done again" % (label, upstream(), ", ".join(unresolved)))
    git("commit", "--no-edit", repo=repo)
    return notes


def cmd_done(args) -> int:
    batch = args.batch
    me = host_name(args)
    sub = REPO / SUBMODULE
    if current_branch() != batch or current_branch(sub) != batch:
        raise Refused("done runs on the batch branch in both repos: parent is on %r, %s on %r, wanted %r"
                      % (current_branch(), SUBMODULE, current_branch(sub), batch))
    for repo, label in ((sub, SUBMODULE), (REPO, "parent")):
        dirty = [l for l in git("status", "--porcelain", repo=repo).stdout.splitlines()
                 if l and not l.startswith("?? build/")]
        dirty = [l for l in dirty if not (repo == REPO and l.split()[-1] == SUBMODULE)]
        # --ignore PATH: a change that is not the batch's and must not be staged, such as
        # the owner's own deletion of lib/emsdk-macos-toolchain.zip in the parent.
        dirty = [l for l in dirty if l.split()[-1] not in (args.ignore or [])]
        if dirty:
            raise Refused("%s has uncommitted changes; a batch lands only committed work:\n  %s"
                          % (label, "\n  ".join(dirty[:12])))
    notes = []
    # 1. the submodule: name tables are unioned (a batch's new names append
    #    to v3's), then the pack is rebuilt to prove the merge compiles.
    notes += merge_v3_into_branch(sub, SUBMODULE, NAMES_GLOBS)
    if not args.no_build:
        make = subprocess.run(["make", "-C", str(REPO / "src"), "torirsserver-scripts"],
                              capture_output=True, text=True)
        if make.returncode != 0:
            raise Refused("the script pack did not rebuild after merging %s into %s:\n%s"
                          % (upstream(), SUBMODULE, (make.stderr or make.stdout)[-3000:]))
    # 2. the parent: merge v3 (TSVs row by row), point the gitlink at the
    #    merged submodule.
    notes += merge_v3_into_branch(REPO, "parent", [])
    if git("diff", "--quiet", "HEAD", "--", SUBMODULE, check=False).returncode != 0:
        git("add", "--", SUBMODULE)
        git("commit", "-m", "quests: %s -- %s merged with %s" % (batch, SUBMODULE, upstream()), "--", SUBMODULE)
    # 3. push both branches.
    for repo, label in ((sub, SUBMODULE), (REPO, "parent")):
        push = git("push", "-u", REMOTE, "HEAD:refs/heads/%s" % batch, repo=repo, check=False)
        if push.returncode != 0:
            raise Refused("%s: pushing %s failed: %s" % (label, batch, (push.stderr or push.stdout).strip()))
    for n in notes:
        print(n)
    # 4. the table, from the branch's own ledger.
    rows = load_queue(REPO)
    mine = [r for r in rows if quest_queue.claim_batch(r.get("owner", "")) == batch
            or (r.get("claim_prev") and r.get("owner", "").startswith(batch))]
    if not mine:
        mine = [r for r in rows if batch in (r.get("owner", "") + r.get("last_failure", ""))]
    table = ["| quest | status | note |", "|---|---|---|"]
    for r in mine:
        table.append("| %s | %s | %s |" % (r["test_id"], r.get("status", ""),
                                            (r.get("last_failure", "") or "").replace("|", "/")[:160]))
    body = "\n".join(["Batch `%s` on `%s`: %d quest(s)." % (batch, me, len(mine)), ""] + table)
    out = REPO / "build" / ("%s.pr.md" % batch)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(body + "\n", encoding="utf-8")
    print(body)
    print("\nPR body written to %s -- open the PR %s -> %s (gh pr create --base %s --head %s, or the "
          "GitHub tool), then run: claim.py done %s --pr <N> --no-build to stamp the v3 claims"
          % (out, batch, BRANCH, BRANCH, batch, batch))
    # 5. with --pr: stamp the v3 claims.
    if args.pr:
        stamp = "PR #%d (%s -> %s)" % (args.pr, batch, BRANCH)
        outcome = {"stamped": []}

        def apply(wt):
            rows = load_queue(wt)
            stamped = []
            for row in rows:
                if row.get("status") == "claimed" and quest_queue.claim_batch(row.get("owner", "")) == batch:
                    if not row.get("last_failure", "").startswith(stamp):
                        row["last_failure"] = "%s%s" % (stamp, (" -- " + row["last_failure"]) if row.get("last_failure") else "")
                        stamped.append(row["test_id"])
            if stamped:
                save_queue(wt, rows)
            outcome["stamped"] = stamped
            return outcome

        transact(QUEUE_REL, apply, "quests: %s is %s" % (batch, stamp))
        print("stamped on v3: %s" % (" ".join(outcome["stamped"]) or "nothing new"))
    return EXIT_OK


# ------------------------------------------------------------------ content lock

def read_lock(root: Path) -> str:
    path = root / LOCK_REL
    return path.read_text(encoding="utf-8").strip() if path.exists() else ""


def write_lock(root: Path, text: str) -> None:
    (root / LOCK_REL).write_text(text + ("\n" if text else ""), encoding="utf-8")


def cmd_content_lock(args) -> int:
    mine = "%s@%s" % (args.pass_name, host_name(args))
    outcome = {}

    def apply(wt):
        held = read_lock(wt)
        if not held:
            write_lock(wt, "%s %s" % (mine, quest_queue.utc_now_iso()))
            outcome["held_by"] = None
        elif held.split()[0] == mine:
            outcome["held_by"] = None
        else:
            outcome["held_by"] = held
        return outcome

    transact(LOCK_REL, apply, "quests: content-lock %s on %s" % (args.pass_name, host_name(args)))
    if outcome.get("held_by"):
        print("content lock held: %s" % outcome["held_by"])
        return EXIT_NOTHING
    print("content lock: %s" % mine)
    return EXIT_OK


def cmd_content_unlock(args) -> int:
    mine = "%s@%s" % (args.pass_name, host_name(args))
    outcome = {}

    def apply(wt):
        held = read_lock(wt)
        outcome["held"] = held
        outcome["left"] = ""
        if not held:
            return outcome
        holder = held.split()[0]
        stamp = held.split()[1] if len(held.split()) > 1 else ""
        age = quest_queue.claim_age_hours({"claimed_at": stamp})
        if holder == mine or (args.stale and holder.split("@", 1)[0] == args.pass_name
                              and age is not None and age > quest_queue.STALE_CLAIM_HOURS):
            write_lock(wt, "")
        else:
            outcome["left"] = held
        return outcome

    transact(LOCK_REL, apply, "quests: content-unlock %s on %s" % (args.pass_name, host_name(args)))
    if outcome.get("left"):
        print("content lock NOT released: held by %s, not %s (--stale releases the same pass "
              "name from another host after %d h)" % (outcome["left"], mine, quest_queue.STALE_CLAIM_HOURS))
        return EXIT_NOTHING
    print("content lock: free%s" % ("" if outcome.get("held") else " (it was already free)"))
    return EXIT_OK


# ------------------------------------------------------------------ merge-tsv

QUEUE_RANK = {"todo": 0, "claimed": 1, "green": 2, "blocked": 2, "content_bug": 2}


def read_stage(stage: int, rel_path: str):
    proc = git("show", ":%d:%s" % (stage, rel_path), check=False)
    if proc.returncode != 0:
        return None, []
    reader = csv.reader(io.StringIO(proc.stdout), delimiter="\t")
    table = [r for r in reader]
    return (table[0] if table else None), table[1:]


def merge_tsv(rel_path: str) -> str:
    base_h, base = read_stage(1, rel_path)
    ours_h, ours = read_stage(2, rel_path)
    theirs_h, theirs = read_stage(3, rel_path)
    if ours_h is None or theirs_h is None:
        raise Refused("%s is not a conflicted file in a merge (no stage 2/3 in the index)" % rel_path)
    header = list(ours_h) + [c for c in theirs_h if c not in ours_h]
    key_col = "test_id" if "test_id" in header else header[0]
    is_queue = os.path.basename(rel_path) == "QUEUE.tsv"

    def keyed(h, rows):
        out = {}
        order = []
        for r in rows:
            d = {c: (r[i] if i < len(r) else "") for i, c in enumerate(h)}
            out[d.get(key_col, "")] = d
            order.append(d.get(key_col, ""))
        return out, order

    b, _ = keyed(base_h or header, base)
    o, o_order = keyed(ours_h, ours)
    t, t_order = keyed(theirs_h, theirs)
    notes = []

    def pick(k):
        ro, rt, rb = o.get(k), t.get(k), b.get(k)
        if ro == rt:
            return ro
        if rt == rb:
            return ro          # only ours changed (or ours added / deleted)
        if ro == rb:
            return rt          # only theirs changed
        if ro is None or rt is None:
            return ro or rt    # one side deleted, the other edited: keep the edit
        if is_queue:
            so, st = ro.get("status", ""), rt.get("status", "")
            if QUEUE_RANK.get(so, 0) != QUEUE_RANK.get(st, 0):
                win = ro if QUEUE_RANK.get(so, 0) > QUEUE_RANK.get(st, 0) else rt
            elif so == "claimed" and st == "claimed":
                win = ro if (ro.get("claimed_at") or "~") <= (rt.get("claimed_at") or "~") else rt
            else:
                win = ro
            notes.append("%s: both sides changed it; kept %s (%s)" % (
                k, "ours" if win is ro else "theirs", win.get("status")))
            return win
        notes.append("%s: both sides changed it; kept ours" % k)
        return ro

    keys = list(o_order) + [k for k in t_order if k not in o]
    merged = []
    for k in keys:
        row = pick(k)
        if row is not None:
            merged.append([row.get(c, "") for c in header])
    buf = io.StringIO()
    writer = csv.writer(buf, delimiter="\t", lineterminator="\n")
    writer.writerow(header)
    writer.writerows(merged)
    with open(REPO / rel_path, "w", encoding="utf-8", newline="") as handle:
        handle.write(buf.getvalue())
    git("add", "--", rel_path)
    return "%s: %d rows merged by %s%s" % (rel_path, len(merged), key_col,
                                          "".join("\n  " + n for n in notes))


def cmd_merge_tsv(args) -> int:
    for path in args.paths:
        rel = os.path.relpath(os.path.abspath(path), REPO) if os.path.isabs(path) else path
        print(merge_tsv(rel))
    print("now finish the merge: git commit --no-edit")
    return EXIT_OK


def main() -> int:
    global REPO
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", help="host name in the owner (default: $QUEST_HOST or the short hostname)")
    ap.add_argument("--repo", type=Path, help="checkout to act on (default: the one holding this tool)")
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("status", help="who holds what on origin/v3")
    p.set_defaults(func=cmd_status)
    p = sub.add_parser("pr-sync", help="release the leftover claims of merged (or --closed) batches")
    p.add_argument("--closed", nargs="*", metavar="BATCH", help="batches whose PR was closed without merging")
    p.set_defaults(func=cmd_pr_sync)
    p = sub.add_parser("batch", help="claim rows for a batch")
    p.add_argument("batch")
    p.add_argument("test_ids", nargs="+")
    p.add_argument("--reopened", action="store_true",
                   help="also claim rows green on v3 that the batch branch's QUEUE.tsv reopened "
                        "(non-green, owner = this batch): a seam reopen after a content/grader fix")
    p.set_defaults(func=cmd_batch)
    p = sub.add_parser("release", help="restore the batch's still-claimed rows")
    p.add_argument("batch")
    p.add_argument("test_ids", nargs="*")
    p.add_argument("--stale", action="store_true", help="release another host's claim older than 24 h")
    p.add_argument("--note", help="why; recorded in last_failure for whoever claims the row next")
    p.set_defaults(func=cmd_release)
    p = sub.add_parser("done", help="merge v3 into the batch branch, push it, print the PR table")
    p.add_argument("batch")
    p.add_argument("--pr", type=int, help="the PR's number, once opened: stamps the v3 claims with it")
    p.add_argument("--ignore", action="append", metavar="PATH", help="a dirty path that is not the batch's (repeatable): left alone and not counted as uncommitted work")
    p.add_argument("--no-build", action="store_true", help="skip the script-pack rebuild after the merge")
    p.set_defaults(func=cmd_done)
    p = sub.add_parser("content-lock", help="take test/quests/CONTENT_LOCK")
    p.add_argument("pass_name", metavar="pass")
    p.set_defaults(func=cmd_content_lock)
    p = sub.add_parser("content-unlock", help="release test/quests/CONTENT_LOCK")
    p.add_argument("pass_name", metavar="pass")
    p.add_argument("--stale", action="store_true", help="release the same pass name from another host after 24 h")
    p.set_defaults(func=cmd_content_unlock)
    p = sub.add_parser("merge-tsv", help="resolve conflicted TSVs row by row during a merge")
    p.add_argument("paths", nargs="+")
    p.set_defaults(func=cmd_merge_tsv)
    args = ap.parse_args()
    if args.repo:
        REPO = args.repo.resolve()
    try:
        return args.func(args)
    except Refused as exc:
        print("claim.py: refused: %s" % exc, file=sys.stderr)
        return EXIT_REFUSED


if __name__ == "__main__":
    sys.exit(main())
