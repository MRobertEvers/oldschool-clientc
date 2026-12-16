# A world's lists name every file it builds (the owner's ruling "Revconfigs
# spell out EVERY FILE ALWAYS"; tools/revconfig_lists.py): pack/<w>/
# script.packsources, configs.sources and spawn.packsources are one path per line.
# The converter writes them from today's folder and arrow lines; the checker
# refuses a folder line, an arrow line, a missing, repeated or unsorted file,
# and a file under a world's own folder that no list names.
.PHONY: test-revconfig-lists
test-revconfig-lists:
	cd $(REPO_ROOT) && python3 tools/test_revconfig_lists.py

test-editor: test-revconfig-lists

# The editor's side (editor/editor_host_local.c, Editor_HostListFor): a script
# or spawn file a save makes joins the open revconfig's list in its sorted
# place, a removal takes it out, a world's copy of an official script takes
# the official file's line, and no other revconfig's list is written.
.PHONY: test-editor-lists
test-editor-lists:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_lists_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
		editor/editor_cfg.c editor/editor_if.c editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c \
		$(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c editor/test/editor_lists_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/editor_lists_scratch
	mkdir -p $(OBJ_DIR)/editor_lists_scratch
	./$(OBJ_DIR)/editor_lists_test $(OBJ_DIR)/editor_lists_scratch

test-editor: test-editor-lists

# Where a record is (editor/editor_records.h): the one lookup, built from the
# open revconfig's <type>.packsources, on today's layout (the export and a
# server section) and the organized one (homes and the raw dump), and the
# local host's base-block reads and saves through it: a dump record organized
# by its save, a world's whole copy of a revision home file.
.PHONY: test-editor-records-lookup
test-editor-records-lookup:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_records_lookup_test $(TORIMEM_SRCS) \
		editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
		editor/editor_cfg.c editor/editor_if.c editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c \
		$(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC) editor/test/editor_records_lookup_test.c $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/editor_records_lookup_scratch
	mkdir -p $(OBJ_DIR)/editor_records_lookup_scratch
	./$(OBJ_DIR)/editor_records_lookup_test $(OBJ_DIR)/editor_records_lookup_scratch

test-editor: test-editor-records-lookup

# Where a world's new file goes (editor/editor_worldfile.h): the one place that
# knows the tree's layout, and the version note above a list line.
.PHONY: test-editor-worldfile
test-editor-worldfile:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/editor_worldfile_test editor/test/editor_worldfile_test.c $(RSCACHE_DIR)/src/rscache_treehome.c
	./$(OBJ_DIR)/editor_worldfile_test

test-editor: test-editor-worldfile
