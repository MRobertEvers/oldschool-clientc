#!/usr/bin/env bash
# Git Bash equivalent of make.ps1: repo MinGW toolchain first on PATH, then
# mingw32-make -C src CC=gcc <args>. ONE target per invocation.
#   REPO=/c/.../occ-maped wmake.sh -j16 PLATFORM_OBJ_BASE=build_mapedint test-ssc
# Times the run and prints "wmake: <args> rc=N in Ns" at the end.
REPO="${REPO:-/c/Users/mrobe/Documents/git_repos/occ-maped}"
TC="$REPO/toolchains/mingw64/bin"
[ -x "$TC/mingw32-make.exe" ] || { echo "wmake: no toolchain at $TC (run .\\make.ps1 --version once)"; exit 2; }
export PATH="$TC:/usr/bin:$PATH"
start=$(date +%s)
# LTO_CACHE_LINK= : the default wraps LTO links in `sh tools/lto_link_quiet.sh`;
# mingw32-make hands that line to MSYS sh as argv, the MSYS runtime EXPANDS the
# @link_objs.rsp argument, and sh then cannot exec gcc ("Argument list too
# long") once the object paths pass 32 KB -- which a private objdir name longer
# than build_win64 does. Empty = make execs gcc directly; @rsp stays one arg.
cd "$REPO" && mingw32-make -C src CC=gcc LTO_CACHE_LINK= "$@"
rc=$?
echo "wmake: $* rc=$rc in $(( $(date +%s) - start ))s"
exit $rc
