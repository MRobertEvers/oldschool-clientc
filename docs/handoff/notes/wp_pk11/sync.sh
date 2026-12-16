# sync.sh: bring ~/mi-pk11 to the Windows branch head (commit there first)
set -e
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
cd ~/mi-pk11
git fetch -q $W claude/maped-redesign-pk11
git checkout -q --detach FETCH_HEAD
git log --oneline -1
