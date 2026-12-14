# The development store (src/devstore/devstore.h): a map-editor session's
# generations, read through the dat2 reader, and the build service's texts.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, OBJS and the content paths are defined: rule lines here name
# no such variable (it would expand empty), recipes use them freely.

# The codec half, which needs nothing but libc: what the editor server, the
# game server and the clients link to read deltas, answers and verdicts.
DEVSTORE_CODEC_SRCS = devstore/devstore.c
# Everything that reads a generation folder's indexes (links rscache).
DEVSTORE_READ_SRCS = devstore/devstore.c devstore/devstore_read.c

# The delta, the request / cancel / answer and the verdict round-tripped and
# refused (cut short, an unknown line, an unknown flag), the session paths,
# the current generation and a generation folder's number. No cache, no tree.
.PHONY: test-devstore-codec
test-devstore-codec:
	mkdir -p $(OBJ_DIR)
	rm -rf $(OBJ_DIR)/tmp/devstore_codec
	mkdir -p $(OBJ_DIR)/tmp
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/devstore_codec_test $(DEVSTORE_CODEC_SRCS) \
		devstore/test/devstore_codec_test.c
	./$(OBJ_DIR)/devstore_codec_test $(OBJ_DIR)/tmp/devstore_codec

# The store over a small synthetic cache (no tree, no real cache): a
# generation read through the ordinary dat2 reader against its base,
# materialize byte-identical to the same cache written from nothing, a
# published generation never modified, two sessions on one base, a crash
# mid-write leaving the previous generation current.
DEVSTORE_RSCACHE_OBJS = rscache_unity.o bzip.o bzip_encode.o miniz.o xteas.o
.PHONY: test-devstore-store
test-devstore-store:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(addprefix $(OBJ_DIR)/,$(DEVSTORE_RSCACHE_OBJS))
	rm -rf $(OBJ_DIR)/tmp/devstore_store
	mkdir -p $(OBJ_DIR)/tmp
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/devstore_store_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		$(DEVSTORE_READ_SRCS) devstore/devstore_write.c devstore/test/devstore_store_test.c \
		$(addprefix $(OBJ_DIR)/,$(DEVSTORE_RSCACHE_OBJS)) $(LDFLAGS) $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/devstore_store_test$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/tmp/devstore_store
