cd ~/mi-pk11
ln -sfn ~/mi-pk/cache.osrs243 cache.osrs243; ln -sfn ~/mi-pk/cache.osrs1 cache.osrs1
git log --oneline -1; git -C OSRS-Content log --oneline -1
C=OSRS-Content/osrs-content
ls $C
echo "== configs/"; find $C/configs -maxdepth 1 | sort
for d in $C/configs/*/; do echo "== $d"; ls -la $d | awk '{print $5, $9}' | head -80; done
