# Revconfig management (design "The revconfig model": New, New from, Open
# revconfig, the Changes panel). The editor server's half,
# torirsmaped/torirs_maped_revconfig.c, and its codec are compiled INTO
# torirsmaped/torirs_maped.c, so every link line that names that file carries
# them (the client's included: it calls the codec through that unit). The
# client's half: the Changes panel (the New and Open modals are in
# edpanel_revconfig.c, maped/tools-panels.mk) and the agent API's verbs.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR and CFLAGS exist: rule lines here name no such variable, recipes
# use them freely.
MAPED_CLIENT_SRCS += editor/panels/edpanel_changes.c agent/agent_verbs_revconfig.c

# The editor server's revconfig requests end to end through the embed pipes
# and the client's ticket path (torirsmaped/test/revconfig_test.c): the name
# rule against tools/revconfig_name_cases.txt (the table tools/test_revconfig_new.py
# holds check_name to), STATES, dry runs of New and New from run by the server
# as tools/revconfig_new.py, CHANGES over a fixture that is a git checkout,
# DISCARD; and the codec's reading of git status alone. Writes only under
# $(OBJ_DIR)/tmp/revconfig_manage. Needs python3 and git.
.PHONY: test-revconfig-manage
test-revconfig-manage: TORIMEM_SRCS += editor/editor_alloc.c $(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c $(INI_SRC) \
	editor/editor_areas.c editor/editor_cfg.c editor/editor_if.c editor/editor_palette.c editor/editor_scenes.c
test-revconfig-manage:
	mkdir -p $(OBJ_DIR)
	$(CC) $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG -o $(OBJ_DIR)/revconfig_manage_test $(TORIMEM_SRCS) \
		torirsmaped/torirs_maped.c torirsmaped/torirs_maped_buf.c torirsmaped/torirs_maped_cmdwire.c \
		torirsmaped/torirs_maped_embed.c editor/editor_host_local.c editor/editor_records.c editor/editor_host_remote.c \
		editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c editor/editor_jm2.c editor/panels/edpanel_ops.c \
		platform/launch_sessions.c torirsmaped/test/revconfig_test.c -lm $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/revconfig_manage
	mkdir -p $(OBJ_DIR)/tmp/revconfig_manage
	./$(OBJ_DIR)/revconfig_manage_test $(abspath $(OBJ_DIR)/tmp/revconfig_manage) $(REPO_ROOT)

test-editor: test-revconfig-manage
