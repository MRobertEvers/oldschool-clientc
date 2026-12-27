# Phase 4 integration (docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 1, integrate-4).
#
# Included from src/makefile right after platform_check.mk: recipes may use
# OBJ_DIR and friends, rule lines may not.

# ---------------------------------------------------------------------------
# An editor on a WORLD saves, RUNs and sees its changes in the running game
# server (src/maped/test/live_e2e/run.sh): the editor server on a writable
# MIRROR of the content tree with --pack-revconfig pack_revconfig_<world>.ini,
# RUN asking the session's build service for the world's next generation
# (<live>/devstore/gen/<n>) and launching the session on it, a scriptrun bot logged in at Lumbridge (control link on the game port)
# beside a real js5_server. Check compiles the world's script.packsources; a
# [debugproc] body edit is hot-swapped and its cheat says the new line; a loc
# placed in the bot's square re-read with one REBUILD to the bot; a spawn added
# and removed, an npc made by Copy to new and spawned, seen live by the
# never-relogged bot; an enum edit
# applies nothing until Restart world boots the REAL torirsserver on the new
# generation, which answers the control link with nobody logged in, and the pending
# set clears; every path the run changed is the world's. Writes only under
# $(OBJ_DIR)/tmp/live_<world> (removed when it passes; LIVE_E2E_KEEP=1 keeps
# it), about 2 GB while it runs. Minutes (each RUN builds a generation), so it
# is NOT on test-editor. Ports: LIVE_E2E_MAPED_PORT, _GAME_PORT, _JS5_PORT.
.PHONY: maped-live-e2e maped-live-e2e-extras maped-live-e2e-revision
maped-live-e2e: torirsmaped torirsmapedctl torirsserver js5-server sscompile torirspack
	LIVE_E2E_OBJ=$(OBJ_DIR) LIVE_E2E_OBJ_BASE=$(PLATFORM_OBJ_BASE) LIVE_E2E_WORLD=torirs sh maped/test/live_e2e/run.sh

# The same on torirs_extras: the world builds and boots, a script and a spawn
# saved to torirs_extras/ are live.
maped-live-e2e-extras: torirsmaped torirsmapedctl torirsserver js5-server sscompile torirspack
	LIVE_E2E_OBJ=$(OBJ_DIR) LIVE_E2E_OBJ_BASE=$(PLATFORM_OBJ_BASE) LIVE_E2E_WORLD=torirs_extras \
		LIVE_E2E_PARTS="run script spawn" sh maped/test/live_e2e/run.sh

# The tree's labelled revision (osrs243): client-side saves refused,
# server-only saves into the revision's own files, and the session's build
# (a generation of its store): its client Jagex's cache in every group, a hand-made client edit
# refused by the build naming its record and key (run_revision.sh). A minute
# or two (the first generation is built from nothing).
maped-live-e2e-revision: torirsmaped torirsmapedctl sscompile torirspack
	LIVE_E2E_OBJ=$(OBJ_DIR) LIVE_E2E_OBJ_BASE=$(PLATFORM_OBJ_BASE) sh maped/test/live_e2e/run_revision.sh

# ---------------------------------------------------------------------------
# The same session with a REAL torirsserver and the REAL play client
# (src/maped/test/live_e2e/run_play.sh): a RUN with the session down launches it
# on what it built and starts the play client (the client binary this make
# links, $(PLATFORM_TARGET), headless); a second RUN reloads the square into
# the still-logged-in client (login count stays 1); a RUN after the client was
# killed starts it again. Writes only under $(OBJ_DIR)/tmp/live_play (removed
# when it passes; LIVE_E2E_KEEP=1 keeps it). Minutes; not on test-editor.
.PHONY: maped-live-e2e-play
maped-live-e2e-play: torirsmaped torirsmapedctl torirsserver js5-server sscompile
	$(MAKE) $(PLATFORM_TARGET)
	LIVE_E2E_OBJ=$(OBJ_DIR) LIVE_E2E_PLAY_BIN=$(abspath $(PLATFORM_TARGET)) sh maped/test/live_e2e/run_play.sh
