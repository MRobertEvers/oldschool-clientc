# The chrome protocol (docs/CHROME_PROTOCOL.md). Included by src/makefile, so
# that the pieces of one subsystem are not spread over it.
CHROME_LINK_SRCS = ui/torirs_chrome_picture.c ui/torirs_chrome_link.c ui/torirs_chrome_handle.c

# A platform with an executor of its own. TORIRS_CHROME_EXECUTOR=native asks
# for it at run time; the default is still the platform's older presentation.
ifneq ($(filter $(PLATFORM),macos android),)
CHROME_NATIVE_SRCS = $(CHROME_LINK_SRCS) ui/torirs_chrome_faces.c ui/torirs_chrome_exec_native.c
PLATFORM_CFLAGS += -DTORIRS_CHROME_NATIVE_AVAILABLE=1
SRCS += $(CHROME_NATIVE_SRCS)
endif
ifeq ($(PLATFORM),android)
SRCS += platform/platform_android_chrome.c
endif
ifeq ($(PLATFORM),macos)
PLATFORM_OBJC_SRCS += platform/platform_macos_chrome.m
endif

.PHONY: test-chrome-link
test-chrome-link: $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/chrome_link_test \
		$(CHROME_LINK_SRCS) ui/uitree_debug_overlay.c \
		ui/test/torirs_chrome_link_test.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/chrome_link_test
