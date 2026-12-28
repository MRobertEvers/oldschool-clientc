/*
 * The path rule of the editor wire's read-only file access
 * (torirsmaped/torirs_maped_files.h): what a FILE_LIST / FILE_READ may name,
 * and that a link out of the content root is refused however its name looks.
 *
 *   files_test <scratch dir>
 */

#include "torirsmaped/torirs_maped_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static int g_checks;
static int g_failed;

#define CHECK(cond, what)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        g_checks++;                                                                                                    \
        if( !(cond) )                                                                                                  \
        {                                                                                                              \
            g_failed++;                                                                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, what);                                                       \
        }                                                                                                              \
    } while( 0 )

static void
make_dir(const char* path)
{
#ifdef _WIN32
    (void)mkdir(path);
#else
    (void)mkdir(path, 0755);
#endif
}

static void
write_file(
    const char* path,
    const char* text)
{
    FILE* f = fopen(path, "wb");
    if( !f )
    {
        printf("files_test: cannot write %s\n", path);
        exit(1);
    }
    fputs(text, f);
    fclose(f);
}

int
main(
    int argc,
    char** argv)
{
    char root[1024];
    char outside[1024];
    char path[1200];
    char out[2048];
    char why[256];

    if( argc < 2 )
    {
        printf("usage: files_test <scratch dir>\n");
        return 2;
    }
    /* The names alone. */
    CHECK(ToriRSMapEd_FilesRelOk("") == 1, "the root itself");
    CHECK(ToriRSMapEd_FilesRelOk("scripts/quests/quest_a/torirs/a.rs2") == 1, "a plain relative path");
    CHECK(ToriRSMapEd_FilesRelOk("scripts/areas/area_a/osrs243/a.loc") == 1, "a frozen revision's file is readable");
    CHECK(ToriRSMapEd_FilesRelOk("/etc/passwd") == 0, "an absolute POSIX path");
    CHECK(ToriRSMapEd_FilesRelOk("C:/Windows/win.ini") == 0, "a drive letter");
    CHECK(ToriRSMapEd_FilesRelOk("C:Windows") == 0, "a drive-relative path");
    CHECK(ToriRSMapEd_FilesRelOk("server\\scripts") == 0, "a backslash");
    CHECK(ToriRSMapEd_FilesRelOk("\\\\host\\share") == 0, "a UNC path");
    CHECK(ToriRSMapEd_FilesRelOk("../outside") == 0, "a leading ..");
    CHECK(ToriRSMapEd_FilesRelOk("server/../../outside") == 0, "a .. inside");
    CHECK(ToriRSMapEd_FilesRelOk("server/..") == 0, "a trailing ..");
    CHECK(ToriRSMapEd_FilesRelOk("./server") == 0, "a . component");
    CHECK(ToriRSMapEd_FilesRelOk("server//scripts") == 0, "an empty name");
    CHECK(ToriRSMapEd_FilesRelOk("server/") == 0, "a trailing /");
    CHECK(ToriRSMapEd_FilesRelOk("..hidden/a") == 1, "a name that only starts with dots is a name");

    /* A tree on disk, and a file beside it. */
    snprintf(root, sizeof(root), "%s/root", argv[1]);
    snprintf(outside, sizeof(outside), "%s/outside", argv[1]);
    make_dir(argv[1]);
    make_dir(root);
    make_dir(outside);
    snprintf(path, sizeof(path), "%s/server", root);
    make_dir(path);
    snprintf(path, sizeof(path), "%s/server/a.rs2", root);
    write_file(path, "[proc,a]\n");
    snprintf(path, sizeof(path), "%s/secret.txt", outside);
    write_file(path, "not yours\n");

    CHECK(ToriRSMapEd_FilesResolve(root, "server/a.rs2", 1, out, sizeof(out), why, sizeof(why)) == 1
              && strstr(out, "a.rs2") != NULL,
        "a file under the root resolves");
    CHECK(ToriRSMapEd_FilesResolve(root, "", 1, out, sizeof(out), why, sizeof(why)) == 1, "the root resolves");
    CHECK(ToriRSMapEd_FilesResolve(root, "server/missing.rs2", 1, out, sizeof(out), why, sizeof(why)) == -1,
        "a missing file is ABSENT, not refused");
    CHECK(ToriRSMapEd_FilesResolve(root, "../outside/secret.txt", 1, out, sizeof(out), why, sizeof(why)) == 0
              && out[0] == '\0',
        "a .. out of the root is refused before the disk is asked");
#ifndef _WIN32
    /* Links name their targets absolutely: a relative target is read from
     * the link's own folder. */
    {
        char* absolute = realpath(outside, NULL);
        if( absolute )
        {
            snprintf(outside, sizeof(outside), "%s", absolute);
            free(absolute);
        }
    }
    snprintf(path, sizeof(path), "%s/server/escape", root);
    (void)unlink(path);
    if( symlink(outside, path) == 0 )
    {
        CHECK(ToriRSMapEd_FilesResolve(root, "server/escape/secret.txt", 1, out, sizeof(out), why, sizeof(why)) == 0
                  && strstr(why, "outside") != NULL,
            "a link that leads out of the root is refused, however its name looks");
        CHECK(ToriRSMapEd_FilesResolve(root, "server/escape", 1, out, sizeof(out), why, sizeof(why)) == 0,
            "and so is the link itself (a folder outside)");
    }
    else
        printf("files_test: no symlink here; the link escape was not checked\n");
    snprintf(path, sizeof(path), "%s/server/inside", root);
    (void)unlink(path);
    {
        char* absolute = realpath(root, NULL);
        snprintf(out, sizeof(out), "%s/server", absolute ? absolute : root);
        free(absolute);
    }
    if( symlink(out, path) == 0 )
        CHECK(ToriRSMapEd_FilesResolve(root, "server/inside/a.rs2", 1, out, sizeof(out), why, sizeof(why)) == 1,
            "a link that stays inside the root is followed");
#else
    /* A junction, Windows' link anyone may make. One that leads out is
     * refused on every Windows; one that stays inside is followed where the
     * system can say where it leads (Vista on) and refused on XP. */
    {
        char command[2600];
        int const says = GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetFinalPathNameByHandleA") != NULL;

        snprintf(command, sizeof(command), "cd /d \"%s\\root\\server\" && (rmdir escape inside 2>nul & "
                 "mklink /J escape ..\\..\\outside >nul && mklink /J inside . >nul)", argv[1]);
        if( system(command) == 0 )
        {
            CHECK(ToriRSMapEd_FilesResolve(root, "server/escape/secret.txt", 1, out, sizeof(out), why, sizeof(why))
                      == 0,
                "a junction that leads out of the root is refused");
            CHECK(ToriRSMapEd_FilesResolve(root, "server/escape", 1, out, sizeof(out), why, sizeof(why)) == 0,
                "and so is the junction itself");
            CHECK(ToriRSMapEd_FilesResolve(root, "server/inside/a.rs2", 1, out, sizeof(out), why, sizeof(why)) == says,
                "a junction that stays inside is followed where the system can say so");
        }
        else
            printf("files_test: no mklink here; the junction escape was not checked\n");
    }
#endif
    printf("files_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
