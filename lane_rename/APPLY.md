# Applying the lane -> session rename (package ln)

Files (all in this folder; nothing lives in the repo):
- `ln_rename.py`        the script (mapping, allow list, final check)
- `ln_followups.patch`  the hand-written follow-ups, applied AFTER the script
- `allow_other.tsv`     the non-editor /lane/i lines the proof tree had (path, line)
- `seen_renamed.tsv`    the lines the proof renamed (so new ones are listed for review)
- `MAPPING.md`          the approved mapping

## The command (on the merged head, clean tree, repo root; Windows or WSL)

    S=<this folder>            # e.g. /mnt/c/Users/mrobe/AppData/Local/Temp/claude/.../impl/wp_ln
    python3 $S/ln_rename.py . --apply             # rewrites files, git mv's three; prints the table, then the check
    git apply --3way $S/ln_followups.patch        # accounts.ini [lane] reader + test, AGENT_API.md, QUEST_TUTORIAL.md note
    python3 $S/ln_rename.py . --check             # the final check (add --all to list every remaining match)
    git add -u                                    # the renames are already staged by git mv

Exit codes of --apply / --check: 0 clean; 1 UNEXPECTED (a rule missed an editor-side
lane: fix the rule, `git checkout . && git reset --hard`, run again); 3 NEW only (lines
outside the allow list: decide each, below). A dry run is the same command without
--apply.

## Expected output (proved on d2 tip 42b77fb879; Windows and WSL identical)

    -- totals --
    code                502     (the struct's variable `lane` -> `setup` in code)
    code-in-comment      12     (`lane->x` named in comments)
    file                  3     (editor_lanerecs.{c,h}, maped/lane-records.mk)
    ident               539
    phrase              148     ($dir/lane 90, Restart lane 33, make targets 18, ...)
    prose               593     (lane 587, lanes 4, Lane 1, LANE 1 -> session...)
    files changed: 93
    mapping entries not found in this tree (reported, not an error): none
    ... the expected remaining list by group (KEEP: <reason> / OTHER: <group> / U unrelated) ...
     19838  total expected            (after the patch; 19829 before it)
    NEW (outside the allow list, for a decision): 0
    UNEXPECTED (a rule missed it): 0

`git apply` of the patch: 6 files, +92 -12 (accounts.c/acctsave.{c,h}: [lane] read as
[session], dropped on the next write; accounts_test.c: +5 checks; AGENT_API.md: the session
folder; QUEST_TUTORIAL.md: a one-line note).

## On the merged head, expect and handle

- `mapping entries not found`: an identifier d2/d3/pl removed. Informational.
- `RENAMED-NEW <file>: <line>`: a line in the editor's files that the proof tree did not
  have and the scope rules renamed. Read them; if one is another sense of lane, add a KEEP
  line for it in ln_rename.py and re-run from a clean tree.
- `NEW <file>:<n>: [group] <line>`: a /lane/i line outside the editor's files that the proof
  tree did not have (d2/d3/pl wrote it). Decide each: another sense -> nothing to do (then
  `--check --write-allow` records the decision); the editor's lane -> add a PROSE_LINES entry
  (path, line regex) and re-run from a clean tree.
- The patch: if a hunk no longer applies, `--3way` merges it (its blobs are in the shared
  object store); the reader is one call in acct_registry_load and one function in
  torirs_maped_acctsave.c.

## Proof

Branch claude/maped-redesign-ln (proof only, never merge): bd4bae3c45 = the script's output on
42b77fb879, c50f089605 = the patch (ln_followups.patch is `git diff bd4bae3c45 c50f089605`).

## Then

    make -C src PLATFORM_OBJ_BASE=<obj> check-maped           # WSL: same targets/checks as before, +5 checks (accounts)
    Windows: torirs all, torirsmaped, torirsmapedctl, torirsserver, torirspack, sscompile, js5-server

Old spellings kept on purpose (allow list, reason beside each in ln_rename.py KEEP):
the default play password `lane<port>run`; the stored id `file.restart_lane`; the scene
`lane` segment reader; `[editor:boot] lane=` / `torirsmaped --lane` / deploy `--lane`
refusals; accounts.ini `[lane]` read side; retired wire numbers; history docs.
Broken on purpose (no alias): make targets maped-lane-seed / maped-lane-packs (now
maped-live-seed / maped-live-packs; every caller updated by the script).
