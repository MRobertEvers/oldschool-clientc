cd ~/mi-pk11/OSRS-Content
git status --porcelain | awk '{print $1}' | sort | uniq -c
git status --porcelain | grep '^??' | awk '{print $2}' | sed -E 's#/[^/]+$##' | sort | uniq -c
git status --porcelain | grep -v '^??' | awk '{print $2}' | sed -E 's#/[^/]+$##' | sort | uniq -c | sort -rn | head -20
