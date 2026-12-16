W=/mnt/c/Users/mrobe/Documents/git_repos/occ-maped-pk12
cp $W/tools/content_layout.py $W/tools/scripts_move.py ~/mi-pk12/tools/
cd ~/mi-pk12; rm -rf /tmp/pk12plan
time python3 tools/scripts_move.py plan --content OSRS-Content/osrs-content --repo . --out /tmp/pk12plan
wc -l /tmp/pk12plan/*
