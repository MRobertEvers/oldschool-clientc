# run on Windows: list the worktree's changed files, then sync WSL
S="C:/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk8"
cd C:/Users/mrobe/Documents/git_repos/occ-maped-pk5
git -c core.quotepath=off status --porcelain=v1 --untracked-files=all | grep -v " OSRS-Content$" | grep -v "^?? --help/" | sed 's/^...//' > "$S/changed.txt"
wsl -e bash -lc "bash /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk8/wsync.sh"
