# wmake.sh ARGS: mingw32-make -C src in occ-maped-pk5 with the integration worktree's toolchain (read only) on PATH
TC=/c/Users/mrobe/Documents/git_repos/occ-maped/toolchains/mingw64/bin
export PATH="$TC:/usr/bin:$PATH"
start=$(date +%s)
cd /c/Users/mrobe/Documents/git_repos/occ-maped-pk5 && mingw32-make -C src CC=gcc LTO_CACHE_LINK= "$@"
rc=$?
echo "wmake: $* rc=$rc in $(( $(date +%s) - start ))s"
exit $rc
