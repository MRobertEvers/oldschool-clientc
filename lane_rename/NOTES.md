# wp_ln notes

- Worktree occ-maped-ln, branch claude/maped-redesign-ln from d2 tip 42b77fb879. WSL clone ~/mi-ln.
- Step 1: MAPPING.md, approved by main (rulings in APPLY.md; make targets broken, no alias;
  QUEST_TUTORIAL note; allow list with reasons; NEW lines printed for a decision).
- Script ln_rename.py; patch ln_followups.patch; APPLY.md.
- Baseline WSL check-maped at 42b77fb879: 115 targets, 113 pass, 2 UNEXPECTED (test-editor-views-web,
  test-chrome-widgets), 50773 checks (results_before.tsv, check_before.log).
- Bug found and fixed in the script: a KEEP line suppressed identifier renames on it
  (EDITOR_HK_FILE_RESTART_LANE on the file.restart_lane line; `lane->game_port` on the password line).
  KEEP now keeps only words; identifiers, make targets and code `lane` are renamed on it.
- Proof commit (not for merge): a147ac0757 on claude/maped-redesign-ln.
- Running: WSL proof (wsl_proof.sh -> wsl_proof.log), Windows builds (wbuild.sh -> w_*.log).
- PROOF DONE. Branch claude/maped-redesign-ln: bd4bae3c45 (script output) + c50f089605 (patch) on 42b77fb879; proof only.
  Windows (bln): sscompile, js5-server, torirsmaped, torirsmapedctl, torirsserver, torirspack, client all: rc=0 (objdir deleted after).
  WSL check-maped: before 113/115 pass, 50773 checks; script only identical; after patch 50778 (+5 accounts checks in
  test-torirsmaped-daemon). The 2 UNEXPECTED (test-editor-views-web, test-chrome-widgets) fail at baseline too.
  Fresh WSL checkout: script+patch tree == Windows proof (0 diff lines); script again: files changed 0.
