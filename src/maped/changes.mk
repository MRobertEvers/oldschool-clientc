# The changed set (torirsmaped/torirs_maped_watch_set.h): which content files
# changed since a session's current generation -- the editor server's saves
# and the watcher's events -- so a Submit's build is told what to read instead
# of walking the tree (src/devstore/devstore.h, the development store).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR and CFLAGS exist: rule lines here name no such variable, recipes
# use them freely.
# torirsmaped/torirs_maped_watch_set.c is compiled INTO torirsmaped/torirs_maped.c
# (every link of the editor server carries it), and alone into its test.
# The delta, the build service's texts (src/maped/devstore.mk, expanded late).
MAPED_SERVER_SRCS += $(DEVSTORE_CODEC_SRCS)
# The client compiles torirs_maped.c too (the embedded editor server); it gets
# the codec with the server core when EMBED_SERVER=1, and here otherwise.
ifneq ($(EMBED_SERVER),1)
MAPED_CLIENT_SRCS += $(DEVSTORE_CODEC_SRCS)
endif

.PHONY: test-maped-changeset
test-maped-changeset:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/maped_changeset_test torirsmaped/torirs_maped_watch_set.c \
		torirsmaped/test/changeset_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/maped_changeset_test

# A running world's view of a development store's deltas
# (torirsserver/torirs_server_servcache_delta.c): the session folder of a
# generation's half; delta(from+1)..delta(to) composed from the files the
# store writes (added then removed is nothing, a change twice is once, a
# restart of any generation between is kept); a missing delta is refused.
.PHONY: test-servcache-delta
test-servcache-delta:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/servcache_delta_test torirsserver/torirs_server_servcache_delta.c \
		$(DEVSTORE_CODEC_SRCS) torirsserver/test/servcache_delta_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/servcache_delta
	mkdir -p $(OBJ_DIR)/tmp/servcache_delta
	./$(OBJ_DIR)/servcache_delta_test $(abspath $(OBJ_DIR)/tmp/servcache_delta)
