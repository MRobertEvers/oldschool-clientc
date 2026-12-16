/**
 * The Minimap view's edits, as the documents they change (design doc "The
 * minimap view" > "What each minimap edit writes"), on an embedded
 * ToriRSMapEd over a scratch tree, each submitted as the command the panel
 * builds and saved:
 *
 *   Paint floor     a TILE command: the tile's floor id in the .jm2
 *   Place icon      a LOC add, shape 22 rotation 0: a line in the .jl2
 *   Recolour floor  CFG_FIELD colour= on "underlay:<name>" and blendcolour=
 *                   on "overlay:<name>": the world's copy of the record
 *                   (configs/<world>/<name>.<type>), the revision's
 *                   all.<type> untouched
 *   Scenery symbol  CFG_FIELD mapscene= on "loc:<name>": the world's copy
 *   New icon type   SAVE_AS of a marker loc, then CFG_FIELD mapfunction=
 *
 * and the record edits refused on a labelled revision (osrs243 frozen).
 *
 * argv: <scratch-dir> <source-jm2> <source-jl2>
 */

#include "editor/test/editor_test_lists.h"
#include "editor/editor_alloc.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "editor/editor_jm2.h"
#include "editor/panels/edpanel_ops.h"
#include "torirsmaped/torirs_maped.h"

#include <errno.h>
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
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

static char*
slurp(const char* path)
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
    return data;
}

static void
mkdir_p(const char* path)
{
    char buf[1400];
    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
#ifdef _WIN32
        (void)mkdir(buf);
#else
        (void)mkdir(buf, 0755);
#endif
        *p = '/';
    }
#ifdef _WIN32
    (void)mkdir(buf);
#else
    (void)mkdir(buf, 0755);
#endif
}

/** Write `text` to `root`/`relative`, making its directories. */
static void
put(
    const char* root,
    const char* relative,
    const char* text)
{
    char path[1400];
    char dir[1400];
    char* slash;
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    snprintf(dir, sizeof(dir), "%s", path);
    slash = strrchr(dir, '/');
    if( slash )
    {
        *slash = '\0';
        mkdir_p(dir);
    }
    f = fopen(path, "wb");
    if( !f || fwrite(text, 1, strlen(text), f) != strlen(text) )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fclose(f);
}

static void
copy_into(
    const char* from,
    const char* root,
    const char* relative)
{
    char* data = slurp(from);
    if( !data )
    {
        fprintf(stderr, "cannot read %s\n", from);
        exit(2);
    }
    put(root, relative, data);
    free(data);
}

/** Whether root/relative holds exactly `text`. */
static int
file_is(
    const char* root,
    const char* relative,
    const char* text)
{
    char path[1400];
    char* data;
    int same;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    data = slurp(path);
    same = data && strcmp(data, text) == 0;
    free(data);
    return same;
}

