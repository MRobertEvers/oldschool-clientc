# Reconcile data: the reviewed decisions over the classifiers' answers

What is here is DATA, read by the tools that are kept:

| file | read by | what |
|---|---|---|
| `overrides.tsv`, `overrides2.tsv`, `overrides3.tsv`, `overrides4.tsv` | `tools/organize_apply.py resolve` | rounds 1-4 of reviewed overrides over the answers (batches 0001-0040, 0041-0050, 0051-0499, 0500 on) |
| `folders*.tsv` | `tools/organize_apply.py resolve` | the folders each round declared |
| `area_spellings.tsv` | `tools/organize_apply.py resolve`, `tools/organize_folders.py --spellings` | an old folder spelling and its canonical folder |
| `stem_rulings*.tsv` | `tools/organize_records.py` (`stem_rulings.tsv`) | name-stem rulings; rounds 2-4 are the record of the later reviews |
| `REVIEW.md`, `REVIEW2.md`, `REVIEW3.md` | people | what each round changed and why |

The Python scripts that produced these rounds (`build*.py`, `check.py`, `fam*.py`, ...) read
evidence and batches from the reviewer's scratch folder, which is not in the repository. They
were a record of what was run, not something anyone could run again, and they are deleted
(docs/ORGANIZE.md, "State now"). To change a decision, edit the TSV row and re-run
`tools/organize_apply.py resolve` (docs/ORGANIZE.md part 1); the round's REVIEW file says what
the round decided.
