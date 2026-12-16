/**
 * Where a record is, from the lists (editor/editor_records.h), and where the
 * local host reads and writes a record's base block:
 *
 *   editor_records_lookup_test <scratch-dir>
 *
 *   revision   the revision's session: a record is stated once, whole, by
 *              one listed file, read and saved in place; a record no listed
 *              file states is a new record in the revision's own place
 *              (editor_worldfile.h RECORD, scripts/npc/<rev>/<name>.npc),
 *              which joins the list in the same save; an emptied record
 *              document (a Copy to new undone) takes the block out, and a
 *              file left with nothing goes with its list line; a record two
 *              listed files state is refused, nothing written;
 *   a world    on the revision: a record's edit (a file the revision's list
 *              names) makes the world a new file with the whole file
 *              (editor_worldfile.h Editor_WorldFileNew), whose line takes the
 *              revision file's in the world's list under the provenance note;
 *              the next edit writes that file in place; a file already at the
 *              new file's path that no list names is passed over; one the
 *              list names takes the other file's blocks; a record no file
 *              states is the world's new record; the revision's files are
 *              never written;
 *   shared     two worlds' lists name one file: the owner's rule, from the
 *              lists alone (files at paths that say nothing, or the wrong
 *              thing, about whose they are): a file no other list names is
 *              written in place; a shared one gets the world a new file, its
 *              line swapped, the other world's list and the file unchanged.
 */

#include "editor/editor_alloc.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "editor/editor_records.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <direct.h>
#define lookup_mkdir(p) _mkdir(p)
#else
#define lookup_mkdir(p) mkdir((p), 0755)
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
            lookup_mkdir(buf);
            *p = '/';
        }
    }
    lookup_mkdir(buf);
}

static void
put(
    const char* root,
    const char* rel,
    const char* text)
{
    char path[1300];
    char dir[1300];
    char* slash;
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    snprintf(dir, sizeof(dir), "%s", path);
    slash = strrchr(dir, '/');
    assert(slash);
    *slash = '\0';
    mkdir_p(dir);
    f = fopen(path, "wb");
    assert(f);
    fputs(text, f);
    fclose(f);
}

/* The file's text ("" when absent), in one of two static buffers. */
static const char*
slurp(
    const char* root,
    const char* rel)
{
    static char text[2][8192];
    static int which;
    char path[1300];
    FILE* f;
    size_t n;
    char* out = text[which];

    which ^= 1;
    snprintf(path, sizeof(path), "%s/%s", root, rel);
    f = fopen(path, "rb");
    if( !f )
        return "";
    n = fread(out, 1, sizeof(text[0]) - 1, f);
    fclose(f);
    out[n] = '\0';
    return out;
}

static int
exists(
    const char* root,
    const char* rel)
{
    char path[1300];
    struct stat st;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    return stat(path, &st) == 0;
}

static void
remove_rel(
    const char* root,
    const char* rel)
{
    char path[1300];

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    remove(path);
}

static int
saved(const char* rel)
{
    for( int i = 0; i < Editor_HostLocalSavedCount(); i++ )
        if( strcmp(Editor_HostLocalSaved(i), rel) == 0 )
            return 1;
    return 0;
}

static enum EditorHost_Status
load(
    struct EditorHost* host,
    const char* key,
    char* out,
    size_t out_size)
{
    struct EditorHost_Blob blob = { NULL, 0 };
    enum EditorHost_Status status = host->vtable->doc_load(host->user_data, EDITOR_DOC_CFG, key, 0, &blob);

    out[0] = '\0';
    if( status == EDITOR_HOST_OK )
        snprintf(out, out_size, "%.*s", (int)blob.size, blob.data);
    Editor_HostBlobFree(&blob);
    return status;
}

static enum EditorHost_Status
save(
    struct EditorHost* host,
    const char* key,
    const char* text)
{
    return host->vtable->doc_save(host->user_data, EDITOR_DOC_CFG, key, 0, text, text ? strlen(text) : 0);
}

