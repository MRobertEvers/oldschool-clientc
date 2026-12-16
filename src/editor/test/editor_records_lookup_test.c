/**
 * Where a record is, from the lists (editor/editor_records.h), and where the
 * local host reads and writes a record's base block, on both layouts of a
 * revision:
 *
 *   editor_records_lookup_test <scratch-dir>
 *
 *   today      the revision's export (configs/<rev>/all.<type>) and a server
 *              section, both named by its list: the base block is the
 *              export's, the section ranks over it, a new record joins the
 *              export -- as before the lookup;
 *   organized  a home file and the raw dump (server/scripts/<rev>/_unpack/
 *              all.<type>): a home record is read and saved in place; a dump
 *              record's save ORGANIZES it (its whole block, with the edit, to
 *              its family home; the dump without it; the home's list line in
 *              its place); no configs/<rev>/all.* file is made;
 *   a world    on the organized revision: a home record's edit (a file the
 *              revision's list names) makes the world a new file with the
 *              whole home file (editor_worldfile.h Editor_WorldFileNew), whose
 *              line takes the revision file's in the world's list under the
 *              provenance note; the next edit writes that file in place; a
 *              dump record is refused; a file already at the new file's path
 *              that no list names is passed over; one the list names takes
 *              the other file's blocks; a record no file states is the
 *              world's new record; the revision's files are never written;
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
test_today(const char* scratch)
{
    char root[1100];
    char rel[600];
    char text[1024];
    struct EditorHost host;
    struct Editor_RecordsPlace places[4];
    int const npc = Editor_RecordsType("npc", 3);

    snprintf(root, sizeof(root), "%s/today", scratch);
    put(root, "meta.ini", "[cache]\nrev_name = rev\n");
    put(root, "configs/rev/all.npc", "[goblin]\nname=Goblin\nvislevel=2\n\n[rat]\nname=Rat\n");
    put(root, "server/scripts/rev/areas/x/configs/x.npc", "[goblin]\nwanderrange=4\n");
    put(root, "pack/rev/npc.packsources", "// rev\nconfigs/rev/all.npc\nserver/scripts/rev/areas/x/configs/x.npc\n");
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
    Editor_RecordsReset();

    check(Editor_RecordsWhere(root, npc, "goblin", places, 4) == 2, "today: goblin is stated by two listed files");
    check(strcmp(places[0].rel, "configs/rev/all.npc") == 0 && places[0].rank == 0 && places[0].line == 1,
        "today: the export first, rank 0, at its header's line");
    check(strcmp(places[1].rel, "server/scripts/rev/areas/x/configs/x.npc") == 0 && places[1].rank == 3,
        "today: the server section after it, rank 3");
    check(Editor_RecordsWhere(root, npc, "rat", places, 4) == 1 && places[0].line == 5, "today: rat at line 5");
    check(Editor_RecordsWhere(root, npc, "nobody", places, 4) == 0, "today: a name no file states is nowhere");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:goblin", 0, rel, sizeof(rel))
              && strcmp(rel, "configs/rev/all.npc") == 0,
        "today: npc:goblin's document is the export's block");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:fresh", 0, rel, sizeof(rel))
              && strcmp(rel, "configs/rev/all.npc") == 0,
        "today: a new record joins the export, as before");

    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "today: the session lock");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_OK
              && strcmp(text, "[goblin]\nname=Goblin\nvislevel=2\n\n") == 0,
        "today: the base block reads from the export");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=3\n\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "configs/rev/all.npc"), "[goblin]\nname=Goblin\nvislevel=3\n\n[rat]\nname=Rat\n") == 0,
        "today: a save rewrites the export's block and no other byte");
    check(saved("configs/rev/all.npc") && Editor_HostLocalSavedCount() == 1, "today: the save names the export alone");
    Editor_HostClose(&host);
}

static void
test_organized(const char* scratch)
{
    char root[1100];
    char rel[600];
    char text[1024];
    struct EditorHost host;
    struct Editor_RecordsPlace places[4];
    int const npc = Editor_RecordsType("npc", 3);
    static const char k_dump[] = "[cow]\nname=Cow\nvislevel=2\nwanderrange=default\n\n"
                                 "[rat_2]\nname=Rat\nvislevel=1\nwanderrange=default\n\n"
                                 "[zombie]\nname=Zombie\nvislevel=13\nwanderrange=default\n";
    static const char k_home[] = "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=2\nwanderrange=4\n";

    snprintf(root, sizeof(root), "%s/organized", scratch);
    put(root, "meta.ini", "[cache]\nrev_name = org\n\n[worlds]\nlist = org farmworld\n");
    put(root, "pack/org/npc.pack", "0=cow\n1=rat_2\n2=zombie\n3=goblin\n");
    put(root, "server/scripts/org/_unpack/all.npc", k_dump);
    put(root, "server/scripts/org/areas/farm/configs/farm.npc", k_home);
    put(root, "pack/org/npc.packsources",
        "// org\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/areas/farm/configs/farm.npc\n");
    /* Another revconfig building the revision's records through its dump. */
    put(root, "pack/other/npc.packsources", "// other\nserver/scripts/org/_unpack/all.npc\n");
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
    Editor_RecordsReset();

    check(Editor_RecordsBase(root, npc, "goblin", places) && strcmp(places[0].rel, "server/scripts/org/areas/farm/configs/farm.npc") == 0
              && places[0].line == 3,
        "organized: goblin's base block is its home's");
    check(Editor_RecordsBase(root, npc, "rat_2", places) && strcmp(places[0].rel, "server/scripts/org/_unpack/all.npc") == 0
              && places[0].rank == 0,
        "organized: rat_2's is the dump's, rank 0 (the revision's folder, no export listed)");
    check(Editor_RecordsHomeFor(root, npc, "rat_2", rel, sizeof(rel))
              && strcmp(rel, "server/scripts/org/npc/configs/rat.npc") == 0,
        "organized: rat_2's family home is npc/configs/rat.npc");
    check(Editor_RecordsHomeFor(root, Editor_RecordsType("loc", 3), "door_open_12", rel, sizeof(rel))
              && strcmp(rel, "server/scripts/org/general/configs/door.loc") == 0,
        "organized: a loc's is general/configs/<family>.loc (numbers and a form word off)");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:goblin", 0, rel, sizeof(rel))
              && strcmp(rel, "server/scripts/org/areas/farm/configs/farm.npc") == 0,
        "organized: npc:goblin's document is its home's block");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:rat_2", 0, rel, sizeof(rel))
              && strcmp(rel, "server/scripts/org/npc/configs/rat.npc") == 0,
        "organized: npc:rat_2 saves to its home");

    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "organized: the session lock");
    check(load(&host, "npc:rat_2", text, sizeof(text)) == EDITOR_HOST_OK
              && strcmp(text, "[rat_2]\nname=Rat\nvislevel=1\nwanderrange=default\n\n") == 0,
        "organized: a dump record reads its whole block from the dump");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "server/scripts/org/areas/farm/configs/farm.npc"),
                     "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n")
                     == 0,
        "organized: a home record saves in place");

    /* Organize then edit: the dump's block, every field, with the edit. */
    check(save(&host, "npc:rat_2", "[rat_2]\nname=Rat\nvislevel=1\nwanderrange=3\n\n") == EDITOR_HOST_OK,
        "organized: the dump record's save is accepted");
    check(strcmp(slurp(root, "server/scripts/org/npc/configs/rat.npc"), "[rat_2]\nname=Rat\nvislevel=1\nwanderrange=3\n\n")
              == 0,
        "organized: its whole block (the dump's, with the edit) is in its home");
    check(strcmp(slurp(root, "server/scripts/org/_unpack/all.npc"),
              "[cow]\nname=Cow\nvislevel=2\nwanderrange=default\n\n[zombie]\nname=Zombie\nvislevel=13\nwanderrange=default\n")
              == 0,
        "organized: the dump no longer states it, every other byte kept");
    check(strcmp(slurp(root, "pack/org/npc.packsources"),
              "// org\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/areas/farm/configs/farm.npc\n"
              "server/scripts/org/npc/configs/rat.npc\n")
              == 0,
        "organized: the home joins the list in its sorted place");
    check(strcmp(slurp(root, "pack/other/npc.packsources"),
              "// other\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/npc/configs/rat.npc\n")
              == 0,
        "organized: a revconfig naming the dump names the home too (it would lose the record)");
    check(saved("server/scripts/org/npc/configs/rat.npc") && saved("server/scripts/org/_unpack/all.npc")
              && saved("pack/org/npc.packsources"),
        "organized: the save names the home, the dump and the list it wrote");
    check(Editor_RecordsWhere(root, npc, "rat_2", places, 4) == 1
              && strcmp(places[0].rel, "server/scripts/org/npc/configs/rat.npc") == 0 && places[0].rank == 0,
        "organized: the lookup finds it in its home at once, stated once");
    check(load(&host, "npc:rat_2", text, sizeof(text)) == EDITOR_HOST_OK
              && strcmp(text, "[rat_2]\nname=Rat\nvislevel=1\nwanderrange=3\n\n") == 0,
        "organized: and the next load reads it there");
    check(!exists(root, "configs/org/all.npc"), "organized: no export was made");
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

    /* The organized tree above, and a world farmworld over it naming its files. */
    snprintf(root, sizeof(root), "%s/organized", scratch);
    put(root, "pack/farmworld/pack_revconfig_farmworld.ini", "[sources]\nrev = org\n");
    put(root, "pack/farmworld/npc.packsources",
        "// farmworld\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/areas/farm/configs/farm.npc\n"
        "server/scripts/org/npc/configs/rat.npc\n");
    Editor_AllocSetPackRevconfig("pack_revconfig_farmworld.ini");
    check(Editor_AllocSetActiveWorld(root) == EDITOR_ALLOC_WORLD_OWN, "world: farmworld is an own world");
    Editor_RecordsReset();

    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:goblin", 0, rel, sizeof(rel))
              && strcmp(rel, "server/scripts/farmworld/areas/farm/configs/farm.npc") == 0,
        "world: a home record's document saves to the world's version of the home file, at its own path");
    check(!Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:cow", 0, rel, sizeof(rel)),
        "world: a record still in the revision's dump has no world document path (organize it first)");
    check(Editor_HostDocPath(root, EDITOR_DOC_CFG, "npc:sheep", 0, rel, sizeof(rel))
              && strcmp(rel, "configs/farmworld/sheep.npc") == 0,
        "world: a record no listed file states is the world's own, in configs/farmworld/");
    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "world: the session lock");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_OK
              && strcmp(text, "[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n") == 0,
        "world: before the version, the revision's block is read");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=5\nwanderrange=6\n") == EDITOR_HOST_OK,
        "world: the save is accepted");
    check(strcmp(slurp(root, "server/scripts/farmworld/areas/farm/configs/farm.npc"),
              "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=5\nwanderrange=6\n")
              == 0,
        "world: the world's version is the whole home file with the edit");
    check(strcmp(slurp(root, "server/scripts/org/areas/farm/configs/farm.npc"),
              "// Farm npcs.\n\n[goblin]\nname=Goblin\nvislevel=2\nwanderrange=6\n")
              == 0,
        "world: the revision's home is not written");
    list = slurp(root, "pack/farmworld/npc.packsources");
    check(strstr(list, "server/scripts/farmworld/areas/farm/configs/farm.npc\n") != NULL
              && strstr(list, "\nserver/scripts/org/areas/farm/configs/farm.npc\n") == NULL
              && strstr(list, "// version of server/scripts/org/areas/farm/configs/farm.npc hash ") != NULL
              && strstr(list, "replaces") == NULL,
        "world: its list names its version in place of the revision's file, under the version note");
    snprintf(list_kept, sizeof(list_kept), "%s", list);
    check(strstr(slurp(root, "pack/org/npc.packsources"), "farmworld") == NULL, "world: the revision's list is not written");
    check(Editor_RecordsWhere(root, npc, "goblin", places, 4) == 1
              && strcmp(places[0].rel, "server/scripts/farmworld/areas/farm/configs/farm.npc") == 0,
        "world: the lookup finds goblin in the world's version alone");
    check(load(&host, "npc:goblin", text, sizeof(text)) == EDITOR_HOST_OK && strstr(text, "vislevel=5") != NULL,
        "world: and the next load reads the version");
    check(save(&host, "npc:goblin", "[goblin]\nname=Goblin\nvislevel=7\nwanderrange=6\n") == EDITOR_HOST_OK
              && strstr(slurp(root, "server/scripts/farmworld/areas/farm/configs/farm.npc"), "vislevel=7") != NULL
              && strcmp(slurp(root, "pack/farmworld/npc.packsources"), list_kept) == 0,
        "world: the next edit writes the world's own file in place, and no list changes");

    /* A second revision file: its new file's first path is taken by a file no
     * list names (passed over for the next path, never written), then named
     * by the world's list (the revision file's blocks join it, and the
     * revision file's line goes). */
    put(root, "server/scripts/org/areas/pen/configs/pen.npc", "[pig]\nname=Pig\nvislevel=1\n");
    put(root, "server/scripts/farmworld/areas/pen/configs/pen.npc", "[hen]\nname=Hen\n");
    put(root, "pack/org/npc.packsources",
        "// org\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/areas/farm/configs/farm.npc\n"
        "server/scripts/org/areas/pen/configs/pen.npc\nserver/scripts/org/npc/configs/rat.npc\n");
    put(root, "pack/farmworld/npc.packsources",
        "// farmworld\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/areas/pen/configs/pen.npc\n"
        "server/scripts/farmworld/areas/farm/configs/farm.npc\nserver/scripts/org/npc/configs/rat.npc\n");
    Editor_RecordsReset();
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=4\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "server/scripts/farmworld/areas/pen/configs/pen.npc"), "[hen]\nname=Hen\n") == 0
              && strcmp(slurp(root, "server/scripts/farmworld/areas/pen/configs/pen_farmworld.npc"),
                     "[pig]\nname=Pig\nvislevel=4\n")
                     == 0,
        "world: a file already at the new file's first path that no list names is passed over, not written");
    {
        char gone[1300];

        snprintf(gone, sizeof(gone), "%s/server/scripts/farmworld/areas/pen/configs/pen_farmworld.npc", root);
        remove(gone);
    }
    put(root, "pack/farmworld/npc.packsources",
        "// farmworld\nserver/scripts/org/_unpack/all.npc\nserver/scripts/org/areas/pen/configs/pen.npc\n"
        "server/scripts/farmworld/areas/farm/configs/farm.npc\nserver/scripts/farmworld/areas/pen/configs/pen.npc\n"
        "server/scripts/org/npc/configs/rat.npc\n");
    Editor_RecordsReset();
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=4\n") == EDITOR_HOST_OK, "world: with it listed, the save is accepted");
    check(strstr(slurp(root, "server/scripts/farmworld/areas/pen/configs/pen.npc"), "[hen]\nname=Hen\n") != NULL
              && strstr(slurp(root, "server/scripts/farmworld/areas/pen/configs/pen.npc"), "[pig]\nname=Pig\nvislevel=4\n") != NULL,
        "world: the revision file's blocks joined the world's own file, with the edit");
    check(strstr(slurp(root, "pack/farmworld/npc.packsources"), "server/scripts/org/areas/pen/configs/pen.npc") == NULL
              && strstr(slurp(root, "pack/farmworld/npc.packsources"), "server/scripts/farmworld/areas/pen/configs/pen.npc\n") != NULL,
        "world: the revision file's line went; the world's own stays");
    check(strcmp(slurp(root, "server/scripts/org/areas/pen/configs/pen.npc"), "[pig]\nname=Pig\nvislevel=1\n") == 0,
        "world: the revision's file is not written");

    /* A dump record on a world: refused, nothing written (a record is stated
     * once: the world could only state it twice, or copy the whole dump). */
    check(save(&host, "npc:cow", "[cow]\nname=Cow\nvislevel=9\nwanderrange=default\n\n") == EDITOR_HOST_REFUSED
              && !exists(root, "configs/farmworld/cow.npc") && !exists(root, "server/scripts/farmworld/_unpack"),
        "world: a record still in the revision's dump is refused on a world, nothing written");
    check(strstr(slurp(root, "server/scripts/org/_unpack/all.npc"), "[cow]\nname=Cow\nvislevel=2\n") != NULL,
        "world: the revision's dump is not written");
    Editor_HostClose(&host);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

