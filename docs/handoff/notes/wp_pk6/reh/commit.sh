# commit.sh: the rehearsal content commits of part 3 step 5 (local branch rehearsal/content only)
set -u
cd $HOME/mi-pk6/OSRS-Content
git add -A osrs-content
git commit -q -m "Rehearsal: every record in its home; the dumps empty (pk6, docs/ORGANIZE.md part 3)" && git log --oneline -1
echo 'osrs-content/server/scripts/*/_unpack/' >> .gitignore
git -C osrs-content rm -r --cached --quiet server/scripts/osrs243/_unpack server/scripts/osrs1/_unpack
git add .gitignore
git commit -q -m "Rehearsal: _unpack out of git (the raw dumps are not kept)" && git log --oneline -1
git ls-files | grep -c _unpack