static void
test_revision(const char* scratch)
{
    char root[1100];
    char rel[600];
    char text[1024];
    struct EditorHost host;
    struct Editor_RecordsPlace places[4];
    int const npc = Editor_RecordsType("npc", 3);
    static const char k_home[] = "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=2\nwanderrange=4\n";
    static const char k_list[] = "// org\nscripts/areas/farm/org/farm.npc\nscripts/npc/org/rat.npc\n";

    snprintf(root, sizeof(root), "%s/revision", scratch);
    put(root, "meta.ini", "[cache]\nrev_name = org\n\n[worlds]\nlist = org farmworld\n");
    put(root, "pack/org/npc.pack", "0=rat_2\n1=goblin\n");
    put(root, "scripts/areas/farm/org/farm.npc", k_home);
    put(root, "scripts/npc/org/rat.npc", "[rat_2]\nname=Rat\nvislevel=1\n");
    put(root, "pack/org/npc.packsources", k_list);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
    Editor_RecordsReset();

    check(Editor_RecordsBase(root, npc, "goblin", places) && strcmp(places[0].rel, "scripts/areas/farm/org/farm.npc") == 0
              && places[0].line == 3,
        "revision: goblin's one listed file, at its header's line");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:goblin", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/areas/farm/org/farm.npc") == 0,
        "revision: npc:goblin's document is that file's block");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:sheep", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/npc/org/sheep.npc") == 0,
        "revision: a record no listed file states is a new record in the revision's own place");
    check(!Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:goblin@scripts/areas/farm/org/farm.npc", 0, rel, sizeof(rel)),
        "revision: a key that names a file is no key (a record is found by the lists)");

    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "revision: the session lock");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_OK
              && strcmp(text, "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=4\n") == 0,
        "revision: the record's whole block is read from its file");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/areas/farm/org/farm.npc"),
                     "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n")
                     == 0
              && strcmp(slurp(root, "pack/org/npc.packsources"), k_list) == 0,
        "revision: its record saves in place, no list changes");

    /* A new record (Copy to new): its own file, its line in the same save. */
    check(load(&host, "npc:sheep", text, sizeof(text)) == EDITOR_HOST_ABSENT, "revision: a new record has no block yet");
    check(save(&host, "npc:sheep", "[sheep]\nname=Sheep\nvislevel=3\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/npc/org/sheep.npc"), "[sheep]\nname=Sheep\nvislevel=3\n") == 0,
        "revision: the new record is one whole record in scripts/npc/org/sheep.npc");
    check(strcmp(slurp(root, "pack/org/npc.packsources"),
              "// org\nscripts/areas/farm/org/farm.npc\nscripts/npc/org/rat.npc\nscripts/npc/org/sheep.npc\n")
              == 0,
        "revision: its file joins the list in its sorted place");
    check(saved("scripts/npc/org/sheep.npc") && saved("pack/org/npc.packsources"),
        "revision: the save names the file and the list it wrote");
    check(Editor_RecordsWhere(root, npc, "sheep", places, 4) == 1
              && strcmp(places[0].rel, "scripts/npc/org/sheep.npc") == 0,
        "revision: the lookup finds it in its file at once, stated once");

    /* The copy undone: its document is empty; the save leaves neither the
     * file nor its line. */
    check(save(&host, "npc:sheep", "") == EDITOR_HOST_OK && !exists(root, "scripts/npc/org/sheep.npc"),
        "revision: an emptied new record's save removes its file");
    check(strcmp(slurp(root, "pack/org/npc.packsources"), k_list) == 0,
        "revision: and its list line");
    check(Editor_RecordsWhere(root, npc, "sheep", places, 4) == 0, "revision: the lookup no longer finds it");
    /* Made and undone before any save: nothing is written. */
    check(save(&host, "npc:lamb", "") == EDITOR_HOST_OK && !exists(root, "scripts/npc/org/lamb.npc")
              && strcmp(slurp(root, "pack/org/npc.packsources"), k_list) == 0,
        "revision: an empty new record's save writes no file and no line");
    /* A record in a file with other blocks: only its block goes. */
    put(root, "scripts/npc/org/rat.npc", "[rat_2]\nname=Rat\nvislevel=1\n\n[rat_3]\nname=Rat\nvislevel=2\n");
    Editor_RecordsReset();
    check(save(&host, "npc:rat_3", "") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/npc/org/rat.npc"), "[rat_2]\nname=Rat\nvislevel=1\n\n") == 0
              && strcmp(slurp(root, "pack/org/npc.packsources"), k_list) == 0,
        "revision: an emptied record leaves its file's other blocks and its line");

    /* Stated by two listed files: the packer refuses it, and so does a save. */
    put(root, "scripts/areas/pen/org/pen.npc", "[goblin]\nname=Goblin\nvislevel=9\n");
    put(root, "pack/org/npc.packsources",
        "// org\nscripts/areas/farm/org/farm.npc\nscripts/areas/pen/org/pen.npc\nscripts/npc/org/rat.npc\n");
    Editor_RecordsReset();
    check(Editor_RecordsWhere(root, npc, "goblin", places, 4) == 2, "revision: both listed files state goblin");
    check(!Editor_RecordsBase(root, npc, "goblin", places), "revision: so it has no one file");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_REFUSED
              && save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=1\n") == EDITOR_HOST_REFUSED,
        "revision: a record two listed files state is refused");
    check(strstr(slurp(root, "scripts/areas/farm/org/farm.npc"), "wanderrange=6") != NULL
              && strcmp(slurp(root, "scripts/areas/pen/org/pen.npc"), "[goblin]\nname=Goblin\nvislevel=9\n") == 0,
        "revision: neither file is written");
    put(root, "pack/org/npc.packsources", k_list);
    remove_rel(root, "scripts/areas/pen/org/pen.npc");
    Editor_RecordsReset();
    Editor_HostClose(&host);
}

