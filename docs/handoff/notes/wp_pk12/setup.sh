set -e
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
git -c core.autocrlf=false clone -q --shared --no-checkout $W ~/mi-pk12
git -C ~/mi-pk12 checkout -q claude/maped-redesign-pk12
git -c core.autocrlf=false clone -q --shared --no-checkout $W/.git/modules/OSRS-Content ~/mi-pk12/OSRS-Content
git -C ~/mi-pk12/OSRS-Content checkout -q fe3c71640215e5860487d87af4e8026a7f7b9645
ls -la ~/mi-pk11/ | grep cache
git -C ~/mi-pk12 log --oneline -1; git -C ~/mi-pk12/OSRS-Content log --oneline -3
git -C ~/mi-pk12 status --short | head
