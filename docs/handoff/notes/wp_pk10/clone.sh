set -e
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
cd ~
if [ ! -d ~/mi-pk10 ]; then
git -c core.autocrlf=false clone -q --shared --no-checkout $W ~/mi-pk10
git -C ~/mi-pk10 checkout -q -b claude/maped-redesign-pk10 656c360414
git -c core.autocrlf=false clone -q --shared --no-checkout $W/.git/modules/OSRS-Content ~/mi-pk10/OSRS-Content
git -C ~/mi-pk10/OSRS-Content checkout -q -b pk10 3c20ae2bfa
fi
ls -la ~/mi-pk/cache.osrs243 ~/mi-pk/cache.osrs1 2>&1 | head
df -h ~ | tail -1
du -sh ~/mi-* 2>/dev/null