/** `root`/`relative` holds `needle`. */
static int
file_has(
    const char* root,
    const char* relative,
    const char* needle)
{
    char path[1400];
    char* data;
    int found;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    data = slurp(path);
    found = data && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static void
drain(struct EditorHost* host)
{
    struct EditorHostMapEdFacts sink;
    memset(&sink, 0, sizeof(sink));
    (void)Editor_HostMapEdDrainFacts(host, &sink);
}

/** DOC_OPEN a record so the authority holds it, as edp_ensure_doc does. */
static int
open_record(
    struct EditorHost* host,
    const char* key)
{
    struct EditorHost_DocText text;
    int ok = Editor_HostMapEdDocOpen(host, EDITOR_DOC_CFG, key, &text) == EDITOR_HOST_OK;
    Editor_HostDocTextFree(&text);
    return ok;
}

/** The CFG_FIELD edp_record_field_set submits (edpanel_common.c). */
static enum EditorHost_Status
set_field(
    struct EditorHost* host,
    const char* doc_key,
    const char* key,
    const char* before,
    const char* after)
{
    struct Editor_Cmd field;
    Editor_CmdInit(&field, EDITOR_DOC_CFG, doc_key, EDITOR_CMD_CFG_FIELD);
    field.has_before = before != NULL;
    field.has_after = 1;
    snprintf(field.u.cfg_field.key, sizeof(field.u.cfg_field.key), "%s", key);
    snprintf(field.u.cfg_field.before, sizeof(field.u.cfg_field.before), "%s", before ? before : "");
    snprintf(field.u.cfg_field.after, sizeof(field.u.cfg_field.after), "%s", after);
    return Editor_HostMapEdCmd(host, &field);
}

static const char k_all_underlay[] = "// the revision's\n\n[underlay_4]\ncolour=0x445566\n";
static const char k_all_overlay[] = "// the revision's\n\n[overlay_2]\ncolour=0xAAAAAA\ntexture=default\n"
                                    "blendcolour=default\n";
static const char k_all_loc[] = "// the revision's\n\n[marker_shop]\nname=Shop marker\nshape=22\nmapfunction=5\n\n"
                                "[barrel]\nname=Barrel\nmapscene=default\n";

/** The tree: a revision osrs243 and a world wt over it (pack/wt names its
 *  folder), m50_50 in maps/. */
static void
make_tree(
    const char* root,
    const char* jm2,
    const char* jl2)
{
    put(root, "meta.ini", "[cache]\nrev_name = osrs243\n[worlds]\nlist = osrs243 wt\n");
    /* The revision's records, each whole in its home (organized: the lists
     * name no export). */
    put(root, "server/scripts/osrs243/floors/configs/underlay.underlay", k_all_underlay);
    put(root, "server/scripts/osrs243/floors/configs/overlay.overlay", k_all_overlay);
    put(root, "server/scripts/osrs243/general/configs/markers.loc", k_all_loc);
    put(root, "server/scripts/osrs243/general/configs/mapelement.mapelement", "[mapelement_5]\nsprite=10\n");
    /* The loc register: respawnrate is a field only the server reads. */
    put(root, "fields/loc.ini", "[loc.respawnrate]\ntype = int\n");
    /* The revision's id tables. */
    put(root, "pack/osrs243/underlay.pack", "4=underlay_4\n");
    put(root, "pack/osrs243/overlay.pack", "2=overlay_2\n");
    put(root, "pack/osrs243/loc.pack", "1=marker_shop\n2=barrel\n");
    put(root, "pack/osrs243/mapelement.pack", "5=mapelement_5\n");
    /* The world's tables restate every name it packs (pack/<world>/<type>.pack). */
    put(root, "pack/wt/underlay.pack", "4=underlay_4\n");
    put(root, "pack/wt/overlay.pack", "2=overlay_2\n");
    put(root, "pack/wt/loc.pack", "1=marker_shop\n2=barrel\n");
    put(root, "pack/wt/mapelement.pack", "5=mapelement_5\n");
    put(root, "configs/wt/.revision", "w\n");
    /* The world's tables restate every name it packs (pack/<world>/<type>.pack). */
    put(root, "pack/wt/underlay.pack", "4=underlay_4\n");
    put(root, "pack/wt/overlay.pack", "2=overlay_2\n");
    put(root, "pack/wt/loc.pack", "1=marker_shop\n2=barrel\n");
    put(root, "pack/wt/mapelement.pack", "5=mapelement_5\n");
    put(root, "pack/wt/pack_revconfig_wt.ini", "[sources]\nconfigs = configs/osrs243 configs/wt\n");
    put(root, "pack/osrs243/pack_revconfig_osrs243.ini", "[sources]\nconfigs = configs/osrs243\n");
    copy_into(jm2, root, "maps/m50_50.jm2");
    copy_into(jl2, root, "maps/m50_50.jl2");
    /* Each revconfig's record lists (editor/editor_records.h): wt names the
     * revision's files and its own. */
    editor_test_lists_write(root, "osrs243");
    editor_test_lists_write(root, "wt");
}

/** Paint floor and Place icon: the square's documents, in the tree. */
static void
test_square_edits(const char* root)
{
    struct EditorHost host;
    struct EditorHost_Blob jm2 = { NULL, 0 };
    struct EditorHost_Blob jl2 = { NULL, 0 };
    struct Editor_Doc* doc = malloc(sizeof(*doc));
    struct Editor_Square* square;
    struct Editor_Cmd cmd;
    int dirty_map = 0;
    int dirty_loc = 0;

    if( !doc )
        abort();
    Editor_DocInit(doc, NULL);
    check(Editor_HostOpenMapEdEmbed(&host, root, NULL) == 1, "square: the embedded server opens the tree");
    check(Editor_HostMapEdSquareOpen(&host, 50, 50, &jm2, &jl2, &dirty_map, &dirty_loc) == EDITOR_HOST_OK,
        "square: m50_50 opens");
    square = Editor_DocOpenSquare(doc, 50, 50);
    check(square && Editor_Jm2Parse(square, jm2.data, jm2.size).status == EDITOR_PARSE_OK
              && Editor_Jl2Parse(square, jl2.data, jl2.size).status == EDITOR_PARSE_OK,
        "square: its .jm2 and .jl2 parse");
    Editor_HostBlobFree(&jm2);
    Editor_HostBlobFree(&jl2);

    /* Paint floor: the Palette's underlay 9 on tile (5, 6) level 0. */
    Editor_CmdInitSquare(&cmd, EDITOR_CMD_TILE, 50, 50);
    cmd.has_before = 1;
    cmd.has_after = 1;
    cmd.u.tile.level = 0;
    cmd.u.tile.x = 5;
    cmd.u.tile.z = 6;
    cmd.u.tile.before = square->tiles[Editor_TileIndex(5, 6, 0)];
    cmd.u.tile.after = cmd.u.tile.before;
    cmd.u.tile.after.underlay_id = 9;
    cmd.u.tile.after.has_overlay = 0;
    cmd.u.tile.after.overlay_id = 0;
    check(Editor_HostMapEdCmd(&host, &cmd) == EDITOR_HOST_OK, "paint floor: the TILE command is accepted");

    /* Place icon: marker loc 7777 as ground decoration at (10, 12), built
     * by the place the panel calls (edp_locs_place -> Editor_LocOpsPlace). */
    {
        struct Editor_LocOpResult result;
        memset(&result, 0, sizeof(result));
        check(Editor_LocOpsPlace(doc, 7777, 22, 0, 50 * 64 + 10, 50 * 64 + 12, 0, &cmd, 1, &result) == 1,
            "place icon: the place builds one command");
        check(Editor_HostMapEdCmd(&host, &cmd) == EDITOR_HOST_OK, "place icon: the LOC command is accepted");
    }
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_SQUARE, "m50_50") == 1, "square: SAVE writes it");
    drain(&host);
    check(file_has(root, "maps/m50_50.jm2", "0 5 6:") && file_has(root, "maps/m50_50.jm2", " u9"),
        "paint floor: the .jm2 line of tile 0 5 6 names underlay 9");
    check(file_has(root, "maps/m50_50.jl2", "0 10 12: 7777 22"),
        "place icon: the .jl2 places loc 7777 as shape 22 at 0 10 12");
    Editor_HostClose(&host);
    Editor_DocFree(doc);
    free(doc);
}

