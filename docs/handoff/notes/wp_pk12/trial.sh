# A moved copy of the content tree (and of the code's text) to look at: ~/pk12trial/{content,repo}
set -e
W=/mnt/c/Users/mrobe/Documents/git_repos/occ-maped-pk12
cp $W/tools/content_layout.py $W/tools/scripts_move.py $W/tools/test_scripts_move.py ~/mi-pk12/tools/
rm -rf ~/pk12trial; mkdir -p ~/pk12trial
git -C ~/mi-pk12/OSRS-Content worktree prune
git -C ~/mi-pk12/OSRS-Content worktree add -q --detach ~/pk12trial/content HEAD
git -C ~/mi-pk12 worktree prune
git -C ~/mi-pk12 worktree add -q --detach ~/pk12trial/repo HEAD
cp $W/tools/content_layout.py $W/tools/scripts_move.py ~/pk12trial/repo/tools/
cd ~/pk12trial/repo
C=~/pk12trial/content/osrs-content
time python3 tools/scripts_move.py plan --content $C --repo . --out ~/pk12trial/plan | head -1
time python3 tools/scripts_move.py apply --content $C --repo . --plan ~/pk12trial/plan
python3 tools/scripts_move.py plan --content $C --repo . --out ~/pk12trial/plan2 | head -60
ls $C; find $C/server 2>/dev/null | head
head -4 ~/pk12trial/plan2/refs.tsv
