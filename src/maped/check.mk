# The whole map editor / editor server test table in one command per platform
# (tools/check_maped.py; the table and each target's expected result are in
# tools/check_maped.expect).
#
#   make -C src check-maped         every test that needs no world build, at once
#   make -C src check-maped-fast    the ones that need no cache and no world build
#   make -C src check-maped-slow    the end-to-end ones (a world build each)
#   CHECK_MAPED_ARGS='--only test-catalog test-builder'   any subset
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS and the object lists are defined: rule lines here name no
# such variable (it would expand empty), recipes use them freely.

CHECK_MAPED_PYTHON ?= $(if $(filter Windows_NT,$(OS)),python,python3)
CHECK_MAPED_ARGS ?=
CHECK_MAPED_RUN = $(CHECK_MAPED_PYTHON) $(REPO_ROOT)/tools/check_maped.py \
	--obj-base $(PLATFORM_OBJ_BASE) --make "$(MAKE)" \
	$(if $(LTO_CACHE_LINK),,--make-arg LTO_CACHE_LINK=) \
	$(if $(filter command line,$(origin EDITOR_CONTENT_DIR)),--make-arg EDITOR_CONTENT_DIR=$(EDITOR_CONTENT_DIR))

.PHONY: check-maped check-maped-fast check-maped-slow check-maped-build check-maped-build-full check-maped-print-objdir
check-maped:
	@$(CHECK_MAPED_RUN) --tier full $(CHECK_MAPED_ARGS)
check-maped-fast:
	@$(CHECK_MAPED_RUN) --tier fast $(CHECK_MAPED_ARGS)
check-maped-slow:
	@$(CHECK_MAPED_RUN) --tier slow $(CHECK_MAPED_ARGS)

check-maped-print-objdir:
	@echo $(OBJ_DIR)

# What the table's tests share, built once before they run side by side: two
# tests asking for the same object at the same moment would both compile it
# into the same path. The client's objects and the panel tests' prelinked
# client (MAPED_TEST_CLIENT), the server's objects, sscompile, js5_server, the
# editor server and its controller, and cachepack. Each test still compiles
# its own sources into its own binary. torirsmaped is phony and relinks every
# time it is asked for, so it is linked here once and the tests that run it
# (the daemon and views tests) do not ask for it under CHECK_MAPED_PREBUILT:
# each relink was a whole-program LTO of the editor server, two of them at once
# beside eighty other tests (on Windows the daemon test's ~60 s).
#
# The object list is longer than a Windows command line (CreateProcess Error 87
# at 32 KB), so it is written to a makefile of its own and read back with -f
# instead of passed as targets. (OBJS is not defined yet where this fragment is
# read, so it cannot be a prerequisite here.)
CHECK_MAPED_BUILD_MK = $(OBJ_DIR)/check_maped_build.mk
check-maped-build:
	$(shell mkdir -p $(OBJ_DIR))$(call write_list,$(CHECK_MAPED_BUILD_MK),check-maped-objs: \
		$(filter-out $(OBJ_DIR)/main.o,$(OBJS)) $(SSC_BIN) $(JS5_SERVER_BIN) \
		$(TORIRSSERVER_OBJS) $(TORIRSSERVER_LINK_OBJS) $(NET_CORE_OBJS) $(OBJ_DIR)/net.o $(OBJ_DIR)/cmdring.o)
	$(MAKE) -f makefile -f $(CHECK_MAPED_BUILD_MK) check-maped-objs
	$(MAKE) $(MAPED_TEST_CLIENT)
	$(MAKE) torirsmaped
	$(MAKE) torirsmapedctl
	$(SUBMAKE) --no-print-directory -C $(RSCACHE_DIR)/tools cachepack > /dev/null
	@# torirspack and its library (torirspack_tools/libcachepack.a): a test
	@# recipe that names the library (test-pack-inputs) rebuilt the archive
	@# while another test linked it ("Permission denied" on Windows).
	$(MAKE) torirspack

# The full tier also reads the tree's server pack (test-torirsserver-revconfig
# boots from it): made once when the tree has none, never rewritten here.
# And the server core's tests' prelinked object (SERVER_TEST_CORE), once.
check-maped-build-full: check-maped-build
	@test -d $(TORIRSSERVER_CONTENT_DIR)/build/serverpack || $(MAKE) --no-print-directory torirsserver-servpack
	$(MAKE) $(SERVER_TEST_CORE)
