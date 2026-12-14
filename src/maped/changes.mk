# The changed set (torirsmaped/torirs_maped_watch_set.h): which content files
# changed since a session's current generation -- the editor server's saves
# and the watcher's events -- so a Submit's build is told what to read instead
# of walking the tree (src/devstore/devstore.h, the development store).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR and CFLAGS exist: rule lines here name no such variable, recipes
# use them freely.
MAPED_SERVER_SRCS += torirsmaped/torirs_maped_watch_set.c
# The delta, the build service's texts (src/maped/devstore.mk, expanded late).
MAPED_SERVER_SRCS += $(DEVSTORE_CODEC_SRCS)

.PHONY: test-maped-changeset
test-maped-changeset:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/maped_changeset_test torirsmaped/torirs_maped_watch_set.c \
		torirsmaped/test/changeset_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/maped_changeset_test
