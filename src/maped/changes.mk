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
# The devstore codec is compiled INTO torirsmaped/torirs_maped.c as well (an
# #include), except in a client with the embedded game server, whose server
# core links it.

.PHONY: test-maped-changeset
test-maped-changeset:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/maped_changeset_test $(TORIMEM_SRCS) torirsmaped/torirs_maped_watch_set.c \
		torirsmaped/test/changeset_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/maped_changeset
	mkdir -p $(OBJ_DIR)/tmp
	./$(OBJ_DIR)/maped_changeset_test $(abspath $(OBJ_DIR)/tmp/maped_changeset)

# A running world's view of a development store's deltas
# (torirsserver/torirs_server_servcache_delta.c): the session folder of a
# generation's half; delta(from+1)..delta(to) composed from the files the
# store writes (added then removed is nothing, a change twice is once, a
# restart of any generation between is kept); a missing delta is refused.
.PHONY: test-servcache-delta
test-servcache-delta:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/servcache_delta_test $(TORIMEM_SRCS) torirsserver/torirs_server_servcache_delta.c \
		$(DEVSTORE_CODEC_SRCS) torirsserver/test/servcache_delta_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/servcache_delta
	mkdir -p $(OBJ_DIR)/tmp/servcache_delta
	./$(OBJ_DIR)/servcache_delta_test $(abspath $(OBJ_DIR)/tmp/servcache_delta)

# A script table derived from the running one at the ids a reload's delta
# lists (serverscript/ssvm_provider.h SSVM_ProviderDerive): equal to one loaded
# from nothing, unchanged bodies shared, every body freed once whichever table
# goes first (under the address sanitizer where the compiler has one).
SS_DERIVE_SANITIZE := $(if $(filter Linux,$(shell uname -s 2>/dev/null)),-fsanitize=address -fno-omit-frame-pointer)
.PHONY: test-ss-derive
test-ss-derive:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -flto%,$(CFLAGS)) -UNDEBUG $(SS_DERIVE_SANITIZE) -o $(OBJ_DIR)/ss_derive_test $(TORIMEM_SRCS) \
		$(SS_SRCS) serverscript/test/ss_derive_test.c -lm $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/ss_derive_test
