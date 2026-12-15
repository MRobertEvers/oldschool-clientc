set -e
cd ~/mi-pk10
[ -d ~/mi-pk10b ] || git worktree add -q --detach ~/mi-pk10b 656c360414
cd ~/mi-pk10b; ln -sfn ~/mi-pk10/OSRS-Content OSRS-Content 2>/dev/null || true
ls -la ~/mi-pk10b | grep -E "OSRS|cache" ; ln -sfn ~/mi-pk10/cache.osrs243 cache.osrs243; ln -sfn ~/mi-pk10/cache.osrs1 cache.osrs1
git -C ~/mi-pk10/OSRS-Content log --oneline -1
