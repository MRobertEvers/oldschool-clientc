#!/usr/bin/env python3
"""Query and update test/quests/QUEUE.tsv -- the quest test work queue.

Owner: 3b (docs/archive/2026-09/QUEST_SUITE_KIT.md phase 3), a sibling to `new_quest.py`
(which reads QUEUE.tsv for helper_dir/helper_file/quest_dir) but with no
import between the two -- this is the queue's own front door, plain stdlib,
so a worker can run it without pulling in questhelper_extract or the
inventory. It knows nothing about Quest Helper, Java, or Lua generation; it
only reads and rewrites the TSV.

Every write is ATOMIC: the new rows are built in memory, written to a temp
file in the same directory as the target, then `os.replace()`'d over it --
a reader mid-write never sees a half-written file, and a crash leaves the
original untouched. Column order is always preserved (QUEUE_COLUMNS below),
so a hand-added column downstream is never silently dropped by a rewrite
here as long as it is added to that list too.

Usage
-----
    python3 tools/quest_gate/queue.py next --tier N [--claim <owner>] [--file PATH]
    python3 tools/quest_gate/queue.py set <test_id> --status STATUS [--failure TEXT] [--owner OWNER] [--file PATH]
    python3 tools/quest_gate/queue.py show <test_id> [--file PATH]
    python3 tools/quest_gate/queue.py summary [--file PATH]

Claims across machines go through tools/quest_gate/claim.py (fetch, claim,
commit, push, retry on a rejected push); see docs/archive/2026-10/QUEST_ORCHESTRATOR.md.

`--file` defaults to test/quests/QUEUE.tsv; pass a copy's path (`--file
/tmp/queue_copy.tsv`) to exercise this tool without touching the real queue.

`next`: prints the first row (file order) whose `tier` matches and whose
`status` is exactly `todo`. With `--claim <owner>`, that row is claimed in
this file only (status `claimed`, owner `<owner>`, claimed_at stamped,
claim_prev keeping the row's previous status and owner) -- a LOCAL hold; it
is not committed or pushed, so another machine cannot see it: use claim.py
for that. Nothing is written without `--claim`. Exits 1, printing to stderr,
when no todo row matches.

CLAIMS (2026-10-01). Two columns carry a claim: `claimed_at` (UTC ISO
timestamp, empty when the row is not claimed) and `claim_prev` (the row's
status and owner before the claim, as `<status>|<owner>`, so a release puts
the row back exactly as it was). A claimed row has status `claimed` and
owner `<batch>@<host>`. Writing any other status with `set` ends the claim:
claimed_at and claim_prev are cleared.

`set`: rewrites one row's `status` (one of `todo green blocked content_bug
claimed` -- refused otherwise, with a message), and optionally `owner`/
`last_failure`. `--status claimed` needs `--owner` and stamps the claim
columns as above. Overwriting a claim held by ANOTHER batch prints a warning
naming it (the write still happens: `set` is the queue's plain writer). Refuses an unknown `test_id` with a message naming it.
`--status green` on a file that still calls `t.blocked(` is refused unless
build/quest_gate/<test_id>/ledger.tsv (the same file gate.py reads) shows no
BLOCKED row and no SUMMARY `blocked=` bucket -- a guard the run never
reached, not a stub the ledger actually hit. Either way the decision prints
its reason.

`show`: prints one row's columns, one per line. Refuses an unknown
`test_id` the same way.

`summary`: counts per tier x status, todo/green/blocked/content_bug/claimed
columns first (in that fixed order) then any other status seen appended,
plus row and column totals; then one line per claimed row with its owner and
the claim's age, marked STALE past 24 hours (docs/archive/2026-10/QUEST_ORCHESTRATOR.md:
a stale claim with no commits from its batch may be released by anyone).
"""

from __future__ import annotations

import argparse
import csv
import datetime
import os
import sys
import tempfile
from pathlib import Path

import ledger  # local module, plain stdlib itself -- see cmd_set's green guard

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
DEFAULT_QUEUE = REPO / "test" / "quests" / "QUEUE.tsv"

QUEUE_COLUMNS = ["quest_dir", "test_id", "helper_dir", "helper_file", "tier", "status", "owner", "last_failure",
                 "claimed_at", "claim_prev"]
STATUSES = ("todo", "green", "blocked", "content_bug", "claimed")
# A row a batch may claim: anything not green and not already claimed.
CLAIMABLE = ("todo", "blocked", "content_bug")
STALE_CLAIM_HOURS = 24


