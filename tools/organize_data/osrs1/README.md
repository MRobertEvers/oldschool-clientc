# The organize mapping of osrs1 (the 2013 cache)

Read by `tools/organize_apply.py resolve --rev osrs1 --mapping tools/organize_data/osrs1`.
Every osrs1 record whose internal name osrs243 also has takes osrs243's home (folder and file
name) under `scripts/<feature>/osrs1/` (rules_unpack.tsv, rule `osrs243_namesake`); the rest by the
evidence rules (tools/organize_unpack.py build --rev osrs1 --namesake ../resolved.tsv), LostCity's
table files, the empty/unused ruling (rules_unused.tsv, unused_home.tsv), and the classifiers'
answers (answers/0700-0772, the batches of `build`). taxonomy.md declares osrs243's folders.

answers/0700-0772: the classifiers' answers WITHOUT the held-out rows (those are records the
namesake rule homes; an answer would override it). reconcile/overrides4.tsv (856 lines; the
script that wrote it read scratch evidence and is not kept): U = the owner's empty/unused ruling for answered records with no
placement, no user, no display name, answered low (139); N = a file name an agent made up from
neighbours becomes the folder's own file (717). resolved.tsv: 59,025 records, 0 in _unpack.

How good the classifier-placed homes are: see docs/ORGANIZE.md, "How far to trust osrs1's
homes". In short, an unnamed osrs1 record a classifier placed is a best guess (about 74% of
held-out answers agreed with the rule that knew better, and fewer for unnamed records).
