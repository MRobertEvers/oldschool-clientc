# sync.sh (run from Git Bash): the Windows worktree's changes vs 656c360414 (committed or not; deletions too) into WSL ~/mi-pk9.
P=/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk9
cd /c/Users/mrobe/Documents/git_repos/occ-maped-pk6
{ git diff --name-status --no-renames 656c360414 -- . ':!OSRS-Content'; git ls-files --others --exclude-standard -- tools docs | sed 's/^/A\t/'; } > $P/sync.list
wsl -e bash -c '
W=/mnt/c/Users/mrobe/Documents/git_repos/occ-maped-pk6
while IFS=$(printf "\t") read st f; do
  case $st in D) rm -f $HOME/mi-pk9/$f;; *) mkdir -p $(dirname $HOME/mi-pk9/$f); cp $W/$f $HOME/mi-pk9/$f; case $f in *.png|*.bin|*.dat*) ;; *) sed -i "s/\r$//" $HOME/mi-pk9/$f;; esac;; esac
done < /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk9/sync.list
cd $HOME/mi-pk9; echo "sync: $(git status --short | grep -v "^??" | wc -l) changed/deleted, $(git status --short | grep "^??" | wc -l) untracked"'
