# The development store (src/devstore/devstore.h): a map-editor session's
# generations, read through the dat2 reader, and the build service's texts.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS, OBJS and the content paths are defined: rule lines here name
# no such variable (it would expand empty), recipes use them freely.

# The codec half, which needs nothing but libc: what the editor server, the
# game server and the clients link to read deltas, answers and verdicts.
DEVSTORE_CODEC_SRCS = devstore/devstore.c
# Everything that reads a generation folder's indexes (links rscache).
DEVSTORE_READ_SRCS = devstore/devstore.c devstore/devstore_read.c

# The delta, the request / cancel / answer and the verdict round-tripped and
# refused (cut short, an unknown line, an unknown flag), the session paths,
# the current generation and a generation folder's number. No cache, no tree.
.PHONY: test-devstore-codec
test-devstore-codec:
	mkdir -p $(OBJ_DIR)
	rm -rf $(OBJ_DIR)/tmp/devstore_codec
	mkdir -p $(OBJ_DIR)/tmp
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/devstore_codec_test $(TORIMEM_SRCS) $(DEVSTORE_CODEC_SRCS) \
		devstore/test/devstore_codec_test.c
	./$(OBJ_DIR)/devstore_codec_test $(OBJ_DIR)/tmp/devstore_codec

# The store over a small synthetic cache (no tree, no real cache): a
# generation read through the ordinary dat2 reader against its base,
# materialize byte-identical to the same cache written from nothing, a
# published generation never modified, two sessions on one base, a crash
# mid-write leaving the previous generation current.
DEVSTORE_RSCACHE_OBJS = rscache_unity.o bzip.o bzip_encode.o miniz.o xteas.o
.PHONY: test-devstore-store
test-devstore-store:
	mkdir -p $(OBJ_DIR)
	$(MAKE) $(addprefix $(OBJ_DIR)/,$(DEVSTORE_RSCACHE_OBJS))
	rm -rf $(OBJ_DIR)/tmp/devstore_store
	mkdir -p $(OBJ_DIR)/tmp
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/devstore_store_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		$(DEVSTORE_READ_SRCS) devstore/devstore_write.c devstore/test/devstore_store_test.c \
		$(addprefix $(OBJ_DIR)/,$(DEVSTORE_RSCACHE_OBJS)) $(LDFLAGS) $(MAPED_TEST_LDFLAGS)
	./$(OBJ_DIR)/devstore_store_test$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/tmp/devstore_store

# The build service kept resident (`torirspack serve`, tools/devstore_serve_check.py):
# a first build and the editor's everyday edits through its stdin/stdout; a
# service killed between two snapshots and started again takes the journal's
# files into its first build; each generation lists what moved; the last one
# is byte for byte a build from nothing (`torirspack verify`), and an edit
# left off the list is caught. It edits the tree it is given: with rsync a
# private copy under $(OBJ_DIR)/tmp/devstore_serve (synced, only what changed);
# without, pass DEVSTORE_SERVE_TREE=<a COPY of the content tree>. Slow tier
# (a first world build and two verifies: minutes).
DEVSTORE_SERVE_DIR = $(abspath $(OBJ_DIR))/tmp/devstore_serve
DEVSTORE_SERVE_TREE ?= $(if $(shell command -v rsync 2>/dev/null),$(DEVSTORE_SERVE_DIR)/tree)
.PHONY: test-devstore-serve test-devstore-serve-run
test-devstore-serve:
	@$(if $(DEVSTORE_SERVE_TREE),$(MAKE) --no-print-directory test-devstore-serve-run,echo "test-devstore-serve: SKIPPED: no rsync for a private copy of the tree; set DEVSTORE_SERVE_TREE = <a COPY of the content tree (the test edits it)>")
test-devstore-serve-run: torirspack sscompile
	@$(MAKE) --no-print-directory maped-world-tools-stamp
	@if [ "$(DEVSTORE_SERVE_TREE)" = "$(DEVSTORE_SERVE_DIR)/tree" ]; then mkdir -p $(DEVSTORE_SERVE_TREE) && \
		rsync -a --delete $(TORIRSSERVER_CONTENT_DIR)/ $(DEVSTORE_SERVE_TREE)/; fi
	$(if $(filter Windows_NT,$(OS)),python,python3) $(REPO_ROOT)/tools/devstore_serve_check.py \
		--torirspack $(abspath $(TORIRSPACK_BIN)) --sscompile $(abspath $(SSC_BIN)) --repo $(REPO_ROOT) \
		--tree $(DEVSTORE_SERVE_TREE) --cache-base $(TORIRSSERVER_CACHE_BASE) --world torirs \
		--scratch $(DEVSTORE_SERVE_DIR)/scratch \
		--python $(if $(filter Windows_NT,$(OS)),python,python3)

# A generator under a service whose stdin is a pipe with a read pending, as
# the editor server's is (devstore_serve_check.py --only pipe): a first build,
# then a square's first copy (the world map's python runs), each with a time
# limit. On Windows a child sharing that pipe waited for the editor's next
# byte. Its own private copy of the tree (--sync-from: no rsync needed).
DEVSTORE_PIPE_DIR = $(abspath $(OBJ_DIR))/tmp/devstore_pipe
.PHONY: test-devstore-serve-pipe
test-devstore-serve-pipe: torirspack sscompile
	@$(MAKE) --no-print-directory maped-world-tools-stamp
	$(if $(filter Windows_NT,$(OS)),python,python3) $(REPO_ROOT)/tools/devstore_serve_check.py --only pipe \
		--torirspack $(abspath $(TORIRSPACK_BIN)) --sscompile $(abspath $(SSC_BIN)) --repo $(REPO_ROOT) \
		--tree $(DEVSTORE_PIPE_DIR)/tree --sync-from $(TORIRSSERVER_CONTENT_DIR) --cache-base $(TORIRSSERVER_CACHE_BASE) \
		--world torirs --scratch $(DEVSTORE_PIPE_DIR)/scratch \
		--python $(if $(filter Windows_NT,$(OS)),python,python3)

# A client edit in a labelled revision's session (--only refused): the service
# refuses it in a sentence naming the record and the key, and the same service
# builds right once it is put back. Its own private copy of the tree.
DEVSTORE_REFUSED_DIR = $(abspath $(OBJ_DIR))/tmp/devstore_refused
.PHONY: test-devstore-serve-refused
test-devstore-serve-refused: torirspack sscompile
	@$(MAKE) --no-print-directory maped-world-tools-stamp
	$(if $(filter Windows_NT,$(OS)),python,python3) $(REPO_ROOT)/tools/devstore_serve_check.py --only refused \
		--torirspack $(abspath $(TORIRSPACK_BIN)) --sscompile $(abspath $(SSC_BIN)) --repo $(REPO_ROOT) \
		--tree $(DEVSTORE_REFUSED_DIR)/tree --sync-from $(TORIRSSERVER_CONTENT_DIR) --cache-base $(TORIRSSERVER_CACHE_BASE) \
		--world osrs243 --scratch $(DEVSTORE_REFUSED_DIR)/scratch \
		--python $(if $(filter Windows_NT,$(OS)),python,python3)
