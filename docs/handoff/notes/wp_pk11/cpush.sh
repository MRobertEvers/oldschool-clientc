cd ~/mi-pk11/OSRS-Content
git status --porcelain | wc -l
git show --stat --format=%s HEAD~1 | tail -1
M=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc/.git/modules/OSRS-Content
ls -d $M >/dev/null && git push -q $M HEAD:refs/heads/transfer/pk11-content && git --git-dir=$M rev-parse refs/heads/transfer/pk11-content
