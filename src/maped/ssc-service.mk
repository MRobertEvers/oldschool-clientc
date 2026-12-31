# The script compiler kept resident (src/serverscript/ssc_service.h): the build
# service (`torirspack serve`) opens it once and asks it per Submit for exactly
# the files that changed. And the generation's scripts manifest it answers
# (src/devstore/devstore_scripts.{h,c}: index 35's groups written, joined and
# read back).
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS and SSC_SRCS are defined: rule lines here name no such
# variable (it would expand empty), recipes use them freely.

# What a program that links rscache (torirspack does) adds to call it, with
# $(TORIMEM_SRCS): the compiler, the incremental build it keeps, and the
# configuration parser sscompile shares. rscache_nameids.c is left out: the
# rscache objects (rscache_unity.o) already hold it. A program without rscache
# adds $(RSCACHE_DIR)/src/rscache_nameids.c.
SSC_SERVICE_SRCS = $(filter-out %rscache_nameids.c %rscache_packsources.c,$(SSC_SRCS)) serverscript/ssc_build.c \
	serverscript/ssc_service.c
# The scripts manifest's groups (links rscache, as devstore_read.c does).
DEVSTORE_SCRIPTS_SRCS = devstore/devstore_scripts.c

# After any sequence of builds on a handle (a body, a signature others call, a
# constant, a deleted script and file, a new file, a rename with its caller, a
# syntax error and its fix, a breaking signature, a duplicate name, nothing,
# a catch-up), its scripts and manifest equal what sscompile writes on the same
# tree with the same history, and every script what `sscompile --full`
# compiles from the handle's saved state; a failed build leaves the handle
# exactly as it was; every result, published as index-35 groups, joins to the
# manifest and reads back through devstore.h. A small tree under
# $(OBJ_DIR)/tmp; no cache, no content tree.
.PHONY: test-ssc-service
test-ssc-service:
	mkdir -p $(OBJ_DIR)/tmp
	$(MAKE) $(addprefix $(OBJ_DIR)/,$(DEVSTORE_RSCACHE_OBJS))
	rm -rf $(OBJ_DIR)/tmp/ssc_service_test_*
	$(CC) $(SSC_CFLAGS) -UNDEBUG -o $(OBJ_DIR)/ssc_service_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		$(SSC_SERVICE_SRCS) $(DEVSTORE_READ_SRCS) $(DEVSTORE_SCRIPTS_SRCS) serverscript/test/ssc_service_test.c \
		$(addprefix $(OBJ_DIR)/,$(DEVSTORE_RSCACHE_OBJS)) $(LDFLAGS) $(MAPED_TEST_LDFLAGS) -lm
	TMPDIR=$(OBJ_DIR)/tmp ./$(OBJ_DIR)/ssc_service_test$(PLATFORM_EXE_SUFFIX)
