set -e
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
cd ~/mi-pk10
git fetch -q $W claude/maped-redesign-pk10
git reset -q --hard FETCH_HEAD
git log --oneline -1
