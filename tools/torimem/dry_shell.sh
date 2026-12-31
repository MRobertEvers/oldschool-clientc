#!/bin/sh
# The SHELL check_links.py hands `make -n`, so that a dry run runs nothing.
#
# `make -n` prints a recipe instead of running it, except a line that names
# $(MAKE): that one it prints AND runs, whatever else is on it, trusting the
# make it starts to be dry too. `python3 check_unit_tests.py --make "$(MAKE)"`
# is such a line, and one run of the check built and ran the whole unit list at
# -j8 (2026-12-27).
#
# So of those lines only a plain sub-make goes on: its -n and this SHELL reach
# it, and what it prints is what the check reads. Nothing else is run. make
# also comes here for $(shell ...), which has to answer: its stdout is a pipe,
# a recipe line's is make's own, which check_links.py points at a file (the
# same test as tools/test_build/shell.sh).
[ "$1" = "-c" ] && shift
if [ -p /dev/stdout ]; then
    exec /bin/sh -c "$1"
fi
case "$1" in
*[\;\&\|\<\>\`\$\(\)]*) exit 0 ;;
esac
first=${1%% *}
case "${first##*/}" in
make | gmake) exec /bin/sh -c "$1" ;;
esac
exit 0