static void
test_world(const char* scratch)
{
    char root[1100];
    char rel[600];
    char text[1024];
    struct EditorHost host;
    struct Editor_RecordsPlace places[4];
    int const npc = Editor_RecordsType("npc", 3);
    const char* list;
    char list_kept[4096];

    /* The revision's tree above, and a world farmworld over it naming its files. */
    snprintf(root, sizeof(root), "%s/revision", scratch);
    put(root, "pack/farmworld/pack_revconfig_farmworld.ini", "[sources]\nrev = org\n");
    put(root, "pack/farmworld/npc.packsources",
        "// farmworld\nscripts/areas/farm/org/farm.npc\nscripts/npc/org/rat.npc\n");
    Editor_AllocSetPackRevconfig("pack_revconfig_farmworld.ini");
    check(Editor_AllocSetActiveWorld(root) == EDITOR_ALLOC_WORLD_OWN, "world: farmworld is an own world");
    Editor_RecordsReset();

    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:goblin", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/areas/farm/farmworld/farm.npc") == 0,
        "world: a revision record's document saves to the world's own file, the same feature and name");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:sheep", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/npc/farmworld/sheep.npc") == 0,
        "world: a record no listed file states is the world's own, in scripts/npc/farmworld/");
    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "world: the session lock");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_OK
              && strcmp(text, "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n") == 0,
        "world: before the version, the revision's block is read");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=5\nwanderrange=6\n") == EDITOR_HOST_OK,
        "world: the save is accepted");
    check(strcmp(slurp(root, "scripts/areas/farm/farmworld/farm.npc"),
              "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=5\nwanderrange=6\n")
              == 0,
        "world: the world's version is the whole home file with the edit");
    check(strcmp(slurp(root, "scripts/areas/farm/org/farm.npc"),
              "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n")
              == 0,
        "world: the revision's home is not written");
    list = slurp(root, "pack/farmworld/npc.packsources");
    check(strstr(list, "scripts/areas/farm/farmworld/farm.npc\n") != NULL
              && strstr(list, "\nscripts/areas/farm/org/farm.npc\n") == NULL
              && strstr(list, "// version of scripts/areas/farm/org/farm.npc hash ") != NULL,
        "world: its list names its version in place of the revision's file, under the version note");
    snprintf(list_kept, sizeof(list_kept), "%s", list);
    check(strstr(slurp(root, "pack/org/npc.packsources"), "farmworld") == NULL, "world: the revision's list is not written");
    check(Editor_RecordsWhere(root, npc, "goblin", places, 4) == 1
              && strcmp(places[0].rel, "scripts/areas/farm/farmworld/farm.npc") == 0,
        "world: the lookup finds goblin in the world's version alone");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_OK && strstr(text, "vislevel=5") != NULL,
        "world: and the next load reads the version");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=7\nwanderrange=6\n") == EDITOR_HOST_OK
              && strstr(slurp(root, "scripts/areas/farm/farmworld/farm.npc"), "vislevel=7") != NULL
              && strcmp(slurp(root, "pack/farmworld/npc.packsources"), list_kept) == 0,
        "world: the next edit writes the world's own file in place, and no list changes");

    /* A second revision file: its new file's first path is taken by a file no
     * list names (passed over for the next path, never written), then named
     * by the world's list (the revision file's blocks join it, and the
     * revision file's line goes). */
    put(root, "scripts/areas/pen/org/pen.npc", "[pig]\nname=Pig\nvislevel=1\n");
    put(root, "scripts/areas/pen/farmworld/pen.npc", "[hen]\nname=Hen\n");
    put(root, "pack/org/npc.packsources",
        "// org\nscripts/areas/farm/org/farm.npc\n"
        "scripts/areas/pen/org/pen.npc\nscripts/npc/org/rat.npc\n");
    put(root, "pack/farmworld/npc.packsources",
        "// farmworld\nscripts/areas/pen/org/pen.npc\n"
        "scripts/areas/farm/farmworld/farm.npc\nscripts/npc/org/rat.npc\n");
    Editor_RecordsReset();
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=4\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/areas/pen/farmworld/pen.npc"), "[hen]\nname=Hen\n") == 0
              && strcmp(slurp(root, "scripts/areas/pen/farmworld/pen_farmworld.npc"),
                     "[pig]\nname=Pig\nvislevel=4\n")
                     == 0,
        "world: a file already at the new file's first path that no list names is passed over, not written");
    {
        char gone[1300];

        snprintf(gone, sizeof(gone), "%s/scripts/areas/pen/farmworld/pen_farmworld.npc", root);
        remove(gone);
    }
    put(root, "pack/farmworld/npc.packsources",
        "// farmworld\nscripts/areas/pen/org/pen.npc\n"
        "scripts/areas/farm/farmworld/farm.npc\nscripts/areas/pen/farmworld/pen.npc\n"
        "scripts/npc/org/rat.npc\n");
    Editor_RecordsReset();
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=4\n") == EDITOR_HOST_OK, "world: with it listed, the save is accepted");
    check(strstr(slurp(root, "scripts/areas/pen/farmworld/pen.npc"), "[hen]\nname=Hen\n") != NULL
              && strstr(slurp(root, "scripts/areas/pen/farmworld/pen.npc"), "[pig]\nname=Pig\nvislevel=4\n") != NULL,
        "world: the revision file's blocks joined the world's own file, with the edit");
    check(strstr(slurp(root, "pack/farmworld/npc.packsources"), "scripts/areas/pen/org/pen.npc") == NULL
              && strstr(slurp(root, "pack/farmworld/npc.packsources"), "scripts/areas/pen/farmworld/pen.npc\n") != NULL,
        "world: the revision file's line went; the world's own stays");
    check(strcmp(slurp(root, "scripts/areas/pen/org/pen.npc"), "[pig]\nname=Pig\nvislevel=1\n") == 0,
        "world: the revision's file is not written");

    /* The world's new record (Copy to new) and its undo. */
    check(save(&host, "npc:sheep", "[sheep]\nname=Sheep\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/npc/farmworld/sheep.npc"), "[sheep]\nname=Sheep\n") == 0
              && strstr(slurp(root, "pack/farmworld/npc.packsources"), "\nscripts/npc/farmworld/sheep.npc\n") != NULL
              && strstr(slurp(root, "pack/org/npc.packsources"), "sheep") == NULL,
        "world: a new record is the world's own file, named in the world's list alone");
    check(save(&host, "npc:sheep", "") == EDITOR_HOST_OK && !exists(root, "scripts/npc/farmworld/sheep.npc")
              && strstr(slurp(root, "pack/farmworld/npc.packsources"), "sheep") == NULL,
        "world: undone and saved, neither the file nor its list line stays");
    Editor_HostClose(&host);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

