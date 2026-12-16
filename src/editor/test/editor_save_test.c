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

static void
write_text_file(
    const char* path,
    const char* text)
{
    FILE* f = fopen(path, "wb");
    assert(f);
    fputs(text, f);
    fclose(f);
}

/*
 * Where what the editor makes for the server goes (Editor_HostServerRoot):
 * the world being edited, whose place of a feature is
 * scripts/<feature>/<world>/; and the scripted spawns a world previews are
 * only the files its spawn.packsources names. The fixture names its revision t
 * (meta.ini) and has the world w1 (meta.ini's [worlds] list).
 */
static void
test_server_root(const char* content)
{
    char root[EDITOR_HOST_SERVER_ROOT_MAX];
    char rel[600];
    char path[1300];

    /* The tree itself (no pack revconfig): the tree's revision's folder. */
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
    check(Editor_HostServerRoot(content, root, sizeof(root)) && strcmp(root, "t") == 0,
        "server root: the tree's revision when no pack revconfig is named");
    check(Editor_HostDocPath(content, EDITOR_DOC_SPAWN, "m50_50", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/areas/edited/t/m50_50.spawn") == 0,
        "server root: the tree's edited spawns are in its revision's folder");
    snprintf(path, sizeof(path), "%s/no_such_tree", content);
    check(!Editor_HostServerRoot(path, root, sizeof(root)) && root[0] == '\0',
        "server root: a tree with no meta.ini and no pack revconfig has none");

    /* The world w1: its own folder. */
    snprintf(path, sizeof(path), "%s/pack/w1/pack_revconfig_w1.ini", content);
    write_text_file(path, "[sources]\n");
    Editor_AllocSetPackRevconfig("pack_revconfig_w1.ini");
    Editor_AllocSetActiveWorld(content);
    check(Editor_HostServerRoot(content, root, sizeof(root)) && strcmp(root, "w1") == 0,
        "server root: a world's own folder");
    check(Editor_HostServerRoot(NULL, root, sizeof(root)) && strcmp(root, "w1") == 0,
        "server root: the same for a window with no tree of its own");
    check(Editor_HostDocPath(content, EDITOR_DOC_SPAWN, "m50_50", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/areas/edited/w1/m50_50.spawn") == 0,
        "server root: a world's edited spawns are in its own folder");
    check(Editor_HostTreeRevision(content, root, sizeof(root)) && strcmp(root, "t") == 0,
        "server root: the generated spawns stay the revision's");

    /* The scripted spawns w1 previews: the files its spawn.packsources names
     * (t's and its own), not w2's, which it does not name; another folder's
     * edited suppressions are carried. */
    {
        struct EditorHost second;
        struct EditorHost_Blob blob = { NULL, 0 };
        static const char* const k_dirs[] = { "scripts/quest/t", "scripts/quest/w1", "scripts/quest/w2" };

        for( size_t i = 0; i < sizeof(k_dirs) / sizeof(k_dirs[0]); i++ )
        {
            snprintf(path, sizeof(path), "%s/%s", content, k_dirs[i]);
            mkdir_p(path);
        }
        snprintf(path, sizeof(path), "%s/scripts/quest/t/base.spawn", content);
        write_text_file(path, "==== NPC ====\nsheep_base 3201 3201 0\n");
        snprintf(path, sizeof(path), "%s/scripts/quest/w1/w1.spawn", content);
        write_text_file(path, "==== NPC ====\nsheep_w1 3202 3202 0\n");
        snprintf(path, sizeof(path), "%s/scripts/quest/w2/w2.spawn", content);
        write_text_file(path, "==== NPC ====\nsheep_w2 3203 3203 0\n");
        snprintf(path, sizeof(path), "%s/pack/w1/spawn.packsources", content);
        write_text_file(path, "// w1\nscripts/quest/t/base.spawn\nscripts/quest/w1/w1.spawn\n");
        Editor_HostOpenLocal(&second, content, NULL);
        check(second.vtable->doc_load(second.user_data, EDITOR_DOC_TEXT, "spawns:m50_50", 0, &blob) == EDITOR_HOST_OK
                  && blob.data && strstr(blob.data, "sheep_base") && strstr(blob.data, "sheep_w1")
                  && !strstr(blob.data, "sheep_w2"),
            "scripted spawns: a world previews the files its spawn.packsources names, never another world's");
        Editor_HostBlobFree(&blob);
        Editor_HostClose(&second);

        /* The tree itself reads its revision's list: no folder is walked. */
        snprintf(path, sizeof(path), "%s/pack/t/spawn.packsources", content);
        write_text_file(path, "// t\nscripts/quest/t/base.spawn\n");
        Editor_AllocSetPackRevconfig(NULL);
        Editor_AllocSetActiveWorld(NULL);
        Editor_HostOpenLocal(&second, content, NULL);
        check(second.vtable->doc_load(second.user_data, EDITOR_DOC_TEXT, "spawns:m50_50", 0, &blob) == EDITOR_HOST_OK
                  && blob.data && strstr(blob.data, "sheep_base") && !strstr(blob.data, "sheep_w1")
                  && !strstr(blob.data, "sheep_w2"),
            "scripted spawns: the tree previews the files its revision's list names, no world's");
        Editor_HostBlobFree(&blob);
        Editor_HostClose(&second);
    }

    /* A labelled revision (a pack revconfig the tree has no world folder
     * for): that revision's folder, by its name. */
    Editor_AllocSetPackRevconfig("pack_revconfig_lab.ini");
    Editor_AllocSetActiveWorld(content);
    check(Editor_HostServerRoot(content, root, sizeof(root)) && strcmp(root, "lab") == 0,
        "server root: a labelled revision's own folder");
    check(Editor_HostDocPath(content, EDITOR_DOC_SPAWN, "m50_50", 0, rel, sizeof(rel))
              && strcmp(rel, "scripts/areas/edited/lab/m50_50.spawn") == 0,
        "server root: a labelled revision's edited spawns are in its folder");
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

/** `n` bytes of `c` after `prefix`, into `out` (n + 1 bytes at least). */
static void
long_name(
    char* out,
    const char* prefix,
    char c,
    size_t n)
{
    size_t const p = strlen(prefix);

    memset(out, c, n);
    out[n] = '\0';
    memcpy(out, prefix, p < n ? p : n);
}

/*
 * A world of the longest name (EDITOR_WORLD_NAME_LEN_MAX, tools/revconfig_new.py
 * NAME_MAX) with the longest names under it: every document the editor makes
 * for the server is keyed whole by its path in the world's place, saves to that
 * path through the host (the store the embedded server saves through) and
 * loads back the same. The key forms are the writers' own, which their tests
 * check: Builder_FileKey's model, script and dbrow (a 47-character subject;
 * the script is Editor_ScriptEditedPath's and an instance trigger's form),
 * Editor_ShopDocKeys (a 47-character key), Editor_QuestFilePath (a
 * 31-character quest), a record the world makes (Copy to new, a 34-character
 * name: its own file in the world's place, scripts/npc/<world>/) and the
 * edited spawn.
 */
static void
test_long_world(
    const char* content,
    struct EditorHost* host)
{
    char world[EDITOR_WORLD_NAME_LEN_MAX + 1];
    char subject[48];
    char quest[32];
    char record[35];
    char root[EDITOR_HOST_SERVER_ROOT_MAX];
    char keys[6][EDITOR_DOC_KEY_MAX];
    char path[1400];
    char rel[600];
    char cfg_key[EDITOR_DOC_KEY_MAX];
    char cfg_text[80];
    struct EditorHost_Blob blob = { NULL, 0 };
    int n;

    long_name(world, "long_world_", 'w', EDITOR_WORLD_NAME_LEN_MAX);
    long_name(subject, "subject_", 's', sizeof(subject) - 1);
    long_name(quest, "quest_", 'q', sizeof(quest) - 1);
    long_name(record, "rec_", 'r', sizeof(record) - 1);
    snprintf(path, sizeof(path), "%s/pack/%s", content, world);
    mkdir_p(path);
    snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content, world, world);
    write_text_file(path, "[sources]\n");
    /* Its npc list (a record is found through the lists, and a new one's
     * file joins its list in the same save). */
    snprintf(path, sizeof(path), "%s/pack/%s/npc.packsources", content, world);
    write_text_file(path, "// the long world\n");
    {
        char meta[200];
        snprintf(path, sizeof(path), "%s/meta.ini", content);
        snprintf(meta, sizeof(meta), "[cache]\nrev_name = t\n[worlds]\nlist = w1 %s\n", world);
        write_text_file(path, meta);
    }
    snprintf(path, sizeof(path), "pack_revconfig_%s.ini", world);
    Editor_AllocSetPackRevconfig(path);
    check(Editor_AllocSetActiveWorld(content) == EDITOR_ALLOC_WORLD_OWN, "long world: a 40-character world is OWN");
    check(Editor_HostServerRoot(content, root, sizeof(root)) && strcmp(root, world) == 0,
        "long world: its server root is its whole name");
    check(Editor_HostDocPath(content, EDITOR_DOC_SPAWN, "m50_50", 0, rel, sizeof(rel)),
        "long world: the edited spawn has a path");
    snprintf(path, sizeof(path), "scripts/areas/edited/%s/m50_50.spawn", world);
    check(strcmp(rel, path) == 0, "long world: ...in the world's own folder, whole");

    snprintf(keys[0], sizeof(keys[0]), "rs2:scripts/edited/%s/%s/%s.interaction", subject, world, subject);
    snprintf(keys[1], sizeof(keys[1]), "rs2:scripts/edited/%s/%s/%s.dbrow", subject, world, subject);
    snprintf(keys[2], sizeof(keys[2]), "rs2:scripts/edited/%s/%s/%s.rs2", subject, world, subject);
    snprintf(keys[3], sizeof(keys[3]), "rs2:scripts/shop/edited/%s/%s/%s.rs2", subject, world, subject);
    snprintf(keys[4], sizeof(keys[4]), "rs2:scripts/shop/edited/%s/%s/%s.inv", subject, world, subject);
    n = snprintf(keys[5], sizeof(keys[5]), "rs2:scripts/quests/quest_%s/%s/quest_%s.rs2", quest, world, quest);
    check(n > 0 && (size_t)n < sizeof(keys[5]), "long world: the quest's key fits a document key");
    for( int i = 0; i < 6; i++ )
    {
        char what[600];
        char body[EDITOR_DOC_KEY_MAX + 16];
        char* disk;
        size_t size;

        snprintf(body, sizeof(body), "// %s\n", keys[i] + 4);
        snprintf(what, sizeof(what), "long world: %s saves", keys[i]);
        check(Editor_DocKeyValid(EDITOR_DOC_TEXT, keys[i])
                  && host->vtable->doc_save(host->user_data, EDITOR_DOC_TEXT, keys[i], 0, body, strlen(body))
                         == EDITOR_HOST_OK,
            what);
        snprintf(path, sizeof(path), "%s/%s", content, keys[i] + 4);
        disk = slurp(path, &size);
        snprintf(what, sizeof(what), "long world: ...at %s, whole", keys[i] + 4);
        check(disk && strcmp(disk, body) == 0, what);
        free(disk);
        snprintf(what, sizeof(what), "long world: ...and loads back (%s)", keys[i] + 4);
        check(host->vtable->doc_load(host->user_data, EDITOR_DOC_TEXT, keys[i], 0, &blob) == EDITOR_HOST_OK
                  && blob.data && blob.size == strlen(body) && memcmp(blob.data, body, blob.size) == 0,
            what);
        Editor_HostBlobFree(&blob);
    }

    /* A record the world makes, as the record editor opens it: a CFG
     * document keyed "<type>:<name>", saved into its own file in the world's
     * place. */
    n = snprintf(cfg_key, sizeof(cfg_key), "npc:%s", record);
    check(n > 0 && (size_t)n < sizeof(cfg_key), "long world: a 34-character record's key fits");
    snprintf(cfg_text, sizeof(cfg_text), "[%s]\nhitpoints=7\n", record);
    /* New in this run: the scratch outlives a run. */
    snprintf(path, sizeof(path), "%s/scripts/npc/%s/%s.npc", content, world, record);
    (void)remove(path);
    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_CFG, cfg_key, 0, cfg_text, strlen(cfg_text))
              == EDITOR_HOST_OK,
        "long world: the new record saves");
    snprintf(path, sizeof(path), "%s/scripts/npc/%s/%s.npc", content, world, record);
    {
        size_t size;
        char* disk = slurp(path, &size);
        check(disk && strcmp(disk, cfg_text) == 0, "long world: ...in its own file of the world's place, whole");
        free(disk);
        snprintf(path, sizeof(path), "%s/pack/%s/npc.packsources", content, world);
        disk = slurp(path, &size);
        snprintf(cfg_text, sizeof(cfg_text), "scripts/npc/%s/", world);
        check(disk && strstr(disk, cfg_text) && strstr(disk, record), "long world: ...and the world's npc list names it");
        free(disk);
        snprintf(cfg_text, sizeof(cfg_text), "[%s]\nhitpoints=7\n", record);
    }
    check(host->vtable->doc_load(host->user_data, EDITOR_DOC_CFG, cfg_key, 0, &blob) == EDITOR_HOST_OK && blob.data
              && blob.size >= strlen(cfg_text) && strstr(blob.data, "hitpoints=7"),
        "long world: ...and loads back");
    Editor_HostBlobFree(&blob);

    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_SPAWN, "m50_50", 0, "spawn\n", 6) == EDITOR_HOST_OK,
        "long world: the edited spawn saves");
    snprintf(path, sizeof(path), "%s/%s", content, rel);
    {
        size_t size;
        char* disk = slurp(path, &size);
        check(disk && strcmp(disk, "spawn\n") == 0, "long world: ...in the world's folder");
        free(disk);
    }

    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