def utc_now_iso() -> str:
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_iso(text: str):
    """claimed_at -> an aware datetime, or None when empty/unparseable."""
    if not text:
        return None
    try:
        return datetime.datetime.strptime(text, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc)
    except ValueError:
        return None


def claim_age_hours(row: dict):
    when = parse_iso(row.get("claimed_at", ""))
    if when is None:
        return None
    return (datetime.datetime.now(datetime.timezone.utc) - when).total_seconds() / 3600.0


def claim_batch(owner: str) -> str:
    """'mac1-b47@host' -> 'mac1-b47'; an owner with no '@' is its own batch."""
    return owner.split("@", 1)[0]


def claim_row(row: dict, owner: str, now: str | None = None) -> None:
    """Mark `row` claimed by `owner`, remembering what it was. Re-claiming a
    row the same owner already holds keeps its original claim_prev."""
    assert owner, "a claim needs an owner"
    if row.get("status") == "claimed" and row.get("owner") == owner:
        return
    row["claim_prev"] = "%s|%s" % (row.get("status", ""), row.get("owner", ""))
    row["status"] = "claimed"
    row["owner"] = owner
    row["claimed_at"] = now or utc_now_iso()


def release_row(row: dict) -> None:
    """Put a claimed row back to its pre-claim status and owner."""
    assert row.get("status") == "claimed", "release_row on a row that is not claimed"
    prev_status, _, prev_owner = row.get("claim_prev", "").partition("|")
    row["status"] = prev_status or "todo"
    row["owner"] = prev_owner
    row["claimed_at"] = ""
    row["claim_prev"] = ""


def load_rows(path: Path) -> list[dict]:
    with open(path, "r", encoding="utf-8", newline="") as handle:
        rows = list(csv.DictReader(handle, delimiter="\t"))
    for row in rows:
        for col in QUEUE_COLUMNS:
            row.setdefault(col, "")
    return rows


def write_rows(path: Path, rows: list[dict]) -> None:
    """Atomic: a temp file in the SAME directory as `path` (so os.replace()
    is a same-filesystem rename, not a copy), written in full before the
    replace -- a reader never observes a partial file, and a crash between
    the temp write and the replace leaves `path` exactly as it was."""
    fd, tmp_name = tempfile.mkstemp(prefix=".queue-", suffix=".tmp", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="") as handle:
            writer = csv.writer(handle, delimiter="\t", lineterminator="\n")
            writer.writerow(QUEUE_COLUMNS)
            for row in rows:
                writer.writerow([row.get(col, "") for col in QUEUE_COLUMNS])
        os.replace(tmp_name, path)
    except BaseException:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def find_row(rows: list[dict], test_id: str) -> dict | None:
    for row in rows:
        if row.get("test_id") == test_id:
            return row
    return None


def format_row(row: dict) -> str:
    return "\t".join(row.get(col, "") for col in QUEUE_COLUMNS)


def quest_ledger_path(test_id: str) -> Path:
    """build/quest_gate/<test_id>/ledger.tsv -- the fixed location run.py
    writes to and gate.py reads from (gate.py's artefact_dir()), regardless
    of which QUEUE.tsv copy --file points at."""
    return REPO / "build" / "quest_gate" / test_id / "ledger.tsv"


def ledger_clear_of_blocked(ledger_path: Path):
    """(ok, reason) -- reads `ledger_path` exactly the way gate.py does
    (ledger.read(): rows is None, not [], when the file does not exist at
    all; each row's "verdict" column; the trailing SUMMARY row's
    "pass=<n> fail=<m>[ blocked=<k>]" text, gate.py's parse_summary_counts).
    ok is True only when the ledger exists, no row's verdict is BLOCKED,
    and the SUMMARY line carries no blocked= token at all -- phase 1
    (torirs_plugin_drive.c) only ever writes that token when K>0, so ANY
    blocked= token means at least one BLOCKED row, same as gate.py assumes."""
    rows, summary = ledger.read(str(ledger_path))
    if rows is None:
        return False, "no ledger.tsv at %s" % ledger_path
    for row in rows:
        if row["verdict"] == "BLOCKED":
            return False, "%s has a BLOCKED row (%s: %s)" % (
                ledger_path, row["step"], row["detail"])
    if summary is not None and len(summary) >= 6:
        for token in summary[5].split():
            key, _, _ = token.partition("=")
            if key == "blocked":
                return False, "%s SUMMARY row carries a blocked= bucket (%s)" % (
                    ledger_path, summary[5])
    return True, "%s has no BLOCKED row and no blocked= bucket" % ledger_path


