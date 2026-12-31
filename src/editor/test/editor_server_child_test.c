/*
 * EditorServerChild_FindBinaryBeside (editor/editor_server_child.h): which
 * torirsmaped a client starts, over a scratch folder laid out as src/ is.
 *
 *   - `./src/torirs` (no stem) beside the SOURCE folder src/torirsmaped/
 *     skips that directory and takes build_opt/torirsmaped: it used to try
 *     to start the directory ("Permission denied") and leave the editor off;
 *   - with none in build_opt/ either, nothing is found;
 *   - `torirs_bse` takes its own object folder's bse_opt/torirsmaped before
 *     one beside it;
 *   - a file that is not executable (POSIX) is not a candidate.
 *
 * usage: editor_server_child_test <scratch dir>
 */

#include "editor/editor_server_child.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define test_mkdir(path) _mkdir(path)
#define EXE ".exe"
#else
#include <unistd.h>
#define test_mkdir(path) mkdir(path, 0755)
#define EXE ""
#endif

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what,
    const char* got)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s (got \"%s\")\n", what, got);
        g_failures++;
    }
}

static void
put_file(
    const char* path,
    int executable)
{
    FILE* f = fopen(path, "wb");
    if( !f )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fputs("#!/bin/sh\n", f);
    fclose(f);
#ifndef _WIN32
    chmod(path, executable ? 0755 : 0644);
#else
    (void)executable;
#endif
}

static int
ends_with(
    const char* text,
    const char* tail)
{
    size_t const a = strlen(text);
    size_t const b = strlen(tail);
    return a >= b && strcmp(text + a - b, tail) == 0;
}

int
main(
    int argc,
    char** argv)
{
    char root[1024];
    char path[1400];
    char own[1400];
    char out[1400];

    if( argc != 2 )
    {
        fprintf(stderr, "usage: editor_server_child_test <scratch dir>\n");
        return 2;
    }
    snprintf(root, sizeof(root), "%s/find", argv[1]);
    test_mkdir(argv[1]);
    test_mkdir(root);

    /* The repository's src/: the source folder torirsmaped/ beside torirs. */
    snprintf(path, sizeof(path), "%s/torirsmaped" EXE, root);
    test_mkdir(path);
    snprintf(own, sizeof(own), "%s/torirs" EXE, root);
    check(!EditorServerChild_FindBinaryBeside(own, out, sizeof(out)) && out[0] == '\0',
        "a directory named torirsmaped is not an editor server", out);

    snprintf(path, sizeof(path), "%s/build_opt", root);
    test_mkdir(path);
    snprintf(path, sizeof(path), "%s/build_opt/torirsmaped" EXE, root);
    put_file(path, 1);
    check(EditorServerChild_FindBinaryBeside(own, out, sizeof(out)) && ends_with(out, "/build_opt/torirsmaped" EXE),
        "./src/torirs finds build_opt/torirsmaped past the source folder", out);

    /* A dev build's own folder comes before a server beside it. */
    snprintf(path, sizeof(path), "%s/bse_opt", root);
    test_mkdir(path);
    snprintf(path, sizeof(path), "%s/bse_opt/torirsmaped" EXE, root);
    put_file(path, 1);
    snprintf(own, sizeof(own), "%s/torirs_bse" EXE, root);
    check(EditorServerChild_FindBinaryBeside(own, out, sizeof(out)) && ends_with(out, "/bse_opt/torirsmaped" EXE),
        "torirs_bse takes bse_opt/torirsmaped first", out);

#ifndef _WIN32
    /* Not executable: not a candidate. */
    snprintf(path, sizeof(path), "%s/bse_opt/torirsmaped", root);
    chmod(path, 0644);
    check(EditorServerChild_FindBinaryBeside(own, out, sizeof(out)) && ends_with(out, "/build_opt/torirsmaped"),
        "a file that is not executable is skipped", out);
#endif

    printf("editor_server_child_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