/**
 * The save's rule (the owner's 2026-12-15 ruling): a file in the world's place
 * (editor_worldfile.h Editor_WorldFileInPlace, the one path rule) is written
 * in place, even when other worlds' lists name it, and they get the change; a
 * file in another world's place gets the world a new file of its own in its
 * place, the same relative name, its list line swapped, the other world's file
 * and lists unchanged. The lists say only who else builds a file (display).
 */
static void
test_shared(const char* scratch)
{
    char root[1100];
    char list_w2[4096];
    char list_base[4096];
    struct EditorHost host;
    struct Editor_RecordsPlace places[4];
    int const npc = Editor_RecordsType("npc", 3);
    const char* list;

    snprintf(root, sizeof(root), "%s/shared", scratch);
    put(root, "meta.ini", "[cache]\nrev_name = base\n\n[worlds]\nlist = base w1 w2\n");
    put(root, "scripts/npc/base/cow.npc", "[cow]\nname=Cow\n");
    put(root, "scripts/areas/barn/base/barn.npc", "[ox]\nname=Ox\n");
    put(root, "pack/base/npc.packsources",
        "// base\nscripts/npc/base/cow.npc\nscripts/areas/barn/base/barn.npc\n");
    put(root, "pack/base/pack_revconfig_base.ini", "[sources]\nrev = base\n");
    put(root, "weird/place/x.npc", "// pigs\n\n[pig]\nname=Pig\nvislevel=1\n");
    put(root, "elsewhere/mine/y.npc", "[hen]\nname=Hen\n");
    put(root, "scripts/pond/w2/z.npc", "[duck]\nname=Duck\n");
    put(root, "scripts/pen/w1/q.npc", "[goat]\nname=Goat\n");
    for( int w = 1; w <= 2; w++ )
    {
        char rel[128];

        snprintf(rel, sizeof(rel), "pack/w%d/pack_revconfig_w%d.ini", w, w);
        put(root, rel, "[sources]\nrev = base\n");
    }
    /* w1: q (in w1's place) shared with w2; z in w2's place, only w1's list
     * names it; x and y in no world's place; barn the revision's, which w1's
     * list names too. */
    put(root, "pack/w1/npc.packsources",
        "// w1\nscripts/npc/base/cow.npc\nweird/place/x.npc\nelsewhere/mine/y.npc\n"
        "scripts/pond/w2/z.npc\nscripts/pen/w1/q.npc\nscripts/areas/barn/base/barn.npc\n");
    put(root, "pack/w2/npc.packsources", "// w2\nscripts/npc/base/cow.npc\nweird/place/x.npc\nscripts/pen/w1/q.npc\n");
    snprintf(list_w2, sizeof(list_w2), "%s", slurp(root, "pack/w2/npc.packsources"));
    snprintf(list_base, sizeof(list_base), "%s", slurp(root, "pack/base/npc.packsources"));
    Editor_AllocSetPackRevconfig("pack_revconfig_w1.ini");
    check(Editor_AllocSetActiveWorld(root) == EDITOR_ALLOC_WORLD_OWN, "shared: w1 is an own world (meta.ini lists it)");
    Editor_RecordsReset();

    /* Who else builds a file: the lists, for display. */
    check(Editor_RecordsWhere(root, npc, "pig", places, 4) == 1 && places[0].shared == 2,
        "shared: a file w2's list names too says so (shared 2)");
    check(Editor_RecordsWhere(root, npc, "goat", places, 4) == 1 && places[0].shared == 2,
        "shared: so does w1's q.npc, which w2's list names too");
    check(Editor_RecordsWhere(root, npc, "hen", places, 4) == 1 && places[0].shared == 0,
        "shared: a file no other list names is shared with no one");
    check(Editor_RecordsWhere(root, npc, "cow", places, 4) == 1 && places[0].shared == 3,
        "shared: the revision's file that w2's list names too is shared with both (3)");

    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "shared: the session lock");

    /* In w1's place, named by w2's list too: in place; w2 sees the edit. */
    check(save(&host, "npc:goat", "[goat]\nname=Goat\nvislevel=6\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/pen/w1/q.npc"), "[goat]\nname=Goat\nvislevel=6\n") == 0,
        "shared: w1's own file that w2's list names too is written in place (w2 gets the change)");
    check(strstr(slurp(root, "pack/w1/npc.packsources"), "\nscripts/pen/w1/q.npc\n") != NULL
              && strcmp(slurp(root, "pack/w2/npc.packsources"), list_w2) == 0,
        "shared: no list changes for it");

    /* In w2's place: a new file in w1's place, the same name; w1's line
     * swapped; w2's file and list never change. */
    check(save(&host, "npc:duck", "[duck]\nname=Duck\nvislevel=2\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/pond/w1/z.npc"), "[duck]\nname=Duck\nvislevel=2\n") == 0
              && strcmp(slurp(root, "scripts/pond/w2/z.npc"), "[duck]\nname=Duck\n") == 0,
        "shared: a file in w2's place (only w1's list names it) gets w1 a new file at scripts/pond/w1/z.npc");
    list = slurp(root, "pack/w1/npc.packsources");
    check(strstr(list, "\nscripts/pond/w1/z.npc\n") != NULL && strstr(list, "\nscripts/pond/w2/z.npc\n") == NULL
              && strstr(list, "// version of scripts/pond/w2/z.npc hash ") != NULL,
        "shared: w1's list names its new file in that file's place, under the provenance note");

    /* In no world's place: a new file in w1's place beside it. */
    check(save(&host, "npc:hen", "[hen]\nname=Hen\nvislevel=3\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "elsewhere/mine/w1/y.npc"), "[hen]\nname=Hen\nvislevel=3\n") == 0
              && strcmp(slurp(root, "elsewhere/mine/y.npc"), "[hen]\nname=Hen\n") == 0,
        "shared: a file in no world's place gets w1 a new file in its place beside it");
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=4\n") == EDITOR_HOST_OK, "shared: the pig save is accepted");
    check(strcmp(slurp(root, "weird/place/w1/x.npc"), "// pigs\n\n[pig]\nname=Pig\nvislevel=4\n") == 0,
        "shared: w1's new file is the whole file with the edit");
    check(strcmp(slurp(root, "weird/place/x.npc"), "// pigs\n\n[pig]\nname=Pig\nvislevel=1\n") == 0,
        "shared: the other file is not written");
    list = slurp(root, "pack/w1/npc.packsources");
    check(strstr(list, "\nweird/place/w1/x.npc\n") != NULL && strstr(list, "\nweird/place/x.npc\n") == NULL
              && strstr(list, "// version of weird/place/x.npc hash ") != NULL,
        "shared: w1's list names its new file in that file's place, under the provenance note");
    check(strcmp(slurp(root, "pack/w2/npc.packsources"), list_w2) == 0, "shared: w2's list is unchanged");
    check(Editor_RecordsWhere(root, npc, "pig", places, 4) == 1 && strcmp(places[0].rel, "weird/place/w1/x.npc") == 0
              && places[0].shared == 0,
        "shared: the lookup finds pig in w1's own file");
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=5\n") == EDITOR_HOST_OK
              && strstr(slurp(root, "weird/place/w1/x.npc"), "vislevel=5") != NULL
              && strstr(slurp(root, "pack/w1/npc.packsources"), "\nweird/place/w1/x.npc\n") != NULL,
        "shared: the next save writes w1's own file in place");

    /* The revision's home file: a new file in w1's place; base's untouched. */
    check(save(&host, "npc:ox", "[ox]\nname=Ox\nvislevel=8\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/areas/barn/w1/barn.npc"), "[ox]\nname=Ox\nvislevel=8\n") == 0
              && strcmp(slurp(root, "scripts/areas/barn/base/barn.npc"), "[ox]\nname=Ox\n") == 0
              && strcmp(slurp(root, "pack/base/npc.packsources"), list_base) == 0,
        "shared: the revision's file gets w1 its own at the same relative name; the revision's file and list unchanged");

    /* A taken path that no list names is passed over, never written. */
    put(root, "pack/w1/npc.packsources", "// w1\nscripts/npc/base/cow.npc\nweird/place/x.npc\n");
    put(root, "weird/place/w1/x.npc", "[sheep]\nname=Sheep\n");
    Editor_RecordsReset();
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=7\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "weird/place/w1/x.npc"), "[sheep]\nname=Sheep\n") == 0
              && strstr(slurp(root, "weird/place/w1/x_w1.npc"), "vislevel=7") != NULL,
        "shared: a free path is taken after one that holds a file no list names");

    /* The revision's file of one record: w1 gets its own file of it. */
    check(save(&host, "npc:cow", "[cow]\nname=Cow\nvislevel=9\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/npc/w1/cow.npc"), "[cow]\nname=Cow\nvislevel=9\n") == 0
              && strcmp(slurp(root, "scripts/npc/base/cow.npc"), "[cow]\nname=Cow\n") == 0,
        "shared: a revision record's file gets w1 its own file; the revision's is not written");
    Editor_HostClose(&host);

    /* The revision edits its own file, which w1's list names too: in place. */
    Editor_AllocSetPackRevconfig("pack_revconfig_base.ini");
    (void)Editor_AllocSetActiveWorld(root);
    Editor_RecordsReset();
    put(root, "pack/w1/npc.packsources", "// w1\nscripts/areas/barn/base/barn.npc\n");
    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "shared: the revision's session lock");
    check(save(&host, "npc:ox", "[ox]\nname=Ox\nvislevel=9\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "scripts/areas/barn/base/barn.npc"), "[ox]\nname=Ox\nvislevel=9\n") == 0
              && strcmp(slurp(root, "pack/base/npc.packsources"), list_base) == 0,
        "shared: the revision's session writes its own file in place, though w1's list names it");
    Editor_HostClose(&host);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

int
main(
    int argc,
    char** argv)
{
    if( argc != 2 )
    {
        fprintf(stderr, "usage: editor_records_lookup_test <scratch-dir>\n");
        return 2;
    }
    test_revision(argv[1]);
    test_world(argv[1]);
    test_shared(argv[1]);
    printf("editor_records_lookup_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