def full_run_ledger(ledger_path: Path):
    """(ok, reason): the ledger a green row is graded on is a full run's --
    it exists, it ends in a SUMMARY row, and that row carries no from_leg=
    token (a checkpoint run skipped setup and legs 1..K-1)."""
    rows, summary = ledger.read(str(ledger_path))
    if rows is None:
        return False, "no full-run ledger at %s -- run the whole test first" % ledger_path
    if summary is None:
        return False, "%s has no SUMMARY row -- the run never finished" % ledger_path
    tokens = summary[5].split() if len(summary) > 5 else []
    if any(token.startswith("from_leg=") for token in tokens):
        return False, ("%s is a checkpoint run's ledger (%s) -- a checkpoint run is for "
                       "authoring; grade the full run" % (ledger_path, summary[5]))
    return True, "%s is a full run's ledger" % ledger_path


def cmd_next(args: argparse.Namespace) -> int:
    rows = load_rows(args.file)
    tier = str(args.tier)
    for row in rows:
        if row.get("tier") == tier and row.get("status") == "todo":
            print(format_row(row))
            if args.claim:
                claim_row(row, args.claim)
                write_rows(args.file, rows)
            return 0
    print(f"no todo row at tier {args.tier} in {args.file}", file=sys.stderr)
    return 1


def cmd_set(args: argparse.Namespace) -> int:
    if args.status not in STATUSES:
        print(f"unknown status {args.status!r} -- must be one of: {', '.join(STATUSES)}", file=sys.stderr)
        return 1
    rows = load_rows(args.file)
    row = find_row(rows, args.test_id)
    if row is None:
        print(f"unknown test_id {args.test_id!r} in {args.file}", file=sys.stderr)
        return 1
    if args.status == "green":
        # A green row is graded on a FULL run's ledger (docs/quest_authoring/
        # relay.md "Checkpoints"): build/quest_gate/<id>/ledger.tsv must exist,
        # carry a SUMMARY row, and not be a checkpoint run's (from_leg=K --
        # run.py --from-leg writes <id>.leg<K>/, and stamps its SUMMARY).
        ok, reason = full_run_ledger(quest_ledger_path(args.test_id))
        if not ok:
            print(f"refusing green: {reason}", file=sys.stderr)
            return 1
        # 2026-09-20: six rows sat at green while their files ended on a
        # t.blocked row; green means the gate's green bucket, nothing less.
        # A file can still call t.blocked( behind a guard a real run never
        # reaches (entertheabyss, murder) -- every batch's queue agent has
        # had to bypass this with a direct QUEUE.tsv write for exactly that
        # shape. 2026-09-22: the ledger gate.py itself would score is the
        # tiebreaker instead -- accept when it shows no BLOCKED row and no
        # blocked= bucket, keep refusing when there is no ledger or it does.
        lua = os.path.join(os.path.dirname(os.path.abspath(args.file)), args.test_id + ".lua")
        if os.path.exists(lua) and "t.blocked(" in open(lua, encoding="utf-8").read():
            ledger_path = quest_ledger_path(args.test_id)
            ok, reason = ledger_clear_of_blocked(ledger_path)
            if ok:
                print(f"queue.py: {lua} still calls t.blocked( but its ledger clears it "
                      f"-- accepting green: {reason}", file=sys.stderr)
            else:
                print(f"refusing green: {lua} still calls t.blocked( and its ledger does "
                      f"not clear it -- {reason}", file=sys.stderr)
                return 1
    if row.get("status") == "claimed" and args.owner is not None \
            and claim_batch(row.get("owner", "")) != claim_batch(args.owner):
        print(f"queue.py: warning: {args.test_id} is claimed by {row.get('owner')} since "
              f"{row.get('claimed_at')} -- overwriting it as {args.owner}", file=sys.stderr)
    if args.status == "claimed":
        if not args.owner:
            print("refusing --status claimed without --owner <batch>@<host>", file=sys.stderr)
            return 1
        claim_row(row, args.owner)
    else:
        row["status"] = args.status
        row["claimed_at"] = ""
        row["claim_prev"] = ""
        if args.owner is not None:
            row["owner"] = args.owner
    if args.failure is not None:
        row["last_failure"] = args.failure
    write_rows(args.file, rows)
    print(format_row(row))
    return 0


