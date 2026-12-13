# The map editor's Minimap view (design doc "The minimap view";
# src/editor/editor_minimap.h): the client's minimap of the loaded window,
# baked without a player, following the World view, with its edits.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS and the content paths are defined: rule lines here name no
# such variable (it would expand empty), recipes use them freely.

# The model (the well's mapping, Follow, the edits' reach sentences), the
# panel, and its App glue (the bake, the block pictures, collision in the
# pixels).
MAPED_CLIENT_SRCS += editor/editor_minimap.c editor/panels/edpanel_minimap.c app/app_editor_minimap.c

# Headless, no content, no cache (runs on Windows): the well's mapping and
# its inverse, zoom about the pointer, pan, clamp, Follow keeping the
# footprint in view and leaving a view that already holds it; the reach
# sentences each edit states before it writes, inside the panel's four
# label rows; the player-less bake of a synthetic window against a second
# bake of the same map (the game's path) and a dirty-tile redraw against a
# full rebake, through the bake functions the App's bake calls. The focus a
# minimap writes crossing the relay is test-editor-view-state's
# (test_minimap_leads).
.PHONY: test-editor-minimap
test-editor-minimap:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_minimap_test $(TORIMEM_SRCS) \
		editor/test/editor_minimap_test.c editor/editor_minimap.c world/map/minimap.c render/minimap_bake.c \
		../3rd/toridraw/toridraw_alloc.c -lm
	./$(OBJ_DIR)/editor_minimap_test

EDITOR_TREE_TESTS += test-editor-minimap
