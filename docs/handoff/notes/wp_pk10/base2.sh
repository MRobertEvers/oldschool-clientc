set -e
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
rm -rf ~/mi-pk10/build/keep/base ~/mi-pk10/build/keep/n2 ~/mi-pk10/build/keep/sem_*
cd ~/mi-pk10b && git fetch -q $W claude/maped-redesign && git checkout -q --detach FETCH_HEAD && git log --oneline -1
cd ~/mi-pk10/OSRS-Content && git checkout -q --detach fe3c716402 && git log --oneline -1
set +e
bash $S/build.sh base2 ~/mi-pk10b build_mipk10b
cd ~/mi-pk10/OSRS-Content && git checkout -q pk10b && git log --oneline -1
bash $S/accept.sh n3