/** The record edits on the world wt: the world's version of the revision's
 *  file, the revision's file untouched. */
static void
test_record_edits(const char* root)
{
    struct EditorHost host;
    int id = -1;

    Editor_AllocSetPackRevconfig("pack_revconfig_wt.ini");
    Editor_AllocSetActiveWorld(root);
    check(Editor_AllocActiveWorld() && strcmp(Editor_AllocActiveWorld(), "wt") == 0, "world: wt is the active world");
    check(Editor_HostOpenMapEdEmbed(&host, root, NULL) == 1, "world: the embedded server opens the tree");

    /* Recolour an underlay: its minimap colour is colour=. */
    check(open_record(&host, "underlay:underlay_4"), "recolour: the underlay record opens (the revision's block)");
    check(set_field(&host, "underlay:underlay_4", "colour", "0x445566", "0x123456") == EDITOR_HOST_OK,
        "recolour underlay: CFG_FIELD colour= is accepted");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_CFG, "underlay:underlay_4") == 1, "recolour underlay: SAVE writes it");
    drain(&host);
    check(file_has(root, "server/scripts/wt/floors/configs/underlay.underlay", "[underlay_4]")
              && file_has(root, "server/scripts/wt/floors/configs/underlay.underlay", "colour=0x123456"),
        "recolour underlay: the world's version of the revision's underlay file has colour=0x123456");
    check(file_has(root, "server/scripts/osrs243/floors/configs/underlay.underlay", "colour=0x445566"),
        "recolour underlay: the revision's file is untouched");
    check(file_has(root, "pack/wt/underlay.packsources", "server/scripts/wt/floors/configs/underlay.underlay")
              && file_has(root, "pack/wt/underlay.packsources",
                  "// version of server/scripts/osrs243/floors/configs/underlay.underlay hash ")
              && !file_has(root, "pack/wt/underlay.packsources", "\nserver/scripts/osrs243/floors/configs/underlay.underlay\n"),
        "recolour underlay: the world's list names its version, under a version note, in place of the revision's file");

    /* Recolour an overlay: its minimap colour is blendcolour=. */
    check(open_record(&host, "overlay:overlay_2"), "recolour: the overlay record opens");
    check(set_field(&host, "overlay:overlay_2", "blendcolour", "default", "0x00FF00") == EDITOR_HOST_OK,
        "recolour overlay: CFG_FIELD blendcolour= is accepted");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_CFG, "overlay:overlay_2") == 1, "recolour overlay: SAVE writes it");
    drain(&host);
    check(file_has(root, "server/scripts/wt/floors/configs/overlay.overlay", "blendcolour=0x00FF00")
              && file_has(root, "server/scripts/wt/floors/configs/overlay.overlay", "colour=0xAAAAAA"),
        "recolour overlay: the world's version has blendcolour=0x00FF00 and keeps colour=");
    check(file_has(root, "server/scripts/osrs243/floors/configs/overlay.overlay", "blendcolour=default"),
        "recolour overlay: the revision's file is untouched");

    /* Scenery symbol: mapscene= on the loc type. */
    check(open_record(&host, "loc:barrel"), "mapscene: the loc record opens");
    check(set_field(&host, "loc:barrel", "mapscene", "default", "7") == EDITOR_HOST_OK,
        "mapscene: CFG_FIELD mapscene= is accepted");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_CFG, "loc:barrel") == 1, "mapscene: SAVE writes it");
    drain(&host);
    check(file_has(root, "server/scripts/wt/general/configs/markers.loc", "mapscene=7"),
        "mapscene: the world's version of markers.loc has mapscene=7");

    /* The world's own files keep the revision's names and ids: its id
     * tables already restate them, and are not written. */
    check(file_is(root, "pack/wt/underlay.pack", "4=underlay_4\n") && file_is(root, "pack/wt/loc.pack", "1=marker_shop\n2=barrel\n"),
        "recolour, mapscene: the world's id tables are not written");

    /* New icon type: Copy to new of the marker, then its mapfunction=. The
     * copy waits for the catalog index (SAVE_AS answers BUSY until then). */
    {
        enum EditorHost_Status status = EDITOR_HOST_BUSY;
        for( int tries = 0; tries < 1500 && status == EDITOR_HOST_BUSY; tries++ )
        {
            status = Editor_HostMapEdSaveAs(&host, EDITOR_DOC_CFG, "loc:marker_shop", "loc:marker_mine", &id);
            if( status == EDITOR_HOST_BUSY )
            {
                drain(&host);
#ifdef _WIN32
                Sleep(10);
#else
                usleep(10000);
#endif
            }
        }
        char what[160];
        snprintf(what, sizeof(what), "new icon type: SAVE_AS of the marker makes loc:marker_mine (status %d, id %d)",
            (int)status, id);
        check(status == EDITOR_HOST_OK && id >= 0, what);
    }
    drain(&host);
    check(open_record(&host, "loc:marker_mine@world:wt/marker_mine.loc"), "new icon type: the copy opens (the world record's key)");
    check(set_field(&host, "loc:marker_mine@world:wt/marker_mine.loc", "mapfunction", "5", "6") == EDITOR_HOST_OK,
        "new icon type: CFG_FIELD mapfunction= is accepted");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_CFG, "loc:marker_mine@world:wt/marker_mine.loc") == 1, "new icon type: SAVE writes it");
    drain(&host);
    check(file_has(root, "configs/wt/marker_mine.loc", "[marker_mine]")
              && file_has(root, "configs/wt/marker_mine.loc", "mapfunction=6")
              && file_has(root, "configs/wt/marker_mine.loc", "name=Shop marker"),
        "new icon type: configs/wt/marker_mine.loc is the marker's copy with mapfunction=6");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_TEXT, "table:wt/loc") == 1, "new icon type: the world's table saves");
    drain(&host);
    check(file_has(root, "pack/wt/loc.pack", "=marker_mine\n") && !file_has(root, "pack/osrs243/loc.pack", "marker_mine"),
        "new icon type: its id is appended to the world's table, not the revision's");
    {
        char what[64];
        enum EditorHost_Status status =
            Editor_HostMapEdSaveAs(&host, EDITOR_DOC_CFG, "mapelement:mapelement_5", "mapelement:my_element", &id);
        snprintf(what, sizeof(what), "a new mapelement is refused (status %d)", (int)status);
        check(status != EDITOR_HOST_OK, what);
    }
    Editor_HostClose(&host);

    /* On a labelled revision every record edit is refused (frozen). */
    Editor_AllocSetPackRevconfig("pack_revconfig_osrs243.ini");
    Editor_AllocSetActiveWorld(root);
    check(Editor_AllocIsLabelledRevision(Editor_AllocPackRevconfigLabel()), "osrs243: a labelled revision");
    check(Editor_HostOpenMapEdEmbed(&host, root, NULL) == 1, "osrs243: the embedded server opens the tree");
    {
        enum EditorHost_Status status =
            Editor_HostMapEdSaveAs(&host, EDITOR_DOC_CFG, "loc:marker_shop", "loc:marker_rev", &id);
        check(status != EDITOR_HOST_OK, "osrs243: a new icon type (SAVE_AS) is refused");
    }
    /* Its own record block takes a field only the server reads: the client
     * lines stay byte-equal to the cache's (Editor_CfgClientDiff). */
    check(open_record(&host, "loc:barrel"), "osrs243: the barrel opens (the revision's own block)");
    check(set_field(&host, "loc:barrel", "respawnrate", NULL, "50") == EDITOR_HOST_OK,
        "osrs243: CFG_FIELD respawnrate= (a server field) is accepted");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_CFG, "loc:barrel") == 1, "osrs243: a server-field edit of its own block saves");
    drain(&host);
    check(file_has(root, "server/scripts/osrs243/general/configs/markers.loc", "[barrel]\nname=Barrel\nmapscene=default\nrespawnrate=50\n"),
        "osrs243: the server field is in the block, its client lines byte-equal");
    /* A client key: refused, the file as it was. */
    check(set_field(&host, "loc:barrel", "name", "Barrel", "Keg") == EDITOR_HOST_OK, "osrs243: CFG_FIELD name= is accepted");
    check(Editor_HostMapEdSave(&host, EDITOR_DOC_CFG, "loc:barrel") != 1,
        "osrs243: a client-key edit of its own block is refused (the log names the key: 'name')");
    drain(&host);
    check(file_has(root, "server/scripts/osrs243/general/configs/markers.loc", "name=Barrel")
              && !file_has(root, "server/scripts/osrs243/general/configs/markers.loc", "Keg"),
        "osrs243: the refused save wrote nothing");
    Editor_HostClose(&host);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

int
main(
    int argc,
    char** argv)
{
    if( argc != 4 )
    {
        fprintf(stderr, "usage: minimap_edits_test <scratch-dir> <source-jm2> <source-jl2>\n");
        return 2;
    }
    make_tree(argv[1], argv[2], argv[3]);
    test_square_edits(argv[1]);
    test_record_edits(argv[1]);
    printf("minimap_edits_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
