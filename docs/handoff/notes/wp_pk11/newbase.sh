S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
M=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
cd ~/mi-pk11/OSRS-Content
git fetch -q $M/.git/modules/OSRS-Content claude/maped-redesign && git rev-parse FETCH_HEAD
git worktree remove --force ~/mi-pk11/build/org_base 2>/dev/null
[ -d ~/mi-pk11/build/cbase2 ] || git worktree add -q --detach ~/mi-pk11/build/cbase2 fe3c716402
cd ~/mi-pk11-basecode && git fetch -q $M claude/maped-redesign && git checkout -q --detach f551c9d039 && git log --oneline -1
ls -la ~/mi-pk11 | grep "cache\." ; ls -la ~/mi-pk11-basecode | grep "cache\."; df -h ~ | tail -1; du -sh ~/mi-pk11/build ~/mi-pk11 2>/dev/null
