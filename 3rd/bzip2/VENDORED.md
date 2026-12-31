# bzip2 1.0.8 (libbz2)

Unmodified files from the bzip2 1.0.8 release (bzip2_1.0.8.orig.tar.gz,
sha256 ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269, the
same bytes as sourceware.org's bzip2-1.0.8.tar.gz): blocksort.c bzlib.c bzlib.h
bzlib_private.h compress.c crctable.c decompress.c huffman.c randtable.c, with
LICENSE and README.

Why: `3rd/rscache/src/container_exact.c` must compress a cache group the way
Jagex's packer did (libbz2 output, block size 1). `3rd/bzip/bzip_encode.c` is a
valid encoder with a different block sort and table selection (EXCEPTIONS.md
A1). Only the offline tools and the rscache tests link this, built with
-DBZ_NO_STDIO; container_exact.c supplies bz_internal_error.
