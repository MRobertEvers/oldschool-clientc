# commit.sh: the rehearsal content commits of part 3 step 5 (local branch rehearsal/content only)
set -u
cd $HOME/mi-pk6/OSRS-Content
git add -A osrs-content
git commit -q -m "Rehearsal: every record in its home; the dumps empty (pk6, docs/ORGANIZE.md part 3)" && git log --oneline -1
echo 'osrs-content/scripts/_unpack/*/' >> .gitignore
git -C osrs-content rm -r --cached --quiet scripts/_unpack/osrs243 scripts/_unpack/osrs1
git add .gitignore
git commit -q -m "Rehearsal: _unpack out of git (the raw dumps are not kept)" && git log --oneline -1
git ls-files | grep -c _unpack
