# wsync.sh: sync.sh (committed tip) + the files listed in changed.txt (written by wsync_win.sh) copied in with LF endings
set -eu
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk7
W=/mnt/c/Users/mrobe/Documents/git_repos/occ-maped-pk5
bash $S/sync.sh
cd ~/mi-pk
while read f; do
  [ -n "$f" ] || continue
  if [ -f "$W/$f" ]; then mkdir -p "$(dirname "$f")"; sed 's/\r$//' "$W/$f" > "$f"; case "$f" in *.sh|*.py) chmod +x "$f";; esac; echo "copied $f"; else rm -f "$f"; echo "removed $f"; fi
done < $S/changed.txt
