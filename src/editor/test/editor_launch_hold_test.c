/**
 * An agent session never starts a program on the desktop by accident
 * (editor_host.h, Editor_HostLocalHoldLaunches).
 *
 * A fake `code` on PATH (the built-in default's VS Code) appends its
 * arguments to a marker file, so "started" and "not started" are both
 * observable. Then:
 *
 *   - a plain session (no agent port, no variable) starts the default: the
 *     behaviour a person at the keyboard keeps;
 *   - TORIRS_MAPED_NO_EXTERNAL_EDITOR=1 holds it: the command line comes back,
 *     nothing starts;
 *   - a client started for the agent API (the agent server calls
 *     Editor_HostLocalHoldLaunches) holds it, a saved preference (the
 *     Triggers panel's template) included, and so the file manager;
 *   - the agent's external_editor verb (Editor_HostLocalArmLaunches) arms
 *     Open in editor, and the file manager stays held.
 *
 * POSIX (a shell script stands in for VS Code); on Windows the hold's
 * decisions are checked and nothing is started at all.
 *
 * Build/run: make -C src test-editor-launch-hold
 */
#include "editor/editor_host.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

static int g_failures;

static void
expect(
    int cond,
    const char* msg)
{
    if( !cond )
    {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_failures++;
    }
    else
    {
        printf("  ok   %s\n", msg);
    }
}

#if !defined(_WIN32)
static char g_marker[1024];

/* Lines in the marker file, after up to `wait_ms` for a backgrounded shell
 * to write one (a launch is not waited on). */
static int
marker_lines(int wait_ms)
{
    int lines = 0;

    for( int waited = 0; waited <= wait_ms; waited += 50 )
    {
        FILE* file = fopen(g_marker, "rb");
        int c;
        lines = 0;
        if( file )
        {
            while( (c = fgetc(file)) != EOF )
                lines += c == '\n';
            fclose(file);
        }
        if( lines > 0 && wait_ms > 0 )
            break;
        usleep(50 * 1000);
    }
    return lines;
}

static void
marker_clear(void)
{
    remove(g_marker);
}

static enum EditorHost_Status
open_at(
    char* command,
    size_t size)
{
    return Editor_HostLocalOpenAt(NULL, "/tmp/torirs_launch_hold.rs2", 7, 1, 0, command, size);
}
#endif

int
main(
    int argc,
    char** argv)
{
    printf("editor launch hold:\n");
    unsetenv("TORIRS_EDITOR_OPEN_CMD");
    unsetenv("TORIRS_EDITOR_OPEN_FOLDER_CMD");
    unsetenv("TORIRS_EDITOR_REVEAL_CMD");
    unsetenv("TORIRS_EDITOR_DIFF_CMD");
    unsetenv("TORIRS_MAPED_NO_EXTERNAL_EDITOR");
#if !defined(_WIN32)
    {
        char bin[1024];
        char fake[1100];
        char path[4096];
        FILE* file;
        char command[2048];
        enum EditorHost_Status status;

        assert(argc == 2);
        snprintf(bin, sizeof(bin), "%s/bin", argv[1]);
        mkdir(argv[1], 0755);
        mkdir(bin, 0755);
        snprintf(g_marker, sizeof(g_marker), "%s/started.log", argv[1]);
        snprintf(fake, sizeof(fake), "%s/code", bin);
        file = fopen(fake, "wb");
        assert(file);
        fprintf(file, "#!/bin/sh\necho \"$@\" >> '%s'\n", g_marker);
        fclose(file);
        chmod(fake, 0755);
        snprintf(path, sizeof(path), "%s:%s", bin, getenv("PATH") ? getenv("PATH") : "/usr/bin:/bin");
        setenv("PATH", path, 1);

        /* A person's session: the default starts. */
        marker_clear();
        status = open_at(command, sizeof(command));
        expect(status == EDITOR_HOST_OK && strstr(command, "code --goto") != NULL,
            "an interactive session runs the built-in default (VS Code)");
        expect(marker_lines(3000) == 1, "and it starts");
        expect(!Editor_HostLocalLaunchHeld('e'), "nothing is held");

        /* The variable alone holds it. */
        setenv("TORIRS_MAPED_NO_EXTERNAL_EDITOR", "1", 1);
        marker_clear();
        status = open_at(command, sizeof(command));
        expect(status == EDITOR_HOST_OK && strstr(command, "torirs_launch_hold.rs2") != NULL,
            "TORIRS_MAPED_NO_EXTERNAL_EDITOR=1: the command line still comes back");
        expect(marker_lines(600) == 0, "and nothing starts");
        unsetenv("TORIRS_MAPED_NO_EXTERNAL_EDITOR");

        /* Started for the agent API: held, a saved preference included. */
        Editor_HostLocalHoldLaunches();
        Editor_HostLocalSetOpenTemplate("code --goto {path}:{line}:{col}");
        marker_clear();
        status = open_at(command, sizeof(command));
        expect(status == EDITOR_HOST_OK && command[0], "an agent session: the command it would run comes back");
        expect(marker_lines(600) == 0, "a saved preference does not arm it: nothing starts");
        expect(Editor_HostLocalLaunchHeld('e'), "Open in editor is held");
        status = Editor_HostLocalRevealInFileManager(argv[1], command, sizeof(command));
        expect(status == EDITOR_HOST_OK && command[0], "the file manager's command comes back");
        expect(Editor_HostLocalLaunchHeld('r'), "and it is held");
        expect(Editor_HostLocalLaunchHeld('d'), "so is the diff tool");

        /* The external_editor verb arms Open in editor, nothing else. */
        Editor_HostLocalArmLaunches();
        marker_clear();
        status = open_at(command, sizeof(command));
        expect(status == EDITOR_HOST_OK, "armed: Open in editor runs");
        expect(marker_lines(3000) == 1, "and starts the armed command");
        expect(Editor_HostLocalLaunchHeld('r'), "the file manager stays held");
        setenv("TORIRS_EDITOR_REVEAL_CMD", "true {path}", 1);
        expect(!Editor_HostLocalLaunchHeld('r'), "until its own TORIRS_EDITOR_REVEAL_CMD is set");
        unsetenv("TORIRS_EDITOR_REVEAL_CMD");
        Editor_HostLocalSetOpenTemplate(NULL);
    }
#else
    (void)argc;
    (void)argv;
    expect(!Editor_HostLocalLaunchHeld('e'), "an interactive session holds nothing");
    _putenv("TORIRS_MAPED_NO_EXTERNAL_EDITOR=1");
    expect(Editor_HostLocalLaunchHeld('e'), "TORIRS_MAPED_NO_EXTERNAL_EDITOR=1 holds Open in editor");
    _putenv("TORIRS_MAPED_NO_EXTERNAL_EDITOR=");
    Editor_HostLocalHoldLaunches();
    expect(Editor_HostLocalLaunchHeld('e'), "an agent session holds Open in editor");
    expect(Editor_HostLocalLaunchHeld('r'), "and the file manager");
    Editor_HostLocalArmLaunches();
    expect(!Editor_HostLocalLaunchHeld('e'), "the external_editor verb arms Open in editor");
    expect(Editor_HostLocalLaunchHeld('r'), "the file manager stays held");
#endif
    if( g_failures )
    {
        fprintf(stderr, "FAILED: %d check(s)\n", g_failures);
        return 1;
    }
    printf("OK: editor_launch_hold_test\n");
    return 0;
}
