# The organize mapping of osrs1 (the 2013 cache)

Read by `tools/organize_apply.py resolve --rev osrs1 --mapping tools/organize_data/osrs1`.
Every osrs1 record whose internal name osrs243 also has takes osrs243's home (folder and file
name) under `server/scripts/osrs1/` (rules_unpack.tsv, rule `osrs243_namesake`); the rest by the
evidence rules (tools/organize_unpack.py build --rev osrs1 --namesake ../resolved.tsv), LostCity's
table files, the empty/unused ruling (rules_unused.tsv, unused_home.tsv), and the classifiers'
answers (answers/0700-0772, the batches of `build`). taxonomy.md declares osrs243's folders.
