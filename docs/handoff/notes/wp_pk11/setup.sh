set -e
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
df -h ~ | tail -1
ls ~
if [ ! -d ~/mi-pk11 ]; then
git -c core.autocrlf=false clone -q --shared --no-checkout $W ~/mi-pk11
git -C ~/mi-pk11 checkout -q -b claude/maped-redesign-pk11 656c360414
git -c core.autocrlf=false clone -q --shared --no-checkout $W/.git/modules/OSRS-Content ~/mi-pk11/OSRS-Content
git -C ~/mi-pk11/OSRS-Content checkout -q -b claude/maped-redesign-pk11 3c20ae2bfa
fi
ls ~/mi-pk/ ~/mi-pk6 2>/dev/null | head -30
ls -la ~/mi-pk6/cache.osrs243 ~/mi-pk6/cache.osrs1 ~/mi-pk/cache.osrs1 2>&1 | head
