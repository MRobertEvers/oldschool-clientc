# Phase 2, owner `edit-world` (docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 1).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, OBJS and the content paths are defined: rule lines here name
# no such variable (it would expand empty), recipes use them freely.

# An edited world is the world of the edited squares (engine/world_builder/test/
# edit_world_test.c): a window of authored squares from the content tree, random edits
# shown as the client shows them (engine/world_builder/world_patch.h), then a world made
# of the same edited squares -- same element models, vertex for vertex, at the same
# positions. Also prints one brush stroke's cost. Then the same check through the
# editor: the squares copied under $(OBJ_DIR)/tmp/edit_world, an embedded ToriRSMapEd
# serving them, edits as commands with undo and redo. Links the client's objects minus
# main.o, as test-world-builder does (SRCS carries every fragment's MAPED_CLIENT_SRCS,
# so editor_doc.o finds editor_cfg.c there). Read-only over the content tree and the
# cache.
EDIT_WORLD_SEED ?= 12345
EDIT_WORLD_STROKES ?= 60
.PHONY: test-edit-world
test-edit-world:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/edit_world_test \
		engine/world_builder/test/edit_world_test.c \
		engine/world_builder/test/world_whole.c \
		$(MAPED_TEST_CLIENT_LINK) $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/edit_world
	mkdir -p $(OBJ_DIR)/tmp/edit_world
	./$(OBJ_DIR)/edit_world_test $(EDITOR_CONTENT_DIR) $(EDITOR_CACHE_DIR) \
		$(EDIT_WORLD_SEED) $(EDIT_WORLD_STROKES) $(OBJ_DIR)/tmp/edit_world

# The per-tile derive rides with the editor's tests.
EDITOR_CACHE_TESTS += test-edit-world

# The shell editor's var preview against the world's multiloc resolve
# (workbench 6.6): a synthetic multiloc in a cache-less provider, its
# STATE_VAR_PREVIEW fed through the client's own path into the varps a
# builder resolves with, the child following each value. The same program as
# test-edit-world, run with --synthetic-shell: no content tree, no cache. Linked
# under a name of its own, so the two can run at once (tools/check_maped.py).
.PHONY: test-edit-world-shell
test-edit-world-shell:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/edit_world_shell_test \
		engine/world_builder/test/edit_world_test.c \
		engine/world_builder/test/world_whole.c \
		$(MAPED_TEST_CLIENT_LINK) $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/edit_world_shell_test --synthetic-shell

test-editor: test-edit-world-shell
