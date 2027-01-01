# The chrome protocol (docs/CHROME_PROTOCOL.md). Included by src/makefile, so
# that the pieces of one subsystem are not spread over it.
CHROME_LINK_SRCS = ui/torirs_chrome_picture.c ui/torirs_chrome_link.c ui/torirs_chrome_handle.c

# A platform with an executor of its own: its chrome everywhere but in low memory
# mode (main_boot_window.c). TORIRS_CHROME_EXECUTOR=native|web|browser names one.
ifneq ($(filter $(PLATFORM),macos android win32 win64 web),)
CHROME_NATIVE_SRCS = $(CHROME_LINK_SRCS) ui/torirs_chrome_exec_native.c
PLATFORM_CFLAGS += -DTORIRS_CHROME_NATIVE_AVAILABLE=1
SRCS += $(CHROME_NATIVE_SRCS)
endif
ifeq ($(PLATFORM),android)
SRCS += platform/platform_android_chrome.c
endif
ifeq ($(PLATFORM),web)
SRCS += platform/platform_web_chrome.c platform/platform_web_items.c
PLATFORM_LDFLAGS += --js-library $(SRC_DIR)/platform/platform_web_chrome.js
# A link input, as the other two are (the link rule's own list).
PLATFORM_WORKER_JS_LIBRARY += $(SRC_DIR)/platform/platform_web_chrome.js
endif
ifeq ($(PLATFORM),macos)
PLATFORM_OBJC_SRCS += platform/platform_macos_chrome.m
endif
# The painter of a platform that cannot draw a round corner, and of the title bar
# that v4 draws itself (v4/platform/title_bar.c).
CHROME_RASTER_SRCS = ui/torirs_chrome_raster.c
ifeq ($(PLATFORM),linux)
SRCS += ui/torirs_chrome_picture.c $(CHROME_RASTER_SRCS)
endif
ifeq ($(PLATFORM),macos)
SRCS += $(CHROME_RASTER_SRCS)
endif
ifneq ($(filter $(PLATFORM),win32 win64),)
SRCS += platform/platform_win32_chrome.c $(CHROME_RASTER_SRCS)
endif

.PHONY: test-chrome-link
test-chrome-link: $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/chrome_link_test \
		$(CHROME_LINK_SRCS) ui/uitree_debug_overlay.c \
		ui/test/torirs_chrome_link_test.c $(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/chrome_link_test

# The client's own buttons and views, on the rail an executor is given.
.PHONY: test-chrome-items
test-chrome-items: $(OBJ_DIR)
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/chrome_items_test ui/test/torirs_chrome_items_test.c \
		$(CHROME_LINK_SRCS) ui/torirs_chrome_exec_native.c ui/torirs_chrome_items.c \
		ui/torirs_chrome_rail.c ui/torirs_chrome_shell.c ui/uitree_debug_overlay.c \
		$(TORIMEM_SRCS) $(LDFLAGS)
	./$(OBJ_DIR)/chrome_items_test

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

# The web executor in real browsers: a desk, a notched iPhone (WebKit) and an
# Android phone. Serves WEB_CHROME_ROOT, a built web directory; needs node,
# Playwright (PLAYWRIGHT_DIR) and cache.osrs243, and says SKIPPED without them.
# Ports: WEB_CHROME_PORT and the next.
WEB_CHROME_PORT ?= 47591
WEB_CHROME_ROOT ?= $(REPO_ROOT)/build-web
.PHONY: test-web-chrome
test-web-chrome:
	@if ! command -v node >/dev/null 2>&1; then echo "test-web-chrome: SKIPPED: no node on PATH"; \
	elif [ ! -f $(WEB_CHROME_ROOT)/torirs.wasm ]; then echo "test-web-chrome: SKIPPED: no web build in $(WEB_CHROME_ROOT)"; \
	elif [ ! -d $(REPO_ROOT)/cache.osrs243 ]; then echo "test-web-chrome: SKIPPED: no cache.osrs243"; \
	else $(MAKE) js5-server io-server >/dev/null && sh $(REPO_ROOT)/tools/web/web_chrome_check.sh $(REPO_ROOT) \
		$(WEB_CHROME_ROOT) $(abspath $(JS5_SERVER_BIN)) $(abspath $(IO_SERVER_OBJ_DIR))/io_server \
		$(abspath $(OBJ_DIR))/web_chrome $(WEB_CHROME_PORT); fi
