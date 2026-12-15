# sync.sh: bring ~/mi-pk to the tip of claude/maped-redesign-pk8 (committed state; reverts uncommitted files there)
set -eu
cd ~/mi-pk
git fetch -q /mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc claude/maped-redesign-pk8
git checkout -q -f FETCH_HEAD
git log --oneline -1
