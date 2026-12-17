# Import a chunk (design doc "Importing a chunk from another revconfig";
# torirsmaped/torirs_maped_import.h): REQ_IMPORT's plan and apply in the
# editor server, compiled INTO torirsmaped/torirs_maped.c with its codec and
# wire half, so every link line that names torirs_maped.c carries it. The
# client half (the Import chunk panel, the agent verbs) is in import-client.mk.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR and CFLAGS exist: rule lines here name no such variable, recipes
# use them freely.

# The pure parts, headless, no content tree (runs on Windows): rectangle and
# zone cutting, the offset, a straddling loc, REPLACE and ADD for locs and
# spawns, the record choices (missing: copy / skip; differs: keep / skip),
# a missing floor, the refusals (frozen target, part-zone offset, size, no
# level), the codec both ways, and the world reader on a small tree written
# under $(OBJ_DIR)/tmp/maped_import (5_maps.pack, name tables, record blocks,
# spawns with a suppression).
.PHONY: test-maped-import
test-maped-import:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/maped_import_test $(TORIMEM_SRCS) \
		torirsmaped/torirs_maped_import.c torirsmaped/torirs_maped_import_codec.c torirsmaped/torirs_maped_buf.c \
		editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c editor/editor_jm2.c \
		torirsmaped/test/import_test.c -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/maped_import
	mkdir -p $(OBJ_DIR)/tmp/maped_import
	./$(OBJ_DIR)/maped_import_test $(OBJ_DIR)/tmp/maped_import

test-editor: test-maped-import

# The import end to end on an embedded ToriRSMapEd over a scratch tree (a
# revision osrs243, a target world wa, a source world wb with records of its
# own): REQ_IMPORT's plan (counts, the three record cases, a missing floor),
# its apply as one undo step through the server's edit path, Save (the square
# becomes the world's own, the copied record and its pinned id, the spawn
# file's rows and suppressions), re-read equals the plan, Undo + Save gives
# the files back byte for byte, a stale plan hash refused, and a frozen target
# (osrs243) refused. Links what test-minimap-edits links.
.PHONY: test-import-edits
test-import-edits: TORIMEM_SRCS += editor/editor_alloc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC) \
	editor/editor_areas.c editor/editor_cfg.c editor/editor_if.c editor/editor_palette.c editor/editor_scenes.c
test-import-edits:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/import_edits_test $(TORIMEM_SRCS) \
		torirsmaped/torirs_maped.c torirsmaped/torirs_maped_buf.c torirsmaped/torirs_maped_cmdwire.c \
		torirsmaped/torirs_maped_embed.c editor/editor_host_local.c editor/editor_records.c editor/editor_host_remote.c \
		editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c editor/editor_jm2.c editor/panels/edpanel_ops.c \
		platform/launch_sessions.c torirsmaped/test/import_edits_test.c -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/import_edits
	mkdir -p $(OBJ_DIR)/tmp/import_edits
	./$(OBJ_DIR)/import_edits_test $(abspath $(OBJ_DIR)/tmp/import_edits)

test-editor: test-import-edits

# `//` comment lines in a square's .jm2 and .jl2: read as cachepack reads them
# (skipped anywhere) and written back where they stood, so open -> save is
# byte-identical for a commented square; a real torirs_extras square (a
# provenance header) when the tree has it. Headless; runs on Windows.
.PHONY: test-editor-jm2-notes
test-editor-jm2-notes:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_jm2_notes_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_spawn.c editor/editor_if.c \
		editor/test/editor_jm2_notes_test.c $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/editor_jm2_notes_test $(EDITOR_CONTENT_DIR)

test-editor: test-editor-jm2-notes

# tools/check_world_files.py (check-pack-revconfigs, needs no cache): every
# pack line of every world parses and names a file that exists, nothing is
# stated twice, [statements] names existing files, and the client and server
# group lists agree; each problem named by file:line.
.PHONY: test-check-world-files
test-check-world-files:
	cd $(REPO_ROOT) && python3 tools/test_check_world_files.py

test-editor: test-check-world-files
