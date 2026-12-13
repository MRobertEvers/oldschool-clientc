# The editor's link to its server (package y).
#
# editor_server_child.c: the editor server started as the editor's own process
# (editor/editor_server_child.h), in every client build.
MAPED_CLIENT_SRCS += editor/editor_server_child.c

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
