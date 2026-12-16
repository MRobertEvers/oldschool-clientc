cd ~/mi-pk11/OSRS-Content
git ls-files --others --exclude-standard | sed -E 's#/[^/]+$##' | sort | uniq -c
echo "non-.pack untracked:"; git ls-files --others --exclude-standard | grep -v '\.pack$'
