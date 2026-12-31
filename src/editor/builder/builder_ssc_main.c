/*
 * maped_script_check: the editor server's Check job (workbench 6.6,
 * torirsmaped/torirs_maped_build.h TORIRSMAPED_BUILD_CHECK), run by `make -C
 * src maped-script-check` (src/maped/records.mk) as its own process, so the
 * compile never runs on an editor's UI thread:
 *
 *   maped_script_check <sscompile> <content-root> <work-dir>
 *                      [--world <name> --pack <dir>...]
 *
 * Stages the files the world's lists name under <work-dir>/world_<world>
 * (the builders' stage, builder_ssc.h: never in the content tree), writes
 * every file the editor server left under <work-dir>/puts (its unsaved script
 * documents, by their path from the content root) over the stage and deletes
 * it, runs sscompile, and prints the job's lines (builder_ssc.h "AS A BUILD
 * JOB"). Exits 0 when the scripts compile, 1 when they do not, 2 when the
 * compiler could not run.
 *
 * --world: the editor serves a world (src/maped/live-editor.mk MAPED_WORLD),
 * and Check compiles what that world compiles -- its pack/<world>/
 * script.packsources against the --pack name tables (Builder_SscSetWorld);
 * without --world, the tree's own revision's (meta.ini's rev_name).
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "builder_ssc.h"

#include "editor/editor_host.h"
#include "mem/torirs_mem.h"
#include "platform/launch_sessions.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK_PATH_MAX 2048

static char*
read_whole(
    const char* path,
    size_t* out_length)
{
    FILE* file = fopen(path, "rb");
    long size;
    char* text;

    if( !file )
        return NULL;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    text = ToriMem_Alloc(ToriMem_Compiler(), (size_t)(size > 0 ? size : 0) + 1);
    assert(text);
    if( size > 0 && fread(text, 1, (size_t)size, file) != (size_t)size )
        size = 0;
    text[size > 0 ? size : 0] = '\0';
    fclose(file);
    *out_length = (size_t)(size > 0 ? size : 0);
    return text;
}

/* A problem of the world's lists, as one more diagnostic of the job: a list
 * line whose file is gone is an error (the build would stop on it), a file
 * in no revconfig a warning (nothing builds it). */
static void
list_problem(
    void* context,
    int is_error,
    const char* file,
    int line,
    const char* subject,
    const char* message)
{
    struct Builder_SscResult* result = context;

    (void)subject;
    struct Builder_SscDiag* diag;

    if( result->diag_count >= BUILDER_SSC_DIAGS_MAX )
    {
        result->diags_dropped += is_error;
        return;
    }
    diag = &result->diags[result->diag_count++];
    snprintf(diag->file, sizeof(diag->file), "%s", file);
    diag->line = line;
    diag->warning = !is_error;
    snprintf(diag->message, sizeof(diag->message), "%s", message);
}

/** Every file under `root`/`rel` onto the stage, then gone. Returns the
 *  count. */
static int
apply_puts(
    struct Builder_Ssc* ssc,
    const char* root,
    const char* rel)
{
    char dir_path[CHECK_PATH_MAX];
    DIR* dir;
    struct dirent* entry;
    int count = 0;

    snprintf(dir_path, sizeof(dir_path), "%s%s%s", root, rel[0] ? "/" : "", rel);
    dir = opendir(dir_path);
    if( !dir )
        return 0;
    while( (entry = readdir(dir)) != NULL )
    {
        char child_rel[CHECK_PATH_MAX];
        char child_path[CHECK_PATH_MAX * 2];
        struct stat st;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(child_rel, sizeof(child_rel), "%s%s%s", rel, rel[0] ? "/" : "", entry->d_name);
        snprintf(child_path, sizeof(child_path), "%s/%s", root, child_rel);
        if( stat(child_path, &st) != 0 )
            continue;
        if( S_ISDIR(st.st_mode) )
        {
            count += apply_puts(ssc, root, child_rel);
            continue;
        }
        {
            size_t length = 0;
            char* text = read_whole(child_path, &length);
            if( text && Builder_SscPut(ssc, child_rel, text, length) )
            {
                printf("check: unsaved %s over the stage\n", child_rel);
                count++;
            }
            else
                printf("warning: check: %s could not be put over the stage\n", child_rel);
            ToriMem_Free(ToriMem_Compiler(), text);
            unlink(child_path);
        }
    }
    closedir(dir);
    return count;
}

