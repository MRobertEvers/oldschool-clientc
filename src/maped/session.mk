# Editor sessions (torirsmaped/torirs_maped_session.h): the session folder,
# its lock, its allocated ports and its state files. Included from src/makefile
# beside accounts.mk.
#
# torirs_maped_session.c is compiled INTO torirs_maped.c (with its server half,
# torirs_maped_session_wire.c), so every link line that names torirs_maped.c
# carries it; the standalone test compiles it alone, with the local host whose
# lock a session takes.

# With asserts (OPT=1 puts -DNDEBUG in CFLAGS): the contract asserts are part
# of what is tested.
SESSION_TEST_CFLAGS = $(filter-out -DNDEBUG,$(CFLAGS)) -UNDEBUG
SESSION_TEST_SRCS = $(TORIMEM_SRCS) torirsmaped/torirs_maped_session.c \
	editor/editor_jm2.c editor/editor_doc.c editor/editor_cmd.c editor/editor_spawn.c \
	editor/editor_cfg.c editor/editor_if.c editor/editor_host_local.c editor/editor_records.c editor/editor_alloc.c \
	$(RSCACHE_DIR)/src/rscache_nameids.c $(RSCACHE_DIR)/src/rscache_treehome.c \
	torirsmaped/test/session_test.c

.PHONY: test-maped-session
test-maped-session:
	mkdir -p $(OBJ_DIR)
	$(CC) $(SESSION_TEST_CFLAGS) -o $(OBJ_DIR)/session_test $(SESSION_TEST_SRCS) $(MAPED_TEST_LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/session
	mkdir -p $(OBJ_DIR)/tmp/session
	./$(OBJ_DIR)/session_test $(abspath $(OBJ_DIR)/tmp/session)
test-editor: test-maped-session

# torirs_agent.py `content`: a private content tree is made from the content
# repository (found through the main repository's modules when this worktree's
# OSRS-Content is an empty folder), never from the main repository.
.PHONY: test-agent-content
test-agent-content:
	cd $(REPO_ROOT) && $(if $(filter Windows_NT,$(OS)),python,python3) tools/agent/test_content.py

# Two editor sessions (torirs, torirs_extras) at once, each with its game
# server and a play client logged in (headless): the slow tier -- it builds
# both worlds' first pairs when build/sessions/ has none (minutes).
#
# The play client is linked here, from this objdir's objects, to a name of
# its own ($(SESSION_PLAY_CLIENT)): the shared ./torirs (or src/torirs of an
# older build) was run before, and a clone whose ./torirs predated a fix ran
# the fix's test against the unfixed client.
SESSION_PLAY_CLIENT = $(OBJ_DIR)/torirs_session_play$(PLATFORM_EXE_SUFFIX)
.PHONY: maped-session-play
maped-session-play: torirsmaped torirsmapedctl torirsserver sscompile torirspack
	$(MAKE) PLATFORM_TARGET=$(SESSION_PLAY_CLIENT) $(SESSION_PLAY_CLIENT)
	LIVE_E2E_OBJ=$(notdir $(OBJ_DIR)) LIVE_E2E_PLAY_BIN=$(abspath $(SESSION_PLAY_CLIENT)) \
		sh maped/test/live_e2e/run_sessions_play.sh
