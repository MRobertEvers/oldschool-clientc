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