/* The owner's rule (2026-12-15), from the lists alone: a world's save writes
 * in place only into a file no other revconfig's list names; into a shared
 * one never -- the world gets a new file (Editor_WorldFileNew) and its list
 * line swaps to it, while the other world's list and the file stay as they
 * were. The files sit at paths that say nothing (or the wrong thing) about
 * whose they are: no answer may depend on a folder. */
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
    put(root, "server/scripts/base/_unpack/all.npc", "[cow]\nname=Cow\n");
    put(root, "server/scripts/base/areas/barn/configs/barn.npc", "[ox]\nname=Ox\n");
    put(root, "pack/base/npc.packsources",
        "// base\nserver/scripts/base/_unpack/all.npc\nserver/scripts/base/areas/barn/configs/barn.npc\n");
    put(root, "pack/base/pack_revconfig_base.ini", "[sources]\nrev = base\n");
    put(root, "weird/place/x.npc", "// pigs\n\n[pig]\nname=Pig\nvislevel=1\n");
    put(root, "elsewhere/mine/y.npc", "[hen]\nname=Hen\n");
    put(root, "server/scripts/w2/z.npc", "[duck]\nname=Duck\n");
    put(root, "server/scripts/w1/q.npc", "[goat]\nname=Goat\n");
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
        "// w1\nserver/scripts/base/_unpack/all.npc\nweird/place/x.npc\nelsewhere/mine/y.npc\n"
        "server/scripts/w2/z.npc\nserver/scripts/w1/q.npc\nserver/scripts/base/areas/barn/configs/barn.npc\n");
    put(root, "pack/w2/npc.packsources", "// w2\nserver/scripts/base/_unpack/all.npc\nweird/place/x.npc\nserver/scripts/w1/q.npc\n");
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
    check(Editor_RecordsWhere(root, npc, "cow", places, 4) == 1 && places[0].rank == 0 && places[0].shared == 3,
        "shared: the revision's dump is the revision's (and w2's list names it too)");

    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "shared: the session lock");

    /* In w1's place, named by w2's list too: in place; w2 sees the edit. */
    check(save(&host, "npc:goat", "[goat]\nname=Goat\nvislevel=6\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "server/scripts/w1/q.npc"), "[goat]\nname=Goat\nvislevel=6\n") == 0,
        "shared: w1's own file that w2's list names too is written in place (w2 gets the change)");
    check(strstr(slurp(root, "pack/w1/npc.packsources"), "\nserver/scripts/w1/q.npc\n") != NULL
              && strcmp(slurp(root, "pack/w2/npc.packsources"), list_w2) == 0,
        "shared: no list changes for it");

    /* In w2's place: a new file in w1's place, the same name; w1's line
     * swapped; w2's file and list never change. */
    check(save(&host, "npc:duck", "[duck]\nname=Duck\nvislevel=2\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "server/scripts/w1/z.npc"), "[duck]\nname=Duck\nvislevel=2\n") == 0
              && strcmp(slurp(root, "server/scripts/w2/z.npc"), "[duck]\nname=Duck\n") == 0,
        "shared: a file in w2's place (only w1's list names it) gets w1 a new file at server/scripts/w1/z.npc");
    list = slurp(root, "pack/w1/npc.packsources");
    check(strstr(list, "\nserver/scripts/w1/z.npc\n") != NULL && strstr(list, "\nserver/scripts/w2/z.npc\n") == NULL
              && strstr(list, "// version of server/scripts/w2/z.npc hash ") != NULL,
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
              && places[0].rank == 1,
        "shared: the lookup finds pig in w1's own file");
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=5\n") == EDITOR_HOST_OK
              && strstr(slurp(root, "weird/place/w1/x.npc"), "vislevel=5") != NULL
              && strstr(slurp(root, "pack/w1/npc.packsources"), "\nweird/place/w1/x.npc\n") != NULL,
        "shared: the next save writes w1's own file in place");

    /* The revision's home file: a new file in w1's place; base's untouched. */
    check(save(&host, "npc:ox", "[ox]\nname=Ox\nvislevel=8\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "server/scripts/w1/areas/barn/configs/barn.npc"), "[ox]\nname=Ox\nvislevel=8\n") == 0
              && strcmp(slurp(root, "server/scripts/base/areas/barn/configs/barn.npc"), "[ox]\nname=Ox\n") == 0
              && strcmp(slurp(root, "pack/base/npc.packsources"), list_base) == 0,
        "shared: the revision's file gets w1 its own at the same relative name; the revision's file and list unchanged");

    /* A taken path that no list names is passed over, never written. */
    put(root, "pack/w1/npc.packsources", "// w1\nserver/scripts/base/_unpack/all.npc\nweird/place/x.npc\n");
    put(root, "weird/place/w1/x.npc", "[sheep]\nname=Sheep\n");
    Editor_RecordsReset();
    check(save(&host, "npc:pig", "[pig]\nname=Pig\nvislevel=7\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "weird/place/w1/x.npc"), "[sheep]\nname=Sheep\n") == 0
              && strstr(slurp(root, "weird/place/w1/x_w1.npc"), "vislevel=7") != NULL,
        "shared: a free path is taken after one that holds a file no list names");

    /* The revision's dump: refused on a world, nothing written. */
    check(save(&host, "npc:cow", "[cow]\nname=Cow\nvislevel=9\n") == EDITOR_HOST_REFUSED
              && strcmp(slurp(root, "server/scripts/base/_unpack/all.npc"), "[cow]\nname=Cow\n") == 0,
        "shared: a record in the revision's dump is refused on a world");
    Editor_HostClose(&host);

    /* The revision edits its own file, which w1's list names too: in place. */
    Editor_AllocSetPackRevconfig("pack_revconfig_base.ini");
    (void)Editor_AllocSetActiveWorld(root);
    Editor_RecordsReset();
    put(root, "pack/w1/npc.packsources", "// w1\nserver/scripts/base/areas/barn/configs/barn.npc\n");
    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "shared: the revision's session lock");
    check(save(&host, "npc:ox", "[ox]\nname=Ox\nvislevel=9\n") == EDITOR_HOST_OK
              && strcmp(slurp(root, "server/scripts/base/areas/barn/configs/barn.npc"), "[ox]\nname=Ox\nvislevel=9\n") == 0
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
    test_today(argv[1]);
    test_organized(argv[1]);
    test_world(argv[1]);
    test_shared(argv[1]);
    printf("editor_records_lookup_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
