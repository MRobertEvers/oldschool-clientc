/**
 * The save path, end to end through the real host: load a square from a content
 * tree, edit it, save, and read back what landed on disk.
 *
 * This is the half the codec tests cannot reach. They prove a square survives
 * parse -> emit; this proves the editor writes the file it meant to, writes
 * ONLY the half it changed, leaves an untouched square byte-identical, and
 * refuses to write at all without the session lock.
 *
 *   editor_save_test <scratch-dir> <source-jm2> <source-jl2>
 *
 * Writes only inside the scratch directory it is given.
 */

#include "editor/editor_alloc.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "editor/editor_jm2.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

/** mkdir -p, for the test's own scratch tree. */
static void
mkdir_p(const char* path)
{
    char buf[1300];

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p == '/' )
        {
            *p = '\0';
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    mkdir(buf, 0755);
}

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    char const* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

static char*
slurp(
    char const* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    if( !data || fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    *out_size = (size_t)size;
    return data;
}

static void
copy_file(
    char const* from,
    char const* to)
{
    size_t size = 0;
    char* data = slurp(from, &size);
    FILE* f;
    if( !data )
    {
        fprintf(stderr, "cannot read %s\n", from);
        exit(2);
    }
    f = fopen(to, "wb");
    if( !f )
    {
        fprintf(stderr, "cannot write %s\n", to);
        exit(2);
    }
    fwrite(data, 1, size, f);
    fclose(f);
    free(data);
}

int
main(
    int argc,
    char** argv)
{
    char maps_dir[1024];
    char jm2_path[1200];
    char jl2_path[1200];
    struct EditorHost host;
    struct Editor_Doc* doc;
    struct Editor_Square* square;
    struct EditorHost_Blob jm2 = { NULL, 0 };
    struct EditorHost_Blob jl2 = { NULL, 0 };
    size_t original_jl2_size = 0;
    char* original_jl2;

    if( argc < 4 )
    {
        fprintf(stderr, "usage: %s <scratch-dir> <source-jm2> <source-jl2>\n", argv[0]);
        return 2;
    }

    snprintf(maps_dir, sizeof(maps_dir), "%s/maps", argv[1]);
    snprintf(jm2_path, sizeof(jm2_path), "%s/m50_50.jm2", maps_dir);
    snprintf(jl2_path, sizeof(jl2_path), "%s/m50_50.jl2", maps_dir);
    copy_file(argv[2], jm2_path);
    copy_file(argv[3], jl2_path);
    original_jl2 = slurp(jl2_path, &original_jl2_size);

    Editor_HostOpenLocal(&host, argv[1], NULL);
    doc = calloc(1, sizeof(*doc));

    /* Saving must be refused before the lock is taken -- otherwise two sessions
     * could interleave writes into the same square. */
    check(
        host.vtable->square_save(host.user_data, 50, 50, "x", 1, NULL, 0) == EDITOR_HOST_LOCKED,
        "save is refused without the session lock");

    check(
        host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK,
        "the session lock can be taken");

    check(
        host.vtable->square_load(host.user_data, 50, 50, &jm2, &jl2) == EDITOR_HOST_OK,
        "the square loads");

    square = Editor_DocOpenSquare(doc, 50, 50);
    check(Editor_Jm2Parse(square, jm2.data, jm2.size).status == EDITOR_PARSE_OK, "jm2 parses");
    check(Editor_Jl2Parse(square, jl2.data, jl2.size).status == EDITOR_PARSE_OK, "jl2 parses");
    Editor_HostBlobFree(&jm2);
    Editor_HostBlobFree(&jl2);

    /* Edit one tile's underlay, and nothing else. */
    {
        struct Editor_Cmd command;
        int const index = Editor_TileIndex(20, 20, 0);

        memset(&command, 0, sizeof(command));
        Editor_CmdInitSquare(&command, EDITOR_CMD_TILE, 50, 50);
        command.u.tile.x = 20;
        command.u.tile.z = 20;
        command.u.tile.before = square->tiles[index];
        command.u.tile.after = command.u.tile.before;
        command.u.tile.after.underlay_id = 77;
        Editor_CmdApply(doc, &command, EDITOR_CMD_FORWARD);
    }

    check(square->dirty_map == 1, "the terrain half is dirty");
    check(square->dirty_loc == 0, "the loc half is NOT dirty");

    /* Write only the dirty half, exactly as Editor_SaveAll does. */
    {
        size_t length = Editor_Jm2Emit(square, NULL, 0);
        char* text = malloc(length + 1);
        Editor_Jm2Emit(square, text, length + 1);
        check(
            host.vtable->square_save(host.user_data, 50, 50, text, length, NULL, 0) ==
                EDITOR_HOST_OK,
            "the dirty half saves");
        free(text);
    }

    /* The untouched half must be byte-identical: rewriting it would show up as
     * a diff on placements the user never edited. */
    {
        size_t after_size = 0;
        char* after = slurp(jl2_path, &after_size);
        check(
            after && after_size == original_jl2_size &&
                memcmp(after, original_jl2, after_size) == 0,
            "the untouched .jl2 is byte-identical");
        free(after);
    }

    /* Read the saved file back and confirm the edit is in it -- and that it is
     * still parseable, which a half-written file would not be. */
    {
        struct Editor_Doc* reload = calloc(1, sizeof(*reload));
        struct Editor_Square* fresh;
        size_t size = 0;
        char* text = slurp(jm2_path, &size);

        fresh = Editor_DocOpenSquare(reload, 50, 50);
        check(
            text && Editor_Jm2Parse(fresh, text, size).status == EDITOR_PARSE_OK,
            "the saved square parses again");
        check(
            fresh->tiles[Editor_TileIndex(20, 20, 0)].underlay_id == 77,
            "the edit is on disk");
        check(
            fresh->tiles[Editor_TileIndex(21, 20, 0)].underlay_id ==
                square->tiles[Editor_TileIndex(21, 20, 0)].underlay_id,
            "a neighbouring tile is unchanged");
        free(text);
        Editor_DocFree(reload);
        free(reload);
    }

    /*
     * A PLACED loc reaches the .jl2 and parses back.
     *
     * The place tool (Editor_PanelPlaceLocAt) builds exactly this command --
     * has_after with no has_before -- so this covers the half of placement
     * that a silent bug would hurt most: an edit that looks right on screen,
     * because the scene was changed directly, but never reaches disk.
     */
    {
        struct Editor_Cmd place;
        size_t length;
        char* text;

        /* On a tile with no centrepiece: a tile holds one loc per shape, and
         * an add onto a taken one is refused (the place tool sends a replace
         * there). m50_50 has a shape-10 loc at (31, 29). */
        check(Editor_SquareLocFind(square, 0, 31, 30, 10) < 0, "(31, 30) holds no centrepiece");
        Editor_CmdInitSquare(&place, EDITOR_CMD_LOC, 50, 50);
        place.has_after = 1;
        place.u.loc.after.loc_id = 4321;
        place.u.loc.after.shape = 10;
        place.u.loc.after.rotation = 3;
        place.u.loc.after.level = 0;
        place.u.loc.after.x = 31;
        place.u.loc.after.z = 30;
        check(Editor_CmdApply(doc, &place, EDITOR_CMD_FORWARD) == 1, "the place applies");
        check(square->dirty_loc == 1, "placing a loc dirties the loc half");

        length = Editor_Jl2Emit(square, NULL, 0);
        text = malloc(length + 1);
        Editor_Jl2Emit(square, text, length + 1);
        check(
            host.vtable->square_save(host.user_data, 50, 50, NULL, 0, text, length) ==
                EDITOR_HOST_OK,
            "the placed loc saves");
        free(text);
    }

    {
        struct Editor_Doc* reload = calloc(1, sizeof(*reload));
        struct Editor_Square* fresh;
        size_t size = 0;
        char* text = slurp(jl2_path, &size);
        int found;

        fresh = Editor_DocOpenSquare(reload, 50, 50);
        check(
            text && Editor_Jl2Parse(fresh, text, size).status == EDITOR_PARSE_OK,
            "the saved .jl2 parses again");
        /* Searched by ID, not by tile: the square already carries locs, and a
         * tile-and-shape lookup can land on one that was always there --
         * which would pass whether or not the placement saved. */
        found = -1;
        for( int i = 0; i < fresh->loc_count; i++ )
            if( fresh->locs[i].loc_id == 4321 )
            {
                found = i;
                break;
            }
        check(found >= 0, "the placed loc is on disk");
        if( found >= 0 )
        {
            check(fresh->locs[found].x == 31 && fresh->locs[found].z == 30, "at the placed tile");
            check(fresh->locs[found].shape == 10, "with the placed shape");
            check(fresh->locs[found].rotation == 3, "and the placed rotation");
        }
        free(text);
        Editor_DocFree(reload);
        free(reload);
    }

    /* No temporary left behind: the atomic write renames onto the target. */
    {
        char temp_path[1300];
        FILE* f;
        snprintf(temp_path, sizeof(temp_path), "%s.tmp", jm2_path);
        f = fopen(temp_path, "rb");
        check(f == NULL, "no .tmp file is left behind");
        if( f )
            fclose(f);
    }

    /* A loc of ours is written by its name (docs/PACK_REVCONFIG.md, "Names,
     * not ids, on disk"): the host turns the name into the id the build gives
     * it (RSCache_NameIdsLoad: a pin, else the server-only id its place in
     * the tables gives it) on load and back into the name on save; Jagex's
     * locs stay numbers. A world's own square (maps/<world>/, the active
 * world's) reads the world's table (configs/<world>/loc.names) too. Every loc
     * a map places is client-visible, so pinned: a bare (server-only) name
     * would be in the band, which no client map can hold. */
    {
        char path[1300];
        FILE* f;
        struct EditorHost_Blob blob = { NULL, 0 };
        size_t size = 0;
        char* text;

        /* The fixture names its revision, t: its tables are in pack/t/. */
        snprintf(path, sizeof(path), "%s/meta.ini", argv[1]);
        f = fopen(path, "wb");
        assert(f);
        fputs("[cache]\nrev_name = t\n", f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/pack/t", argv[1]);
        mkdir_p(path);
        snprintf(path, sizeof(path), "%s/pack/t/loc.names", argv[1]);
        f = fopen(path, "wb");
        fputs("// ours\n65000=test_crate\n65001=root_bare\n", f);
        fclose(f);
        /* The world w1: its folder (a `.revision` marks it), its table, and
         * the pack revconfig that names it the active world. */
        snprintf(path, sizeof(path), "%s/configs/w1", argv[1]);
        mkdir_p(path);
        snprintf(path, sizeof(path), "%s/configs/w1/.revision", argv[1]);
        f = fopen(path, "wb");
        fputs("w1\n", f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/configs/w1/loc.names", argv[1]);
        f = fopen(path, "wb");
        fputs("65002=world_wall\n", f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/pack/w1", argv[1]);
        mkdir_p(path);
        snprintf(path, sizeof(path), "%s/pack/w1/pack_revconfig_w1.ini", argv[1]);
        f = fopen(path, "wb");
        fputs("[sources]\nconfigs = configs configs/w1\n", f);
        fclose(f);
        Editor_AllocSetPackRevconfig("pack_revconfig_w1.ini");
        snprintf(path, sizeof(path), "%s/maps/w1", argv[1]);
        mkdir_p(path);
        snprintf(path, sizeof(path), "%s/maps/w1/m40_90.jl2", argv[1]);
        f = fopen(path, "wb");
        fputs("// a world's square\n==== LOC ====\n0 2 12: world_wall 4 3\n0 3 3: test_crate 10\n0 4 4: 1234 10 1\n"
              "0 5 5: root_bare 10\n",
            f);
        fclose(f);

        check(host.vtable->doc_load(host.user_data, EDITOR_DOC_SQUARE, "maps/w1/m40_90", 1, &blob)
                      == EDITOR_HOST_OK
                  && blob.data
                  && strcmp(blob.data,
                         "// a world's square\n==== LOC ====\n0 2 12: 65002 4 3\n0 3 3: 65000 10\n0 4 4: 1234 10 1\n"
                         "0 5 5: 65001 10\n")
                         == 0,
            "a .jl2's loc names load as the ids their tables bind");
        if( blob.data )
        {
            check(host.vtable->doc_save(
                      host.user_data, EDITOR_DOC_SQUARE, "maps/w1/m40_90", 1, blob.data, blob.size)
                      == EDITOR_HOST_OK,
                "the world's square saves");
            text = slurp(path, &size);
            check(text
                      && strcmp(text,
                             "// a world's square\n==== LOC ====\n0 2 12: world_wall 4 3\n0 3 3: test_crate 10\n0 4 4: 1234 10 1\n"
                             "0 5 5: root_bare 10\n")
                             == 0,
                "a save writes the tree's locs by name and Jagex's by id");
            free(text);
        }
        Editor_HostBlobFree(&blob);

        f = fopen(path, "wb");
        fputs("==== LOC ====\n0 2 12: no_such_loc 4 3\n", f);
        fclose(f);
        check(host.vtable->doc_load(host.user_data, EDITOR_DOC_SQUARE, "maps/w1/m40_90", 1, &blob)
                  == EDITOR_HOST_IO_ERROR,
            "a loc name no table binds fails the load");
        Editor_HostBlobFree(&blob);
        Editor_AllocSetPackRevconfig(NULL);
    }

    host.vtable->session(host.user_data, 0);
    Editor_HostClose(&host);
    Editor_DocFree(doc);
    free(doc);
    free(original_jl2);

    printf("editor_save_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