int
main(
    int argc,
    char** argv)
{
    struct Builder_Ssc* ssc;
    struct Builder_SscResult* result;
    char puts_dir[CHECK_PATH_MAX];
    char line[1024];
    int puts_count;
    const char* world = NULL;
    const char* packs[BUILDER_SSC_PACKS_MAX];
    int pack_count = 0;
    int usage = argc < 4;

    for( int i = 4; i < argc && !usage; i++ )
    {
        if( strcmp(argv[i], "--world") == 0 && i + 1 < argc )
            world = argv[++i];
        else if( strcmp(argv[i], "--pack") == 0 && i + 1 < argc && pack_count < BUILDER_SSC_PACKS_MAX )
            packs[pack_count++] = argv[++i];
        else
            usage = 1;
    }
    if( usage || (world && pack_count == 0) )
    {
        fprintf(stderr, "usage: %s <sscompile> <content-root> <work-dir> [--world <name> --pack <dir>...]\n",
            argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    /* sscompile starts through this platform's spawner. */
    Builder_SscSetSpawner(LaunchSessions_SystemSpawner());
    ssc = ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*ssc));
    assert(ssc);
    result = ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*result));
    assert(result);
    if( !Builder_SscInit(ssc, argv[1], argv[2], argv[3]) )
    {
        printf("check: sscompile could not run (the work dir %s is inside the content tree, the tree names no revision "
               "with a pack/<rev>/script.packsources, or a path is too long)\n",
            argv[3]);
        return 2;
    }
    if( world )
    {
        if( !Builder_SscSetWorld(ssc, world, packs, pack_count) )
        {
            printf("check: world %s has no %s/pack/%s/script.packsources: nothing it compiles is known\n", world,
                argv[2], world);
            return 2;
        }
        printf("check: world %s: compiling exactly %s\n", world, ssc->sources);
    }
    printf("check: staging what %s's lists name under %s\n", ssc->world, ssc->stage);
    if( !Builder_SscStage(ssc) )
    {
        printf("check: sscompile could not run (no binary or stage)\n");
        return 2;
    }
    printf("check: staged (copied %d, dropped %d, kept %d)\n", ssc->last_copied, ssc->last_dropped, ssc->last_kept);
    snprintf(puts_dir, sizeof(puts_dir), "%s/puts", argv[3]);
    puts_count = apply_puts(ssc, puts_dir, "");
    if( puts_count )
        printf("check: %d unsaved script(s) over the stage\n", puts_count);
    printf("check: compiling (sscompile)\n");
    (void)Builder_SscRun(ssc, BUILDER_SSC_COMPILE, result);
    /* The world's lists against its own folders: a line whose file is gone
     * and a file no list names are said here, before a Submit's build trips
     * over the first or silently leaves out the second. */
    if( world && (result->status == BUILDER_SSC_OK || result->status == BUILDER_SSC_FAILED) )
    {
        int const errors = Editor_HostListsCheck(argv[2], world, list_problem, result);

        printf("check: world %s: its lists checked against its own folders (%d error(s))\n", world, errors);
        if( errors > 0 )
            result->status = BUILDER_SSC_FAILED;
    }
    for( int i = 0; i < result->diag_count; i++ )
    {
        Builder_SscFormatDiag(&result->diags[i], line, sizeof(line));
        printf("%s\n", line);
    }
    if( result->diags_dropped )
        printf("check: %d more diagnostic(s) in %s\n", result->diags_dropped, result->log_path);
    if( result->summary[0] )
        printf("check: sscompile: %s\n", result->summary);
    Builder_SscFormatSummary(result, line, sizeof(line));
    printf("%s\n", line);
    return result->status == BUILDER_SSC_OK ? 0 : result->status == BUILDER_SSC_FAILED ? 1 : 2;
}