def cmd_show(args: argparse.Namespace) -> int:
    rows = load_rows(args.file)
    row = find_row(rows, args.test_id)
    if row is None:
        print(f"unknown test_id {args.test_id!r} in {args.file}", file=sys.stderr)
        return 1
    for col in QUEUE_COLUMNS:
        print(f"{col}: {row.get(col, '')}")
    return 0


def _tier_sort_key(tier: str):
    return (0, int(tier)) if tier.isdigit() else (1, tier)


def cmd_summary(args: argparse.Namespace) -> int:
    rows = load_rows(args.file)
    counts: dict[tuple[str, str], int] = {}
    tiers: set[str] = set()
    extra_statuses: list[str] = []
    for row in rows:
        tier = row.get("tier") or "?"
        status = row.get("status") or "?"
        tiers.add(tier)
        if status not in STATUSES and status not in extra_statuses:
            extra_statuses.append(status)
        counts[(tier, status)] = counts.get((tier, status), 0) + 1

    status_order = list(STATUSES) + sorted(extra_statuses)
    # Column width is the longest status name plus a mandatory one-space gap
    # -- a fixed 12 ran two columns together with no visible seam whenever a
    # status name (e.g. "claimed/matt") was exactly 12 characters wide.
    col_w = max(len(s) for s in status_order) + 1 if status_order else 1
    header = "tier".ljust(6) + "".join(s.rjust(col_w) for s in status_order) + "total".rjust(8)
    print(header)
    print("-" * len(header))

    grand_by_status = {s: 0 for s in status_order}
    grand_total = 0
    for tier in sorted(tiers, key=_tier_sort_key):
        row_total = 0
        cells = []
        for status in status_order:
            n = counts.get((tier, status), 0)
            row_total += n
            grand_by_status[status] += n
            cells.append(str(n).rjust(col_w))
        grand_total += row_total
        print(tier.ljust(6) + "".join(cells) + str(row_total).rjust(8))

    print("-" * len(header))
    totals_line = "TOTAL".ljust(6) + "".join(
        str(grand_by_status[s]).rjust(col_w) for s in status_order
    ) + str(grand_total).rjust(8)
    print(totals_line)

    claimed = [row for row in rows if row.get("status") == "claimed"]
    if claimed:
        print()
        print("claimed rows (owner, claimed_at, age):")
        for row in claimed:
            age = claim_age_hours(row)
            age_text = "age ?" if age is None else "%.1f h" % age
            stale = "  STALE (> %d h: releasable by anyone, docs/archive/2026-10/QUEST_ORCHESTRATOR.md)" % STALE_CLAIM_HOURS \
                if age is not None and age > STALE_CLAIM_HOURS else ""
            print("  %-22s tier %-3s %-28s %s  %s%s" % (
                row.get("test_id"), row.get("tier"), row.get("owner"), row.get("claimed_at"), age_text, stale))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file", type=Path, default=DEFAULT_QUEUE, help="QUEUE.tsv path (default: the real queue)")
    sub = ap.add_subparsers(dest="command", required=True)

    p_next = sub.add_parser("next", help="print the first todo row of a tier")
    p_next.add_argument("--tier", type=int, required=True)
    p_next.add_argument("--claim", metavar="OWNER", help="mark the row claimed by OWNER in this file only (claim.py claims across machines)")
    p_next.set_defaults(func=cmd_next)

    p_set = sub.add_parser("set", help="set a row's status (and optionally owner/last_failure)")
    p_set.add_argument("test_id")
    p_set.add_argument("--status", required=True, choices=STATUSES)
    p_set.add_argument("--failure", help="last_failure text")
    p_set.add_argument("--owner")
    p_set.set_defaults(func=cmd_set)

    p_show = sub.add_parser("show", help="print one row, one column per line")
    p_show.add_argument("test_id")
    p_show.set_defaults(func=cmd_show)

    p_summary = sub.add_parser("summary", help="counts per tier x status")
    p_summary.set_defaults(func=cmd_summary)

    args = ap.parse_args()
    if not args.file.is_file():
        print(f"no such file: {args.file}", file=sys.stderr)
        return 1
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
