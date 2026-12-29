# The chrome protocol (docs/CHROME_PROTOCOL.md). Included by src/makefile, so
# that the pieces of one subsystem are not spread over it.
CHROME_LINK_SRCS = ui/torirs_chrome_picture.c ui/torirs_chrome_link.c ui/torirs_chrome_handle.c

# A platform with an executor of its own. TORIRS_CHROME_EXECUTOR=native asks
# for it at run time; the default is still the platform's older presentation.
ifneq ($(filter $(PLATFORM),macos android win32 win64),)
CHROME_NATIVE_SRCS = $(CHROME_LINK_SRCS) ui/torirs_chrome_exec_native.c
PLATFORM_CFLAGS += -DTORIRS_CHROME_NATIVE_AVAILABLE=1
SRCS += $(CHROME_NATIVE_SRCS)
endif
ifeq ($(PLATFORM),android)
SRCS += platform/platform_android_chrome.c
endif
ifeq ($(PLATFORM),macos)
PLATFORM_OBJC_SRCS += platform/platform_macos_chrome.m
endif
# The painter of a platform that cannot draw a round corner.
CHROME_RASTER_SRCS = ui/torirs_chrome_raster.c
ifneq ($(filter $(PLATFORM),win32 win64),)
SRCS += platform/platform_win32_chrome.c $(CHROME_RASTER_SRCS)
endif

.PHONY: test-chrome-link
test-chrome-link: $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/chrome_link_test \
		$(CHROME_LINK_SRCS) ui/uitree_debug_overlay.c \
		ui/test/torirs_chrome_link_test.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/chrome_link_test

CHROME_RASTER_TEST_SRCS = $(CHROME_RASTER_SRCS) ui/torirs_chrome_picture.c ui/torirs_chrome_bake.c \
	ui/uitree_debug_overlay.c engine/torirs_debug_font_baked.c \
	engine/torirs_chrome_skin_baked.c engine/torirs_chrome_skin_tiers.c \
	engine/torirs_chrome_font_vector_baked.c engine/torirs_chrome_ui_fonts_baked.c
# On macOS the reference painter is linked too, without the client's window.
ifeq ($(PLATFORM),macos)
CHROME_RASTER_TEST_REF = $(OBJ_DIR)/chrome_raster_ref.o
endif

.PHONY: test-chrome-raster
test-chrome-raster: $(OBJ_DIR)
	$(if $(CHROME_RASTER_TEST_REF),$(CC) $(CFLAGS) -UTORIRS_CHROME_NATIVE_AVAILABLE -fobjc-arc \
		-c -o $(CHROME_RASTER_TEST_REF) platform/platform_macos_chrome.m)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/chrome_raster_test $(CHROME_RASTER_TEST_SRCS) \
		ui/test/torirs_chrome_raster_test.c $(CHROME_RASTER_TEST_REF) $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/chrome_raster_test $(CHROME_RASTER_OUT)

# The Windows executor over a real, hidden window. test-win32-platform links the
# same window backend, so it names these too.
CHROME_WIN32_TEST_SRCS = platform/platform_win32_chrome.c platform/platform_clipboard.c \
	$(CHROME_RASTER_TEST_SRCS)
.PHONY: build-win32-chrome-test test-win32-chrome
build-win32-chrome-test: $(OBJ_DIR)
	$(CC) $(WIN32_PLATFORM_TEST_CFLAGS) \
		-o $(OBJ_DIR)/win32_chrome_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/test/win32_chrome_test.c platform/platform_win32gdi.c \
		platform/test/win32_browser_backend_fake.c $(BMP_DIR)/bmp.c \
		$(CHROME_WIN32_TEST_SRCS) \
		platform/platform_win32_timing.c platform/platform_app_icon.c \
		cmd/cmdbus.c cmd/cmdring.c \
		input/torirs_keymap.c input/torirs_touch.c input/torirs_gesture.c \
		$(WIN32_PLATFORM_TEST_LDFLAGS) -lpsapi
test-win32-chrome: build-win32-chrome-test
	./$(OBJ_DIR)/win32_chrome_test$(PLATFORM_EXE_SUFFIX) $(CHROME_RASTER_OUT)
