# zlib 1.3.1, deflate only

Unmodified files from the zlib 1.3.1 release tarball
(github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz,
sha256 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23):
adler32.c crc32.c crc32.h deflate.c deflate.h gzguts.h trees.c trees.h zconf.h
zlib.h zutil.c zutil.h, with LICENSE and README.

Why: `3rd/rscache/src/container_exact.c` must compress a cache group the way
Jagex's packer did (java.util.zip, i.e. zlib level 6). miniz's tdefl produces
valid deflate but different bytes. Only the offline tools and the rscache tests
link this, built with -DZ_PREFIX so every symbol is z_* and cannot meet miniz's
zlib-compatible names.
