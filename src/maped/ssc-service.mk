# The script compiler kept resident (src/serverscript/ssc_service.h): the build
# service (`torirspack serve`) opens it once and asks it per Submit for exactly
# the files that changed.
#
# Included from src/makefile right after platform_check.mk, i.e. BEFORE
# OBJ_DIR, CFLAGS and SSC_SRCS are defined: rule lines here name no such
# variable (it would expand empty), recipes use them freely.

# What a program links to call it (with $(TORIMEM_SRCS)): the compiler, the
# incremental build it keeps, and the configuration parser sscompile shares.
SSC_SERVICE_SRCS = $(SSC_SRCS) serverscript/ssc_build.c serverscript/ssc_service.c

# After any sequence of builds on a handle (a body, a signature others call, a
# constant, a deleted script and file, a new file, a rename with its caller, a
# syntax error and its fix, a breaking signature, a duplicate name, nothing,
# a catch-up), its scripts and manifest equal `sscompile --full` on its saved
# state byte for byte; a failed build leaves it exactly as it was. A small
# tree under $(OBJ_DIR)/tmp; no cache, no content tree.
.PHONY: test-ssc-service
test-ssc-service:
	mkdir -p $(OBJ_DIR)/tmp
	rm -rf $(OBJ_DIR)/tmp/ssc_service_test_*
	$(CC) $(SSC_CFLAGS) -o $(OBJ_DIR)/ssc_service_test $(TORIMEM_SRCS) $(SSC_SERVICE_SRCS) \
		serverscript/test/ssc_service_test.c -lm
	TMPDIR=$(OBJ_DIR)/tmp ./$(OBJ_DIR)/ssc_service_test
