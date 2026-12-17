# The editor's link to its server (package y).
#
# editor_server_child.c: the editor server started as the editor's own process
# (editor/editor_server_child.h), in every client build.
MAPED_CLIENT_SRCS += editor/editor_server_child.c

# Which torirsmaped a client starts (EditorServerChild_FindBinaryBeside): a
# dev build's own object folder first, never a directory (./src/torirs beside
# the source folder src/torirsmaped/), over a scratch layout.
.PHONY: test-editor-server-child
test-editor-server-child:
	mkdir -p $(OBJ_DIR)/tmp
	$(CC) $(CFLAGS) -o $(OBJ_DIR)/editor_server_child_test$(PLATFORM_EXE_SUFFIX) $(TORIMEM_SRCS) \
		platform/launch_sessions.c editor/editor_server_child.c editor/test/editor_server_child_test.c $(LDFLAGS)
	rm -rf $(OBJ_DIR)/tmp/server_child
	./$(OBJ_DIR)/editor_server_child_test$(PLATFORM_EXE_SUFFIX) $(OBJ_DIR)/tmp/server_child
test-editor: test-editor-server-child

# The editor's request queue to its server (editor_host_remote.c, editor_host.h
# "requests that do not wait"): answers late, split, out of polling order,
# after a timeout, or never, against a fake server the test plays over a
# loopback socket. The client half only, as torirsmapedctl builds it. POSIX
# (the test prints SKIPPED on Windows).
#
# Included before OBJ_DIR is defined (src/makefile): rule lines name no such
# variable, recipes use them freely.

.PHONY: test-editor-host-async
test-editor-host-async:
	mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -DTORIRS_MAPED_NO_EMBED=1 -o $(OBJ_DIR)/maped_async_test $(TORIMEM_SRCS) \
		torirsmaped/torirs_maped_buf.c torirsmaped/torirs_maped_cmdwire.c editor/editor_host_remote.c \
		torirsmaped/torirs_maped_links_codec.c \
		torirsmaped/test/maped_async_test.c $(TORIRSMAPED_SOCKET_LIBS)
	./$(OBJ_DIR)/maped_async_test
test-editor: test-editor-host-async

# The editor wire's read-only file access (torirsmaped/torirs_maped_files.h):
# the path rule -- no absolute path, drive, "..", "." or backslash; a link out
# of the content root refused after it is followed -- over a scratch tree.
.PHONY: test-editor-files
test-editor-files:
	mkdir -p $(OBJ_DIR)/tmp
	$(CC) $(CFLAGS) -UNDEBUG -o $(OBJ_DIR)/files_test torirsmaped/torirs_maped_files.c torirsmaped/test/files_test.c
	./$(OBJ_DIR)/files_test $(OBJ_DIR)/tmp/files_test
test-editor: test-editor-files