/* An asset on a world (an interface, a clientscript): the save writes the
 * world's own file in its own place, made from the file its pack line named,
 * and the line names it, the old file() kept in the note above; removing the
 * world's file gives the line its old file() back. A group the world's pack
 * has no line for gets one; removing its file removes it. */
static void
test_asset_world(
    const char* content,
    struct EditorHost* host)
{
    char path[1400];
    char* disk;
    size_t size;

    snprintf(path, sizeof(path), "%s/pack/aw", content);
    mkdir_p(path);
    snprintf(path, sizeof(path), "%s/pack/aw/pack_revconfig_aw.ini", content);
    write_text_file(path, "[sources]\n");
    snprintf(path, sizeof(path), "%s/meta.ini", content);
    write_text_file(path, "[cache]\nrev_name = t\n[worlds]\nlist = t w1 aw\n");
    snprintf(path, sizeof(path), "%s/pack/aw/12_clientscripts.pack", content);
    write_text_file(path, "// aw's clientscripts\n5 = scr file(\"t/scr\")\n");
    snprintf(path, sizeof(path), "%s/clientscripts/t", content);
    mkdir_p(path);
    snprintf(path, sizeof(path), "%s/clientscripts/t/scr.cs2", content);
    write_text_file(path, "old\n");
    Editor_AllocSetPackRevconfig("pack_revconfig_aw.ini");
    check(Editor_AllocSetActiveWorld(content) == EDITOR_ALLOC_WORLD_OWN, "asset world: aw is OWN");

    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_TEXT, "cs2:scr", 0, "new\n", 4) == EDITOR_HOST_OK,
        "asset world: a clientscript in another world's place saves");
    snprintf(path, sizeof(path), "%s/clientscripts/aw/scr.cs2", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "new\n") == 0, "asset world: ...into the world's own file, clientscripts/aw/scr.cs2");
    free(disk);
    snprintf(path, sizeof(path), "%s/clientscripts/t/scr.cs2", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "old\n") == 0, "asset world: ...and the file the line named is unchanged");
    free(disk);
    snprintf(path, sizeof(path), "%s/pack/aw/12_clientscripts.pack", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "// aw's clientscripts\n// version of t/scr\n5 = scr file(\"aw/scr\")\n") == 0,
        "asset world: the world's line names its file, the old file() in the note above");
    free(disk);

    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_TEXT, "cs2:scr", 0, "newer\n", 6) == EDITOR_HOST_OK,
        "asset world: a second save...");
    snprintf(path, sizeof(path), "%s/clientscripts/aw/scr.cs2", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "newer\n") == 0, "asset world: ...edits the world's file in place");
    free(disk);
    snprintf(path, sizeof(path), "%s/pack/aw/12_clientscripts.pack", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "// aw's clientscripts\n// version of t/scr\n5 = scr file(\"aw/scr\")\n") == 0,
        "asset world: ...and leaves the line as it was");
    free(disk);

    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_TEXT, "cs2:scr", 0, NULL, 0) == EDITOR_HOST_OK,
        "asset world: removing the world's file");
    snprintf(path, sizeof(path), "%s/clientscripts/aw/scr.cs2", content);
    { struct stat gone; check(stat(path, &gone) != 0, "asset world: ...removes it"); }
    snprintf(path, sizeof(path), "%s/pack/aw/12_clientscripts.pack", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "// aw's clientscripts\n5 = scr file(\"t/scr\")\n") == 0,
        "asset world: ...and the line names the old file again, its note gone");
    free(disk);

    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_TEXT, "cs2:fresh", 0, "x\n", 2) == EDITOR_HOST_OK,
        "asset world: a clientscript no line names saves");
    snprintf(path, sizeof(path), "%s/clientscripts/aw/fresh.cs2", content);
    { struct stat made; check(stat(path, &made) == 0, "asset world: ...in the world's place, clientscripts/aw/fresh.cs2"); }
    snprintf(path, sizeof(path), "%s/pack/aw/12_clientscripts.pack", content);
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "// aw's clientscripts\n5 = scr file(\"t/scr\")\n6 = fresh file(\"aw/fresh\")\n") == 0,
        "asset world: ...with a line after the highest id");
    free(disk);
    check(host->vtable->doc_save(host->user_data, EDITOR_DOC_TEXT, "cs2:fresh", 0, NULL, 0) == EDITOR_HOST_OK,
        "asset world: removing the group's file");
    disk = slurp(path, &size);
    check(disk && strcmp(disk, "// aw's clientscripts\n5 = scr file(\"t/scr\")\n") == 0,
        "asset world: ...removes its line");
    free(disk);

    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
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
     * not ids, on disk"): in a world's own square (maps/<world>/, the active
     * world's) the host turns each pin of the world's table
     * (pack/<world>/loc.pack) that the revision's table does not state into
     * its id on load and back into the name on save; Jagex's locs stay
     * numbers. Every loc a map places is client-visible, so pinned: a bare
     * (server-only) name would be in the band, which no client map can hold. */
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
        fputs("[cache]\nrev_name = t\n[worlds]\nlist = w1\n", f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/pack/t", argv[1]);
        mkdir_p(path);
        snprintf(path, sizeof(path), "%s/pack/t/loc.pack", argv[1]);
        f = fopen(path, "wb");
        fputs("// the revision's: the cache's locs\n1234=jagex_crate\n", f);
        fclose(f);
        /* The world w1 (meta.ini's [worlds] list names it): its table (which
         * restates every name it packs, t's included), and the pack
         * revconfig that names it the active world. */
        snprintf(path, sizeof(path), "%s/pack/w1", argv[1]);
        mkdir_p(path);
        snprintf(path, sizeof(path), "%s/pack/w1/loc.pack", argv[1]);
        f = fopen(path, "wb");
        fputs("1234=jagex_crate\n65000=test_crate\n65001=root_bare\n65002=world_wall\n", f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/pack/w1/pack_revconfig_w1.ini", argv[1]);
        f = fopen(path, "wb");
        fputs("[sources]\n", f);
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

    test_server_root(argv[1]);
    test_long_world(argv[1], &host);
    test_asset_world(argv[1], &host);

    host.vtable->session(host.user_data, 0);
    Editor_HostClose(&host);
    Editor_DocFree(doc);
    free(doc);
    free(original_jl2);

    printf("editor_save_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
