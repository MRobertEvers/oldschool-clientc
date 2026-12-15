/**
 * New names (editor_alloc.h) against the tree's one id rule
 * (rscache_nameids.h).
 *
 *   editor_alloc_test <content-dir> <scratch-dir> <namespace>...
 *
 * The agreement: for every namespace given, every name of every table of the
 * real tree has, in the editor's state, the id RSCache_NameIdsLoad gives it,
 * and the mark and the server-only base agree. Then a server-only name and a
 * client name are coined, one after the other; after each the root's table
 * with the new line in it is written to a scratch tree (beside copies of what
 * the loader reads of the real tree's configs/) and loaded again by
 * RSCache_NameIdsLoad:
 * the coined name must have the id the editor handed out, and every other
 * name the id the editor now gives it.
 *
 * First the active world on a fixture tree (torirs, torirs_extras whose
 * configs line names torirs first, osrs243, osrs1 with its `.revision`, no
 * pack revconfig, a world not made). Then the rules on fixture trees written
 * under the scratch directory (the
 * mark from the compack and every pin, a world's too, first appearance in
 * the root's table, a world's own table, a malformed table, two pins of one
 * name, a var's spelling, the varp
 * ceiling, a composed namespace), the plan and its undo, copies of real
 * records, and the server half of a copy.
 *
 * Read-only over the content tree; every write is under <scratch-dir>.
 */

#include "editor/test/editor_test_text.h"
#include "editor/editor_alloc.h"
#include "editor/editor_cfg.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "mem/torirs_mem.h"
#include "rscache_nameids.h"
#include "torirsserver/torirs_server.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
slurp(
    const char* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;

    *out_size = 0;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    if( !data )
    {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    if( size > 0 && fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        fclose(f);
        free(data);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    *out_size = (size_t)size;
    editor_test_text_lf(data, out_size);
    return data;
}

/** mkdir -p of every directory above `path` (and `path` itself when it ends
 *  in '/'). */
static void
make_dirs(const char* path)
{
    char buf[4096];

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* at = buf + 1; *at; at++ )
    {
        if( *at != '/' )
            continue;
        *at = '\0';
        if( mkdir(buf, 0755) != 0 && errno != EEXIST )
        {
            fprintf(stderr, "mkdir %s: %s\n", buf, strerror(errno));
            exit(2);
        }
        *at = '/';
    }
}

static void
write_bytes(
    const char* path,
    const char* text,
    size_t length)
{
    FILE* f;

    make_dirs(path);
    f = fopen(path, "wb");
    if( !f || (length > 0 && fwrite(text, 1, length, f) != length) )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fclose(f);
}

static void
write_text(
    const char* root,
    const char* relative,
    const char* text)
{
    char path[4096];

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    write_bytes(path, text, strlen(text));
}

/** A fixture tree names its revision, `t`: its tables are in pack/t/ (there
 *  is no pack/ root; rscache_nameids.h RSCache_TreePackDir). */
static void
fixture_tree(const char* root)
{
    write_text(root, "meta.ini", "[cache]\nrev_name = t\n");
}

static struct Editor_Doc g_doc;

/** Open TEXT document `key` holding `text` (NULL = absent, empty). */
static struct Editor_TextDoc*
open_text(
    const char* key,
    const char* text,
    size_t length)
{
    struct Editor_DocHandle handle;

    if( !Editor_DocOpen(&g_doc, EDITOR_DOC_TEXT, key, &handle) || !handle.text )
        return NULL;
    Editor_TextDocSet(handle.text, text ? text : "", text ? length : 0);
    return handle.text;
}

static int
apply_all(
    struct Editor_UndoStack* undo,
    const struct Editor_Cmd* commands,
    int count)
{
    int applied = 0;

    Editor_UndoStrokeBegin(undo);
    for( int i = 0; i < count; i++ )
    {
        if( Editor_CmdApply(&g_doc, &commands[i], EDITOR_CMD_FORWARD) )
        {
            Editor_UndoPush(undo, &commands[i]);
            applied++;
        }
    }
    Editor_UndoStrokeEnd(undo);
    return applied;
}

/* ---- against the loader ------------------------------------------------------ */

/**
 * The editor's state of `ns` and RSCache_NameIdsLoad over `tree` agree: the
 * mark, the base, and every row's id. `what` prefixes the failures. Returns
 * the rows compared (-1 when the loader refused the tree).
 */
static int
agree(
    const struct Editor_AllocNs* state,
    const char* tree,
    const char* ns,
    const char* what)
{
    struct RSCache_NameIds ids;
    char err[512];
    char line[1024];
    int mismatches = 0;

    err[0] = '\0';
    if( !RSCache_NameIdsLoad(tree, ns, &ids, err, (int)sizeof(err)) )
    {
        snprintf(line, sizeof(line), "%s: the loader refuses %s's tables: %s", what, ns, err);
        check(!state->valid, line);
        return -1;
    }
    snprintf(line, sizeof(line), "%s: %s loads in the editor too (%s)", what, ns, state->error);
    check(state->valid, line);
    snprintf(line, sizeof(line), "%s: %s's mark is the loader's (%lld, loader %lld)", what, ns,
        (long long)state->high_water, (long long)ids.high_water);
    check(state->high_water == ids.high_water, line);
    snprintf(line, sizeof(line), "%s: %s's server-only base is the loader's (%lld, loader %u)", what, ns,
        (long long)state->server_base, ids.server_base);
    check(state->server_base == (int64_t)ids.server_base, line);
    for( int i = 0; i < ids.count; i++ )
    {
        int64_t id = -1;

        if( Editor_AllocNsLookup(state, ids.rows[i].name, &id, NULL, 0) && id == (int64_t)ids.rows[i].id )
            continue;
        if( mismatches++ < 5 )
        {
            snprintf(line, sizeof(line), "%s: %s `%s` is %lld in the editor, %u by the loader", what, ns,
                ids.rows[i].name, (long long)id, ids.rows[i].id);
            check(0, line);
        }
    }
    snprintf(line, sizeof(line), "%s: every %s name has the loader's id (%d rows, %d differ)", what, ns, ids.count,
        mismatches);
    check(mismatches == 0, line);
    {
        int const count = ids.count;

        RSCache_NameIdsFree(&ids);
        return count;
    }
}

/** Copy `from` to `to` when `from` exists (its folders made). */
static void
copy_if_present(
    const char* from,
    const char* to)
{
    size_t size;
    FILE* f = fopen(from, "rb");
    char* data;

    /* Byte for byte, not through slurp: the copy is what the loader reads. */
    if( !f )
        return;
    fseek(f, 0, SEEK_END);
    size = (size_t)ftell(f);
    rewind(f);
    data = malloc(size + 1);
    assert(data);
    if( size > 0 && fread(data, 1, size, f) != size )
    {
        fprintf(stderr, "cannot read %s\n", from);
        exit(2);
    }
    fclose(f);
    write_bytes(to, data, size);
    free(data);
}

/**
 * What RSCache_NameIdsLoad reads of `content_dir`'s configs/ for `ns`, copied
 * under `scratch`/configs/: the tree's member index (configs/<rev>/
 * all.<ns>.compack) and every world folder's `.revision` and <ns>.names.
 * Copies, not a link to the real configs/: a symbolic link needs a privilege
 * a Windows account does not have by default, and these few files are all
 * the loader opens there (rscache_nameids.c).
 */
static void
scratch_configs(
    const char* scratch,
    const char* content_dir,
    const char* rev,
    const char* ns)
{
    char from[4096];
    char to[4096];
    char configs[4096];
    DIR* dir;
    struct dirent* entry;

    snprintf(from, sizeof(from), "%s/configs/%s/all.%s.compack", content_dir, rev, ns);
    snprintf(to, sizeof(to), "%s/configs/%s/all.%s.compack", scratch, rev, ns);
    copy_if_present(from, to);
    snprintf(configs, sizeof(configs), "%s/configs", content_dir);
    dir = opendir(configs);
    if( !dir )
    {
        fprintf(stderr, "cannot list %s\n", configs);
        exit(2);
    }
    while( (entry = readdir(dir)) != NULL )
    {
        char marker[4096];
        struct stat st;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(marker, sizeof(marker), "%s/%s/.revision", configs, entry->d_name);
        if( stat(marker, &st) != 0 )
            continue;
        snprintf(to, sizeof(to), "%s/configs/%s/.revision", scratch, entry->d_name);
        copy_if_present(marker, to);
        snprintf(from, sizeof(from), "%s/%s/%s.names", configs, entry->d_name, ns);
        snprintf(to, sizeof(to), "%s/configs/%s/%s.names", scratch, entry->d_name, ns);
        copy_if_present(from, to);
    }
    closedir(dir);
}

/** A scratch tree which names the real tree's revision, whose configs/ holds
 *  what the loader reads of the real tree's (scratch_configs), and whose
 *  pack/<rev>/<ns>.names is `text`. */
static void
scratch_tree(
    const char* scratch,
    const char* content_dir,
    const char* ns,
    const char* text,
    size_t length)
{
    char path[4096];

    {
        char rev[64];
        char meta[128];

        int const named = RSCache_TreeRev(content_dir, rev, sizeof(rev));

        assert(named);
        (void)named;
        snprintf(meta, sizeof(meta), "[cache]\nrev_name = %s\n", rev);
        write_text(scratch, "meta.ini", meta);
        snprintf(path, sizeof(path), "%s/pack/%s/%s.names", scratch, rev, ns);
        write_bytes(path, text, length);
        scratch_configs(scratch, content_dir, rev, ns);
    }
}

static void
test_against_loader(
    const char* content_dir,
    const char* scratch_dir,
    char** namespaces,
    int count)
{
    int rows = 0;
    int coined = 0;

    for( int n = 0; n < count; n++ )
    {
        const char* ns = namespaces[n];
        struct Editor_AllocNs state;
        char scratch[4096];
        char what[512];
        int64_t ids[2];
        char names[2][EDITOR_CMD_NAME_MAX];
        int got;

        check(Editor_AllocNsLoad(&state, content_dir, ns) == state.valid, "the load says what it found");
        got = agree(&state, content_dir, ns, "the tree");
        if( got < 0 )
        {
            Editor_AllocNsFree(&state);
            continue;
        }
        rows += got;

        /* A server-only name, then a client one: each, once in the table,
         * has the id it was handed, and every other name the id the editor
         * now gives it (the pinned line moves the server-only ids up). */
        snprintf(scratch, sizeof(scratch), "%s/agree_%s", scratch_dir, ns);
        for( int i = 0; i < 2; i++ )
        {
            enum Editor_AllocTarget target = i == 0 ? EDITOR_ALLOC_SERVER_ONLY : EDITOR_ALLOC_CLIENT;
            struct RSCache_NameIds ids_after;
            char err[512];
            const struct RSCache_NameId* row;

            snprintf(what, sizeof(what), "%s: a %s name is coined", ns, i == 0 ? "server-only" : "client");
            check(Editor_AllocNsCoin(&state, target, i == 0 ? "editor_alloc_probe_server" : "editor_alloc_probe_client",
                      &ids[i], names[i], sizeof(names[i]))
                      == EDITOR_ALLOC_OK,
                what);
            scratch_tree(scratch, content_dir, ns, state.table_text[0], state.table_length[0]);
            snprintf(what, sizeof(what), "%s after the %s name", ns, i == 0 ? "server-only" : "client");
            agree(&state, scratch, ns, what);
            err[0] = '\0';
            if( RSCache_NameIdsLoad(scratch, ns, &ids_after, err, (int)sizeof(err)) )
            {
                row = RSCache_NameIdsFind(&ids_after, names[i]);
                snprintf(what, sizeof(what), "%s: the loader gives `%s` the id the editor handed out (%lld, %lld)", ns,
                    names[i], (long long)ids[i], row ? (long long)row->id : -1LL);
                check(row && (int64_t)row->id == ids[i] && row->pinned == (i == 1) && !row->world, what);
                RSCache_NameIdsFree(&ids_after);
            }
            coined++;
        }
        Editor_AllocNsFree(&state);
    }
    printf("  against RSCache_NameIdsLoad: %d namespaces, %d rows, %d names coined\n", count, rows, coined);
}

/* ---- the rules on fixture trees -------------------------------------------- */

static void
test_rules(const char* scratch_dir)
{
    struct Editor_AllocNs state;
    char root[4096];
    char name[EDITOR_CMD_NAME_MAX];
    int64_t id;
    int64_t sb;

    /* The mark: the cache's compack and every pin, a world's too. First
     * appearance: the root's table, in line order. */
    snprintf(root, sizeof(root), "%s/rules_enum", scratch_dir);
    fixture_tree(root);
    write_text(root, "configs/t/all.enum.compack", "// cache\n5=a\n7=b  // cache: b\n\n");
    write_text(root, "configs/t/all.enum", "[enum_900]\nx=1\n");
    write_text(root, "pack/t/enum.names", "// ours\n100=mine\n  ours_one\nours_two // a note\n# hash\n; semi\n");
    write_text(root, "configs/w/.revision", "w\n");
    write_text(root, "configs/w/enum.names", "150=world_pin\n");
    check(Editor_AllocNsLoad(&state, root, "enum"), "rules: the fixture loads");
    check(state.high_water == 150, "rules: the mark is the highest of the compacks and the pins");
    check(state.server_base == (int64_t)RSCache_ServerOnlyIdBase(state.high_water),
        "rules: server-only ids start where the loader's rule says");
    sb = state.server_base;
    check(agree(&state, root, "enum", "rules") == 3, "rules: the loader agrees, line for line");
    check(Editor_AllocNsLookup(&state, "ours_one", &id, NULL, 0) && id == sb, "rules: the root's first bare name");
    check(Editor_AllocNsLookup(&state, "ours_two", &id, NULL, 0) && id == sb + 1, "rules: then the next");
    check(Editor_AllocNsLookup(&state, "world_pin", &id, NULL, 0) && id == 150, "rules: a world's pin is bound");
    check(Editor_AllocNsLookup(&state, "b", &id, name, sizeof(name)) && id == 7 && strcmp(name, "b") == 0,
        "rules: a compack name is bound, a trailing // note not part of it");
    check(!Editor_AllocNsLookup(&state, "enum_900", &id, NULL, 0), "rules: a numeric block is no name");
    check(Editor_AllocNsNextId(&state, EDITOR_ALLOC_SERVER_ONLY) == sb + 2,
        "rules: a bare name appended to the root's table takes the next root place");
    check(Editor_AllocNsNextId(&state, EDITOR_ALLOC_CLIENT) == 151, "rules: a pinned one takes mark + 1");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "fresh", &id, name, sizeof(name)) == EDITOR_ALLOC_OK
              && id == sb + 2 && strcmp(name, "fresh") == 0,
        "rules: a fresh server-only name");
    check(state.table_length[0] > 6 && memcmp(state.table_text[0] + state.table_length[0] - 6, "fresh\n", 6) == 0,
        "rules: the root's table ends with the bare line, no id");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, "pinned", &id, name, sizeof(name)) == EDITOR_ALLOC_OK
              && id == 151,
        "rules: a fresh client name is pinned at mark + 1");
    check(Editor_AllocNsLookup(&state, "fresh", &id, NULL, 0) && id == sb + 2,
        "rules: and no server-only id moves (they start at the band, not past the pins)");
    write_text(root, "pack/t/enum.names", state.table_text[0]);
    check(agree(&state, root, "enum", "rules after two coins") == 5, "rules: the loader agrees after both");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "a", &id, name, sizeof(name)) == EDITOR_ALLOC_EXISTS
              && id == 5,
        "rules: a name a compack binds exists");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, "world_pin", &id, name, sizeof(name)) == EDITOR_ALLOC_EXISTS
              && id == 150,
        "rules: a name a world's table pins exists");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "bad name", &id, name, sizeof(name))
              == EDITOR_ALLOC_BAD_NAME,
        "rules: a name a header cannot carry is refused");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "x=1", &id, name, sizeof(name)) == EDITOR_ALLOC_BAD_NAME,
        "rules: so is one a table would read as a pin");
    Editor_AllocNsFree(&state);

    /* A world's own table (configs/<world>/<ns>.names, `.revision`): its
     * pins are ids its client ships, so a client record the tree adds takes
     * none of them, and its names are taken. The tree's server-only ids do
     * not move. */
    snprintf(root, sizeof(root), "%s/rules_world", scratch_dir);
    fixture_tree(root);
    write_text(root, "configs/t/all.loc.compack", "5=cache_loc\n");
    write_text(root, "pack/t/loc.names", "tree_server_loc\n");
    write_text(root, "configs/torirs/.revision", "torirs\n");
    write_text(root, "configs/torirs/loc.names", "300=world_loc\n");
    check(Editor_AllocNsLoad(&state, root, "loc"), "rules: a tree with a world loads");
    check(Editor_AllocNsNextId(&state, EDITOR_ALLOC_CLIENT) == 301,
        "rules: a client record the tree adds takes none of a world's pins");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, "world_loc", &id, name, sizeof(name)) == EDITOR_ALLOC_EXISTS
              && id == 300,
        "rules: and a world's name is taken");
    sb = state.server_base;
    check(Editor_AllocNsLookup(&state, "tree_server_loc", &id, NULL, 0) && id == sb,
        "rules: the tree's server-only ids are where they were");
    check(agree(&state, root, "loc", "rules (world)") == 1, "rules: the loader agrees on the tree's tables");
    Editor_AllocNsFree(&state);

    /* A malformed table and two pins of one name: nothing is coined. */
    snprintf(root, sizeof(root), "%s/rules_bad", scratch_dir);
    fixture_tree(root);
    write_text(root, "pack/t/npc.names", "ok\nx1=bad\n");
    check(!Editor_AllocNsLoad(&state, root, "npc") && strstr(state.error, "pack/t/npc.names:2") != NULL,
        "rules: a malformed table says where");
    check(agree(&state, root, "npc", "rules (malformed)") == -1, "rules: and the loader refuses it too");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "y", &id, name, sizeof(name)) == EDITOR_ALLOC_REFUSED,
        "rules: nothing is coined from it");
    Editor_AllocNsFree(&state);
    write_text(root, "pack/t/loc.names", "1=dup\n2=dup\n");
    check(!Editor_AllocNsLoad(&state, root, "loc") && strstr(state.error, "dup") != NULL,
        "rules: two pins of one name say which");
    check(agree(&state, root, "loc", "rules (two pins)") == -1, "rules: the loader refuses them too");
    Editor_AllocNsFree(&state);

    /* RSCache_NameIdsLoadOverlay: an open document's text stands for its
     * file, the table's and the member index's alike. */
    snprintf(root, sizeof(root), "%s/rules_overlay", scratch_dir);
    fixture_tree(root);
    write_text(root, "pack/t/npc.names", "1=a\nb\n");
    write_text(root, "configs/t/all.npc.compack", "1=a\n");
    {
        struct RSCache_NameIds ids;
        struct RSCache_NameIdsText texts[2] = {
            { "pack/t/npc.names", "1=a\nb\nc\n", 10 },
            { "configs/t/all.npc.compack", "1=a\n700=big\n", 13 },
        };
        const struct RSCache_NameId* c;
        char err[256];

        check(RSCache_NameIdsLoadOverlay(root, "npc", NULL, texts, 2, &ids, err, (int)sizeof(err)),
            "overlay: the open texts load");
        c = RSCache_NameIdsFind(&ids, "c");
        check(c && c->id == ids.server_base + 1, "overlay: a line only the open table has numbers in it");
        check(ids.high_water == 700, "overlay: the open index's ids are the mark");
        RSCache_NameIdsFree(&ids);
        check(RSCache_NameIdsLoadOverlay(root, "npc", NULL, NULL, 0, &ids, err, (int)sizeof(err))
                  && !RSCache_NameIdsFind(&ids, "c") && ids.high_water == 1,
            "overlay: with none, the files");
        RSCache_NameIdsFree(&ids);
        texts[0].text = NULL;
        texts[0].length = 0;
        check(RSCache_NameIdsLoadOverlay(root, "npc", NULL, texts, 1, &ids, err, (int)sizeof(err)) && ids.count == 0,
            "overlay: an empty open table is empty, not the file");
        RSCache_NameIdsFree(&ids);
    }

    /* No table at all: an empty namespace, and the first line brings the
     * table's header. */
    snprintf(root, sizeof(root), "%s/rules_empty", scratch_dir);
    fixture_tree(root);
    write_text(root, "configs/t/all.seq.compack", "9=walk\n");
    check(Editor_AllocNsLoad(&state, root, "seq") && state.table_length[0] == 0, "rules: no table is an empty one");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "dance", &id, name, sizeof(name)) == EDITOR_ALLOC_OK
              && id == state.server_base,
        "rules: the first server-only name is the first server-only id");
    check(strncmp(state.table_text[0], "// Our seq names", 16) == 0
              && memcmp(state.table_text[0] + state.table_length[0] - 6, "dance\n", 6) == 0,
        "rules: a new table starts with its header");
    write_text(root, "pack/t/seq.names", state.table_text[0]);
    check(agree(&state, root, "seq", "rules (new table)") == 1, "rules: the loader reads the new table");
    Editor_AllocNsFree(&state);

    /* Vars: the kind and `torirs`, a bare name known by its spelling. */
    snprintf(root, sizeof(root), "%s/rules_varp", scratch_dir);
    fixture_tree(root);
    write_text(root, "configs/t/all.varp.compack", "318=varp_troll_varbit\n");
    write_text(root, "pack/t/varp.names", "varp_torirs_mine\n");
    check(Editor_AllocNsLoad(&state, root, "varp"), "rules: varps load");
    check(Editor_AllocNsLookup(&state, "troll_varbit", &id, name, sizeof(name)) && id == 318
              && strcmp(name, "varp_troll_varbit") == 0,
        "rules: a bare var name is known by its full spelling");
    check(Editor_AllocNsLookup(&state, "mine", &id, name, sizeof(name)) && id == state.server_base
              && strcmp(name, "varp_torirs_mine") == 0,
        "rules: and ours by its full spelling, torirs and all");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "counter", &id, name, sizeof(name)) == EDITOR_ALLOC_OK
              && id == state.server_base + 1 && strcmp(name, "varp_torirs_counter") == 0,
        "rules: a new var is coined varp_torirs_<name>");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "varp_torirs_kept", &id, name, sizeof(name))
                  == EDITOR_ALLOC_OK
              && id == state.server_base + 2 && strcmp(name, "varp_torirs_kept") == 0,
        "rules: a full name is kept as written");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "varp_torirs_mine", &id, name, sizeof(name))
                  == EDITOR_ALLOC_EXISTS
              && id == state.server_base,
        "rules: a full name already listed exists");
    Editor_AllocNsFree(&state);

    /* The varp ceiling is the server's varp array. */
    {
        char last[64];

        snprintf(root, sizeof(root), "%s/rules_full", scratch_dir);

        fixture_tree(root);
        snprintf(last, sizeof(last), "%d=varp_last\n", TORIRSSERVER_VARP_COUNT - 2);
        write_text(root, "configs/t/all.varp.compack", last);
        check(Editor_AllocNsLoad(&state, root, "varp"), "rules: a nearly full varp space loads");
        check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, "one_more", &id, name, sizeof(name))
                      == EDITOR_ALLOC_OK
                  && id == TORIRSSERVER_VARP_COUNT - 1,
            "rules: the last client-range varp the server holds is handed out");
        check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, "too_many", &id, name, sizeof(name))
                  == EDITOR_ALLOC_FULL,
            "rules: no client varp at or past the server's varp array");
        check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_SERVER_ONLY, "server_side", &id, name, sizeof(name))
                      == EDITOR_ALLOC_OK
                  && id == state.server_base,
            "rules: a server-only varp still has its own slots");
        Editor_AllocNsFree(&state);
    }

    snprintf(root, sizeof(root), "%s/rules_component", scratch_dir);

    fixture_tree(root);
    write_text(root, "pack/t/component.pack", "1=x\n");
    Editor_AllocNsLoad(&state, root, "component");
    check(Editor_AllocNsCoin(&state, EDITOR_ALLOC_CLIENT, "y", &id, name, sizeof(name)) == EDITOR_ALLOC_REFUSED,
        "rules: a composed id is never counted out");
    Editor_AllocNsFree(&state);
}

static void
test_plan(const char* scratch_dir)
{
    struct Editor_AllocNs state;
    struct Editor_AllocRequest request;
    struct Editor_AllocResult result;
    struct Editor_Cmd commands[8];
    struct Editor_UndoStack undo;
    struct Editor_TextDoc* table;
    struct Editor_DocHandle record;
    struct Editor_AllocText empty = { NULL, 0 };
    char root[4096];
    int64_t next;

    memset(&g_doc, 0, sizeof(g_doc));
    Editor_DocInit(&g_doc, NULL);
    Editor_UndoInit(&undo);

    snprintf(root, sizeof(root), "%s/plan", scratch_dir);

    fixture_tree(root);
    write_text(root, "configs/t/all.varp.compack", "6399=varp_jagex_last\n");
    /* The table on disk says one thing; the open document (empty) is what
     * the state numbers. */
    write_text(root, "pack/t/varp.names", "varp_torirs_on_disk\n");
    check(Editor_AllocNsLoadWith(&state, root, "varp", NULL, &empty), "plan: the state loads from the open text");
    check(!Editor_AllocNsLookup(&state, "varp_torirs_on_disk", NULL, NULL, 0),
        "plan: the open document stands for the file");

    /* Into an empty table: header + line. */
    memset(&request, 0, sizeof(request));
    request.ns = "varp";
    request.name = "flag";
    request.target = EDITOR_ALLOC_SERVER_ONLY;
    request.add_record = 1;
    next = Editor_AllocNsNextId(&state, EDITOR_ALLOC_SERVER_ONLY);
    check(next == (int64_t)RSCACHE_SERVER_ONLY_BAND, "plan: the first server-only varp is the band's first");
    check(Editor_AllocPlan(&state, &request, commands, 1, &result) == EDITOR_ALLOC_NO_ROOM,
        "plan: too few command slots is NO_ROOM");
    check(Editor_AllocNsNextId(&state, EDITOR_ALLOC_SERVER_ONLY) == next, "plan: and the state did not move");

    check(Editor_AllocPlan(&state, &request, commands, 8, &result) == EDITOR_ALLOC_OK, "plan: the plan is made");
    check(result.id == (int64_t)RSCACHE_SERVER_ONLY_BAND && strcmp(result.name, "varp_torirs_flag") == 0, "plan: the coined var");
    check(result.command_count == 2, "plan: the table line and the record");
    check(commands[0].doc_kind == EDITOR_DOC_TEXT && strcmp(commands[0].doc_key, "pack:varp.names") == 0,
        "plan: the line goes to pack:varp.names");
    check(commands[1].doc_kind == EDITOR_DOC_CFG && commands[1].kind == EDITOR_CMD_CFG_BLOCK
              && strcmp(commands[1].doc_key, "varp:varp_torirs_flag") == 0 && commands[1].has_after
              && !commands[1].has_before,
        "plan: the record is a CFG_BLOCK add for <ns>:<name>");

    table = open_text("pack:varp.names", NULL, 0);
    check(table != NULL, "plan: the name table opens as a TEXT document");
    check(Editor_DocOpen(&g_doc, EDITOR_DOC_CFG, "varp:varp_torirs_flag", &record) && record.text,
        "plan: the new record opens empty");
    if( record.text )
        Editor_TextDocSet(record.text, "", 0);
    if( !table || !record.text )
        return;

    check(apply_all(&undo, commands, result.command_count) == 2, "plan: the plan applies as one stroke");
    check(strncmp(table->text, "// Our varp names", 17) == 0, "plan: an empty table gets the header");
    check(table->length > 18 && strcmp(table->text + table->length - 18, "\nvarp_torirs_flag\n") == 0,
        "plan: then the bare name, no id");
    check(!strstr(table->text, "16777216"), "plan: no id is written for a server-only name");
    check(state.table_length[0] == table->length && memcmp(state.table_text[0], table->text, table->length) == 0,
        "plan: the state holds the text the commands made");
    check(strcmp(record.text->text, "[varp_torirs_flag]\n") == 0, "plan: the record's header");

    /* A second plan on the applied text: past the first. */
    request.name = "second";
    request.add_record = 0;
    request.names_file.text = table->text;
    request.names_file.length = table->length;
    check(Editor_AllocPlan(&state, &request, commands, 8, &result) == EDITOR_ALLOC_OK && result.id == (int64_t)RSCACHE_SERVER_ONLY_BAND + 1
              && result.command_count == 1,
        "plan: a second name lands after the first");
    request.name = "pinned";
    request.target = EDITOR_ALLOC_CLIENT;
    {
        char text[4096];

        snprintf(text, sizeof(text), "%s%s", table->text, "varp_torirs_second\n");
        request.names_file.text = text;
        request.names_file.length = strlen(text);
        check(Editor_AllocPlan(&state, &request, commands, 8, &result) == EDITOR_ALLOC_OK && result.id == 6400
                  && commands[0].u.text_splice.after_len == strlen("6400=varp_torirs_pinned\n")
                  && memcmp(commands[0].u.text_splice.text, "6400=varp_torirs_pinned\n", commands[0].u.text_splice.after_len)
                         == 0,
            "plan: a client name is the pinned `id=name` line at mark + 1");
    }
    check(Editor_AllocNsLookup(&state, "varp_torirs_flag", &next, NULL, 0) && next == (int64_t)RSCACHE_SERVER_ONLY_BAND,
        "plan: and no server-only name moves");
    Editor_AllocNsFree(&state);

    check(Editor_UndoUndo(&undo, &g_doc, NULL, NULL) == 2, "plan: one undo takes the first plan back");
    check(table->length == 0 && record.text->length == 0, "plan: every document is as it was");

    /* An append past one splice is split at the bound and lands whole. */
    {
        char big[2500];
        struct Editor_AllocText current = { table->text, table->length };
        struct Editor_Cmd split[4];
        int count;

        for( size_t i = 0; i < sizeof(big); i++ )
            big[i] = (char)('a' + (int)(i % 26));
        count = Editor_AllocEmitAppend("pack:varp.names", &current, big, sizeof(big), split, 4);
        check(count == 3 && split[0].u.text_splice.after_len == EDITOR_CMD_SPLICE_MAX
                  && split[2].u.text_splice.after_len == sizeof(big) - 2 * EDITOR_CMD_SPLICE_MAX,
            "plan: 2500 bytes are three splices at the bound");
        check(Editor_AllocEmitAppend("pack:varp.names", &current, big, sizeof(big), split, 2) == -1,
            "plan: too few slots for the split is -1");
        check(apply_all(&undo, split, count) == 3 && table->length == sizeof(big)
                  && memcmp(table->text, big, sizeof(big)) == 0,
            "plan: the split append lands whole and in order");
        Editor_UndoUndo(&undo, &g_doc, NULL, NULL);
        check(table->length == 0, "plan: and undoes as one stroke");
    }

    {
        char key[EDITOR_DOC_KEY_MAX];

        check(Editor_AllocDocKey("3_interfaces", "index", key, sizeof(key))
                  && strcmp(key, "pack:3_interfaces.pack") == 0,
            "plan: a non-config namespace's member index is its pack");
        check(Editor_AllocDocKey("loc", "names", key, sizeof(key)) && strcmp(key, "pack:loc.names") == 0,
            "plan: the name table's key");
        check(!Editor_AllocDocKey("loc", "alloc", key, sizeof(key)), "plan: there is no ledger key");
        check(Editor_DocKeyValid(EDITOR_DOC_TEXT, "pack:loc.names"), "plan: pack:<ns>.names is a TEXT key");
        check(Editor_DocKeyValid(EDITOR_DOC_TEXT, "compack:loc"), "plan: compack:<type> is a TEXT key");
        check(!Editor_DocKeyValid(EDITOR_DOC_TEXT, "pack:loc.alloc"), "plan: the old ledger key is refused");
        check(!Editor_DocKeyValid(EDITOR_DOC_TEXT, "pack:loc.client"), "plan: so is the old membership key");
        check(!Editor_DocKeyValid(EDITOR_DOC_TEXT, "pack:../x.names"), "plan: a path in pack: is refused");
        check(Editor_DocKeyValid(EDITOR_DOC_TEXT, "configs:torirs/varp.names"), "world: a world's table is a TEXT key");
        check(Editor_DocStorageValid("maps/torirs"), "world: maps/<world> is a square storage");
        check(!Editor_DocStorageValid("maps/torirs/x") && !Editor_DocStorageValid("maps/") && !Editor_DocStorageValid("maps/../x"),
            "world: a path below maps/<world>, an empty world and .. are not");
        {
            char storage[EDITOR_DOC_STORAGE_MAX];
            char bare[EDITOR_DOC_KEY_MAX];
            check(Editor_DocSplitSquareKey("maps/torirs/m50_50", storage, bare) && strcmp(storage, "maps/torirs") == 0
                      && strcmp(bare, "m50_50") == 0,
                "world: a world square's key splits into its storage and square");
        }
        Editor_AllocRecordKey("loc", "wt_crate", "torirs", key, sizeof(key));
        check(strcmp(key, "loc:wt_crate@world:torirs/wt_crate.loc") == 0, "world: a world record's CFG key");
        Editor_AllocRecordKey("loc", "wt_crate", NULL, key, sizeof(key));
        check(strcmp(key, "loc:wt_crate") == 0, "world: the tree's record key");
    }

    Editor_UndoFree(&undo);
    Editor_DocFree(&g_doc);
}

/* ---- copying a record (SAVE_AS's plan) ---------------------------------------- */

/** The name of the first block in `text` holding a line of at least
 *  `min_line` bytes (0: the first block), into `out`. */
static int
find_block(
    const char* text,
    size_t length,
    size_t min_line,
    char* out,
    size_t out_size)
{
    size_t at = 0;
    size_t header = (size_t)-1;

    while( at < length )
    {
        const char* newline = memchr(text + at, '\n', length - at);
        size_t stop = newline ? (size_t)(newline - text) : length;

        if( text[at] == '[' )
            header = at;
        if( header != (size_t)-1 && stop - at >= min_line )
        {
            const char* close = memchr(text + header, ']', stop - header);
            if( text[header] == '[' && close && (size_t)(close - text - header - 1) < out_size )
            {
                snprintf(out, out_size, "%.*s", (int)(close - text - header - 1), text + header + 1);
                return 1;
            }
        }
        at = newline ? stop + 1 : length;
    }
    return 0;
}

/** The first records file the osrs243 revision's `<ns>.packsources` names
 *  (in list order) with a block find_block accepts: its text into `*out_text`
 *  (caller frees), its path from the content root into `rel`, the block's name
 *  into `name`. 0 when no listed file has one. */
static int
first_listed_block(
    const char* content_dir,
    const char* ns,
    size_t min_line,
    char* rel,
    size_t rel_size,
    char** out_text,
    size_t* out_length,
    char* name,
    size_t name_size)
{
    char path[4096];
    size_t list_length;
    char* list;
    char* line;
    int found = 0;

    snprintf(path, sizeof(path), "%s/pack/osrs243/%s.packsources", content_dir, ns);
    list = slurp(path, &list_length);
    *out_text = NULL;
    *out_length = 0;
    if( !list )
        return 0;
    for( line = strtok(list, "\r\n"); line && !found; line = strtok(NULL, "\r\n") )
    {
        char* text;
        size_t length;

        if( line[0] == '\0' || strncmp(line, "//", 2) == 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", content_dir, line);
        text = slurp(path, &length);
        if( !text )
            continue;
        if( find_block(text, length, min_line, name, name_size) )
        {
            snprintf(rel, rel_size, "%s", line);
            *out_text = text;
            *out_length = length;
            found = 1;
        }
        else
            free(text);
    }
    free(list);
    return found;
}

/** Copy `source_name` of `ns` from the real tree, through the plan and the
 *  documents, and hold every byte. */
static void
test_copy_one(
    const char* content_dir,
    const char* ns,
    size_t min_line)
{
    char path[4096];
    char name[EDITOR_CMD_NAME_MAX];
    char what[512];
    char table_key[EDITOR_DOC_KEY_MAX];
    char record_key[EDITOR_DOC_KEY_MAX];
    const char* new_name = "editor_alloc_copy_probe";
    size_t config_length;
    size_t table_length;
    size_t start;
    size_t end;
    char* config;
    char* table_file;
    char* expected;
    size_t expected_length;
    struct Editor_AllocNs state;
    struct Editor_AllocCopyRequest request;
    struct Editor_AllocResult result;
    struct Editor_CfgBlock source;
    struct Editor_Cmd* commands;
    struct Editor_UndoStack undo;
    struct Editor_TextDoc* table;
    struct Editor_DocHandle record;
    int capacity;
    int64_t next_id;
    int splices = 0;
    int fields = 0;

    /* A record of the revision, in the first file its list names that has
     * one (every record has a home under configs/: docs/ORGANIZE.md). */
    {
        char rel[4096];

        snprintf(what, sizeof(what), "copy: a file osrs243's %s.packsources names has a block with a %d-byte line",
                 ns, (int)min_line);
        check(first_listed_block(content_dir, ns, min_line, rel, sizeof(rel), &config, &config_length, name,
                                 sizeof(name)), what);
        if( !config )
            return;
        printf("copy: %s [%s]\n", rel, name);
    }
    check(Editor_CfgBlockExtent(config, config_length, name, &start, &end), "copy: the block's extent");
    {
        char tree_pack[3000];

        int const named = RSCache_TreePackDir(content_dir, tree_pack, sizeof(tree_pack));

        assert(named);
        (void)named;
        snprintf(path, sizeof(path), "%s/%s.names", tree_pack, ns);
    }
    table_file = slurp(path, &table_length);

    memset(&g_doc, 0, sizeof(g_doc));
    Editor_DocInit(&g_doc, NULL);
    Editor_UndoInit(&undo);
    {
        struct Editor_AllocText current = { table_file, table_length };

        /* As SAVE_AS loads it: the table's text as the host read it. */
        check(Editor_AllocNsLoadWith(&state, content_dir, ns, NULL, &current), "copy: the namespace loads");
    }
    next_id = state.valid ? Editor_AllocNsNextId(&state, EDITOR_ALLOC_CLIENT) : -1;

    memset(&request, 0, sizeof(request));
    request.ns = ns;
    request.source_name = name;
    request.source_text = config + start;
    request.source_length = end - start;
    request.new_name = new_name;
    request.target = EDITOR_ALLOC_CLIENT;
    request.names_file.text = table_file;
    request.names_file.length = table_length;
    capacity = Editor_AllocCopyCommandBound(&request);
    commands = calloc((size_t)capacity, sizeof(*commands));
    if( !commands )
        exit(2);

    check(Editor_AllocCopyPlan(&state, &request, commands, 1, &result) == EDITOR_ALLOC_NO_ROOM
              && Editor_AllocNsNextId(&state, EDITOR_ALLOC_CLIENT) == next_id,
        "copy: too few slots is NO_ROOM, and nothing was coined");
    {
        struct Editor_AllocCopyRequest missing = request;
        missing.source_name = "not_this_block";
        check(Editor_AllocCopyPlan(&state, &missing, commands, capacity, &result) == EDITOR_ALLOC_REFUSED,
            "copy: a source text without that header is REFUSED");
    }
    {
        struct Editor_AllocCopyRequest taken = request;
        taken.new_name = name;
        check(Editor_AllocCopyPlan(&state, &taken, commands, capacity, &result) == EDITOR_ALLOC_EXISTS,
            "copy: onto a name the namespace binds is EXISTS");
    }
    snprintf(what, sizeof(what), "copy: %s:%s plans", ns, name);
    check(Editor_AllocCopyPlan(&state, &request, commands, capacity, &result) == EDITOR_ALLOC_OK, what);
    snprintf(what, sizeof(what), "copy: the copy gets the next pinned id (%lld, wanted %lld)",
        (long long)result.id, (long long)next_id);
    check(result.id == next_id && strcmp(result.name, new_name) == 0, what);
    for( int i = 0; i < result.command_count; i++ )
    {
        if( commands[i].doc_kind != EDITOR_DOC_CFG )
            continue;
        splices += commands[i].kind == EDITOR_CMD_TEXT_SPLICE;
        fields += commands[i].kind == EDITOR_CMD_CFG_FIELD;
    }

    Editor_AllocDocKey(ns, "names", table_key, sizeof(table_key));
    snprintf(record_key, sizeof(record_key), "%s:%s", ns, new_name);
    table = open_text(table_key, table_file, table_length);
    check(table && Editor_DocOpen(&g_doc, EDITOR_DOC_CFG, record_key, &record) && record.text,
        "copy: the name table and the new record open");
    if( !table || !record.text )
        goto done;
    Editor_TextDocSet(record.text, "", 0);

    snprintf(what, sizeof(what), "copy: all %d commands apply as one stroke", result.command_count);
    check(apply_all(&undo, commands, result.command_count) == result.command_count, what);

    /* The record: "[new]\n" and every FIELD / OTHER line of the source. */
    Editor_CfgBlockInit(&source);
    Editor_CfgBlockSet(&source, config + start, end - start);
    expected = malloc((end - start) + EDITOR_CMD_NAME_MAX + 8);
    if( !expected )
        exit(2);
    expected_length = (size_t)sprintf(expected, "[%s]\n", new_name);
    for( int i = Editor_CfgBlockHeader(&source) + 1; i < source.line_count; i++ )
    {
        const struct Editor_CfgLine* line = &source.lines[i];
        if( line->kind != EDITOR_CFG_LINE_FIELD && line->kind != EDITOR_CFG_LINE_OTHER )
            continue;
        memcpy(expected + expected_length, source.text + line->start, line->length);
        expected_length += line->length;
        expected[expected_length++] = '\n';
    }
    snprintf(what, sizeof(what), "copy: [%s] is [%s]'s fields byte for byte (%d CFG_FIELD, %d splices)",
        new_name, name, fields, splices);
    check(record.text->length == expected_length && memcmp(record.text->text, expected, expected_length) == 0,
        what);
    if( min_line >= EDITOR_CMD_VALUE_MAX )
        check(splices > 0, "copy: a value past one CFG_FIELD went across as a splice");

    /* The table: appended a pinned line, nothing else touched. */
    {
        char bytes[4096];
        char line[256];
        struct Editor_AllocText current = { table_file, table_length };
        size_t added = Editor_AllocNamesAppend(ns, &current, result.id, new_name, bytes, sizeof(bytes));

        snprintf(line, sizeof(line), "%lld=%s\n", (long long)result.id, new_name);
        check(table->length == table_length + added
                  && (table_length == 0 || memcmp(table->text, table_file, table_length) == 0)
                  && memcmp(table->text + table_length, bytes, added) == 0
                  && added >= strlen(line) && memcmp(bytes + added - strlen(line), line, strlen(line)) == 0,
            "copy: the table is its old bytes plus the copy's pinned `id=name` line");
    }

    /* Round trips through the codecs: the table reads back the id; the
     * record saved into all.<type> indexes, and the file around it is
     * untouched and re-emits byte for byte. */
    {
        struct Editor_AllocNs reread;
        struct Editor_AllocText current = { table->text, table->length };
        int64_t id = -1;

        check(Editor_AllocNsLoadWith(&reread, content_dir, ns, NULL, &current)
                  && Editor_AllocNsLookup(&reread, new_name, &id, NULL, 0) && id == result.id,
            "copy: the saved table binds the copy to its id");
        Editor_AllocNsFree(&reread);
    }
    {
        size_t merged_length = 0;
        char* merged = Editor_CfgFileReplaceBlock(
            config, config_length, new_name, record.text->text, record.text->length, &merged_length);
        struct Editor_CfgFile file;
        size_t at;
        size_t emitted = 0;
        int block;
        int round_trip = 1;

        Editor_CfgFileIndex(&file, merged, merged_length);
        block = Editor_CfgFileFind(&file, new_name);
        check(block >= 0 && file.blocks[block].end - file.blocks[block].start == record.text->length
                  && memcmp(merged + file.blocks[block].start, record.text->text, record.text->length) == 0,
            "copy: the record saved into all.<type> is found whole");
        check(memcmp(merged, config, config_length) == 0, "copy: every byte before it is the file's own");
        at = block >= 0 ? file.blocks[block].start : merged_length;
        while( at < merged_length )
        {
            struct Editor_CfgLine line;
            size_t next = Editor_CfgLineParse(merged, merged_length, at, &line);
            char buffer[2048];
            size_t written = Editor_CfgEmitLines(merged, &line, 1, NULL);

            if( written > sizeof(buffer) )
            {
                round_trip = 0;
                break;
            }
            Editor_CfgEmitLines(merged, &line, 1, buffer);
            round_trip &= written == next - at && memcmp(buffer, merged + at, written) == 0;
            emitted += written;
            at = next;
        }
        check(round_trip && block >= 0 && emitted == merged_length - file.blocks[block].start,
            "copy: the saved record re-emits byte for byte through the line codec");
        Editor_CfgFileFree(&file);
        ToriMem_Free(ToriMem_Editor(), merged);
    }

    check(Editor_UndoUndo(&undo, &g_doc, NULL, NULL) == result.command_count,
        "copy: one undo takes the whole copy back");
    check(table->length == table_length && record.text->length == 0
              && (table_length == 0 || memcmp(table->text, table_file, table_length) == 0),
        "copy: after the undo every document is its old bytes");

    free(expected);
    Editor_CfgBlockFree(&source);
done:
    free(commands);
    Editor_AllocNsFree(&state);
    Editor_UndoFree(&undo);
    Editor_DocFree(&g_doc);
    free(config);
    free(table_file);
}

static void
test_copy(const char* content_dir)
{
    test_copy_one(content_dir, "loc", 0);
    test_copy_one(content_dir, "npc", 0);
    /* An obj with a param past EDITOR_CMD_VALUE_MAX: the splice path. */
    test_copy_one(content_dir, "obj", EDITOR_CMD_VALUE_MAX + 8);
}


/* ---- the server half of a copy (SAVE_AS's overlay plan) ------------------------- */

/**
 * A copied npc fights as its source does: the source's server overlays -- a
 * generated layer and an authored one that restates part of it -- resolve to
 * one block in the copy's own overlay document, the authored value where both
 * state a field, a param by its name. Content-free.
 */
static void
test_copy_overlay(void)
{
    static const char generated[] = "[src_man]\n"
                                    "hitpoints=3\n"
                                    "defaultmode=wander\n"
                                    "param=damagetype,2\n"
                                    "param=attackrate,6\n"
                                    "huntmode=none\n"
                                    "\n";
    static const char authored[] = "[src_man]\n"
                                   "hitpoints=7\n"
                                   "wanderrange=20\n"
                                   "param=attackrate,4\n"
                                   "param=attack_anim,human_unarmedpunch\n";
    /* The winning statement of each field, in the order the record's rows
     * resolve: the generated layer's own fields first, then what only the
     * authored layer states. */
    static const char expected[] = "[my_man]\n"
                                   "hitpoints=7\n"
                                   "defaultmode=wander\n"
                                   "param=damagetype,2\n"
                                   "param=attackrate,4\n"
                                   "huntmode=none\n"
                                   "wanderrange=20\n"
                                   "param=attack_anim,human_unarmedpunch\n";
    struct Editor_AllocOverlayLayer layers[2] = {
        { "areas/town/configs/town.npc", authored, sizeof(authored) - 1 },
        { "_explicit/configs/server_fields.generated.npc", generated, sizeof(generated) - 1 },
    };
    struct Editor_Cmd* commands;
    struct Editor_UndoStack undo;
    struct Editor_DocHandle overlay;
    char path[EDITOR_DOC_KEY_MAX];
    char what[512];
    int capacity;
    int count;

    /* In the server folder of the world (or revision) the copy is made in:
     * never the bare server/scripts/edited, which no world compiles. */
    check(Editor_AllocCopyOverlayPath("npc", "my_man", "osrs243", path, sizeof(path))
              && strcmp(path, "osrs243/edited/my_man/configs/my_man.npc") == 0,
        "overlay copy: the copy's server fields go to the record editor's own file, in the revision's folder");
    check(Editor_AllocCopyOverlayPath("npc", "my_man", "torirs", path, sizeof(path))
              && strcmp(path, "torirs/edited/my_man/configs/my_man.npc") == 0 && strncmp(path, "edited/", 7) != 0,
        "overlay copy: on a world, in the world's own folder");
    check(!Editor_AllocCopyOverlayPath("npc", "my_man", "osrs243", path, 8), "overlay copy: a path that does not fit says so");

    capacity = Editor_AllocCopyOverlayBound(layers, 2);
    commands = calloc((size_t)capacity, sizeof(*commands));
    if( !commands )
        exit(2);
    check(Editor_AllocCopyOverlayPlan("npc", "src_man", "my_man", "osrs243", layers, 0, commands, capacity) == 0,
        "overlay copy: no layer, no command");
    check(Editor_AllocCopyOverlayPlan("npc", "src_man", "my_man", "osrs243", layers, 2, commands, 2) == -1,
        "overlay copy: too few slots is refused, nothing emitted");
    check(Editor_AllocCopyOverlayPlan("npc", "src_man",
              "a_name_far_too_long_for_three_copies_of_it_to_fit_a_document_key", "osrs243", layers, 2, commands, capacity)
              == -1,
        "overlay copy: a name whose overlay key does not fit is refused");
    {
        struct Editor_AllocOverlayLayer other = { "areas/town/configs/town.npc", "[somebody_else]\nhitpoints=9\n", 28 };
        check(Editor_AllocCopyOverlayPlan("npc", "src_man", "my_man", "osrs243", &other, 1, commands, capacity) == 0,
            "overlay copy: a layer with no block of the source states nothing");
    }
    count = Editor_AllocCopyOverlayPlan("npc", "src_man", "my_man", "osrs243", layers, 2, commands, capacity);
    snprintf(what, sizeof(what), "overlay copy: two layers plan as a block add and 7 lines (%d commands)", count);
    check(count == 8, what);
    if( count <= 0 )
    {
        free(commands);
        return;
    }
    check(commands[0].kind == EDITOR_CMD_CFG_BLOCK && commands[0].doc_kind == EDITOR_DOC_CFG
              && strcmp(commands[0].doc_key, "npc:my_man@osrs243/edited/my_man/configs/my_man.npc") == 0,
        "overlay copy: the block is added to the copy's overlay document");

    memset(&g_doc, 0, sizeof(g_doc));
    Editor_DocInit(&g_doc, NULL);
    Editor_UndoInit(&undo);
    check(Editor_DocOpen(&g_doc, EDITOR_DOC_CFG, commands[0].doc_key, &overlay) && overlay.text,
        "overlay copy: the overlay document opens");
    if( overlay.text )
    {
        Editor_TextDocSet(overlay.text, "", 0);
        check(apply_all(&undo, commands, count) == count, "overlay copy: every command applies");
        snprintf(what, sizeof(what), "overlay copy: the copy's overlay is the layers resolved (got: %.300s)",
            overlay.text->text ? overlay.text->text : "");
        check(overlay.text->length == sizeof(expected) - 1
                  && memcmp(overlay.text->text, expected, sizeof(expected) - 1) == 0,
            what);
    }
    free(commands);
    Editor_UndoFree(&undo);
    Editor_DocFree(&g_doc);
}

/** One pack revconfig against the fixture tree: Editor_AllocWorld's kind,
 *  `world` and `label`, and Editor_AllocSetActiveWorld agreeing with it. */
static void
world_case(
    const char* root,
    const char* pack_revconfig,
    enum Editor_AllocWorldKind want_kind,
    const char* want_world,
    const char* want_label)
{
    char world[64];
    char label[64];
    char what[512];
    enum Editor_AllocWorldKind kind;
    const char* active;

    Editor_AllocSetPackRevconfig(pack_revconfig);
    kind = Editor_AllocWorld(root, world, sizeof(world), label, sizeof(label));
    snprintf(what, sizeof(what), "world %s: kind %s, world '%s', label '%s' (want %s, '%s', '%s')",
        pack_revconfig ? pack_revconfig : "(none)", Editor_AllocWorldKindName(kind), world, label,
        Editor_AllocWorldKindName(want_kind), want_world, want_label);
    check(kind == want_kind && strcmp(world, want_world) == 0 && strcmp(label, want_label) == 0, what);
    snprintf(what, sizeof(what), "world %s: the active world agrees", pack_revconfig ? pack_revconfig : "(none)");
    kind = Editor_AllocSetActiveWorld(root);
    active = Editor_AllocActiveWorld();
    check(kind == want_kind && Editor_AllocActiveWorldKind() == want_kind
              && (want_world[0] ? active && strcmp(active, want_world) == 0 : active == NULL),
        what);
}

/** Which world the editor writes to (editor_alloc.h, the active world): the
 *  pack revconfig's own name, not the first `.revision` folder its [sources]
 *  configs lists; a labelled revision frozen, a folder or not; a name with
 *  no world made refused. */
static void
test_world(const char* scratch_dir)
{
    char root[4096];
    char line[1400];

    snprintf(root, sizeof(root), "%s/world", scratch_dir);
    fixture_tree(root);
    write_text(root, "configs/osrs1/.revision", "osrs1\n");
    write_text(root, "configs/torirs/.revision", "torirs\n");
    write_text(root, "configs/torirs_extras/.revision", "torirs_extras\n");
    write_text(root, "configs/nopack/.revision", "nopack\n");
    write_text(root, "configs/osrs243/all.loc", "[x]\n");
    write_text(root, "configs/half/thing.loc", "[x]\n");
    write_text(root, "pack/osrs1/pack_revconfig_osrs1.ini",
        "[sources]\nconfigs = configs/osrs1 server/scripts/osrs1/tutorial/configs\n");
    write_text(root, "pack/osrs243/pack_revconfig_osrs243.ini", "[sources]\nconfigs = configs/osrs243 server/scripts/osrs243\n");
    write_text(root, "pack/torirs/pack_revconfig_torirs.ini",
        "[sources]\nconfigs = configs/osrs243 configs/torirs server/scripts/osrs243 server/scripts/torirs\n");
    /* torirs_extras lists torirs's folder before its own: the first `.revision`
     * folder is torirs, and the world is still torirs_extras. */
    write_text(root, "pack/torirs_extras/pack_revconfig_torirs_extras.ini",
        "[sources]\nconfigs = configs/osrs243 configs/torirs configs/torirs_extras server/scripts/osrs243 "
        "server/scripts/torirs server/scripts/torirs_extras\n");
    write_text(root, "pack/half/pack_revconfig_half.ini", "[sources]\nconfigs = configs/osrs243 configs/torirs\n");

    world_case(root, NULL, EDITOR_ALLOC_WORLD_TREE, "", "");
    world_case(root, "pack_revconfig_torirs.ini", EDITOR_ALLOC_WORLD_OWN, "torirs", "torirs");
    world_case(root, "pack_revconfig_torirs_extras.ini", EDITOR_ALLOC_WORLD_OWN, "torirs_extras", "torirs_extras");
    /* A path, as a client revconfig's [pack] may give it. */
    world_case(root, "../pack/torirs_extras/pack_revconfig_torirs_extras.ini", EDITOR_ALLOC_WORLD_OWN, "torirs_extras",
        "torirs_extras");
    world_case(root, "pack_revconfig_osrs243.ini", EDITOR_ALLOC_WORLD_FROZEN, "", "osrs243");
    /* configs/osrs1/.revision: still a labelled revision, frozen; its folder
     * is named for what it reads and its server-only saves. */
    world_case(root, "pack_revconfig_osrs1.ini", EDITOR_ALLOC_WORLD_FROZEN, "osrs1", "osrs1");
    /* A labelled name the tree has no pack revconfig for is frozen too. */
    world_case(root, "pack_revconfig_osrs2.ini", EDITOR_ALLOC_WORLD_FROZEN, "", "osrs2");
    /* Not labelled, no `.revision`: a world not made, never torirs (the first
     * world its configs line names). */
    world_case(root, "pack_revconfig_half.ini", EDITOR_ALLOC_WORLD_UNMADE, "", "half");
    world_case(root, "pack_revconfig_nopack.ini", EDITOR_ALLOC_WORLD_UNMADE, "", "nopack");

    Editor_AllocSetPackRevconfig("pack_revconfig_half.ini");
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_UNMADE
              && strstr(line, "configs/half/.revision") && strstr(line, "not made"),
        "world half: the refusal names its missing marker");
    Editor_AllocSetPackRevconfig("pack_revconfig_nopack.ini");
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_UNMADE
              && strstr(line, "pack/nopack/pack_revconfig_nopack.ini is missing"),
        "world nopack: the refusal names its missing pack revconfig");
    Editor_AllocSetPackRevconfig(NULL);
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_TREE && strstr(line, "NO world")
              && strstr(line, "pack/t/<type>.packsources") && strstr(line, "pack/t/<ns>.names"),
        "no pack revconfig: the line says no world, and the tree's files it writes");
    Editor_AllocSetPackRevconfig("pack_revconfig_torirs_extras.ini");
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_OWN
              && strstr(line, "torirs_extras (OWN") && strstr(line, "maps/torirs_extras/"),
        "torirs_extras: the line names the world and its folders");
    Editor_AllocSetPackRevconfig("pack_revconfig_osrs1.ini");
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_FROZEN
              && strstr(line, "osrs1 (FROZEN"),
        "osrs1: the line says frozen");

    check(Editor_AllocIsLabelledRevision("osrs1"), "osrs1 is a labelled revision");
    check(Editor_AllocIsLabelledRevision("osrs243"), "osrs243 is a labelled revision");
    check(!Editor_AllocIsLabelledRevision("osrs"), "osrs alone is not");
    check(!Editor_AllocIsLabelledRevision("osrs_kronos"), "osrs_kronos is not");
    check(!Editor_AllocIsLabelledRevision("osrs24x"), "osrs24x is not");
    check(!Editor_AllocIsLabelledRevision("torirs"), "torirs is not");

    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

/** A world's name (Editor_AllocWorldNameCheck) against the table
 *  tools/test_revconfig_new.py checks check_name with: the same verdict and
 *  the same reason. The tool's "taken" rows (torirs, myart) are about making a
 *  NEW world beside existing folders, which the editor never does: here they
 *  are names like any other. */
static void
test_world_name(const char* scratch_dir)
{
    static const struct
    {
        const char* name;
        const char* want; /* NULL: valid; else a part of the reason */
    } k_table[] = {
        { "scratch_a", NULL },
        { "ab", NULL },
        { "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL },
        { "", "a name is needed" },
        { "a", "1 characters" },
        { "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "41 characters" },
        { "1world", "starts with '1'" },
        { "_world", "starts with '_'" },
        { "World", "starts with 'W'" },
        { "wor-ld", "holds '-'" },
        { "worlD", "holds 'D'" },
        { "osrs243", "labelled revision" },
        { "osrs1", "labelled revision" },
        { "osrs", NULL },
        { "osrs_x", NULL },
        { "con", "Windows device" },
        { "nul", "Windows device" },
        { "com1", "Windows device" },
        { "lpt9", "Windows device" },
        { "com10", NULL },
        { "build", "already means" },
        { "tables", "already means" },
        { "replaces", "already means" },
        { "edited", "already means" },
        { "torirs", NULL },
        { "myart", NULL },
        { "thistle", NULL },
    };
    char why[200];
    char what[400];
    char root[4096];
    char name40[EDITOR_WORLD_NAME_LEN_MAX + 1];
    char name41[EDITOR_WORLD_NAME_LEN_MAX + 2];
    char rel[600];
    char line[1400];
    char path[EDITOR_DOC_KEY_MAX];
    char want[EDITOR_DOC_KEY_MAX + 64];
    char copy_name[35];

    check(EDITOR_WORLD_NAME_LEN_MAX == 40 && EDITOR_WORLD_NAME_LEN_MIN == 2,
        "a world's name is 2 to 40 characters, as tools/revconfig_new.py NAME_MIN, NAME_MAX");
    for( size_t i = 0; i < sizeof(k_table) / sizeof(k_table[0]); i++ )
    {
        int const ok = Editor_AllocWorldNameCheck(k_table[i].name, why, sizeof(why));
        snprintf(what, sizeof(what), "world name '%s': %s (want %s)", k_table[i].name, ok ? "valid" : why,
            k_table[i].want ? k_table[i].want : "valid");
        check(k_table[i].want ? !ok && strstr(why, k_table[i].want) != NULL : ok && why[0] == '\0', what);
    }

    /* A world of the longest name, made as the tool makes one: its pack
     * revconfig and its folders' markers. The editor serves it under its
     * whole name, and what it makes there is keyed whole. */
    memset(name40, 'w', sizeof(name40) - 1);
    name40[sizeof(name40) - 1] = '\0';
    memcpy(name40, "long_", 5);
    memset(name41, 'w', sizeof(name41) - 1);
    name41[sizeof(name41) - 1] = '\0';
    memcpy(name41, "long_", 5);
    snprintf(root, sizeof(root), "%s/world40", scratch_dir);
    fixture_tree(root);
    snprintf(rel, sizeof(rel), "configs/%s/.revision", name40);
    write_text(root, rel, "x\n");
    snprintf(rel, sizeof(rel), "server/scripts/%s/.revision", name40);
    write_text(root, rel, "x\n");
    snprintf(rel, sizeof(rel), "pack/%s/pack_revconfig_%s.ini", name40, name40);
    write_text(root, rel, "[sources]\nconfigs = configs/t\n");
    snprintf(rel, sizeof(rel), "configs/%s/.revision", name41);
    write_text(root, rel, "x\n");
    snprintf(rel, sizeof(rel), "pack/%s/pack_revconfig_%s.ini", name41, name41);
    write_text(root, rel, "[sources]\nconfigs = configs/t\n");

    snprintf(rel, sizeof(rel), "pack_revconfig_%s.ini", name40);
    world_case(root, rel, EDITOR_ALLOC_WORLD_OWN, name40, name40);
    Editor_AllocSetPackRevconfig(rel);
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_OWN && strstr(line, name40),
        "a 40-character world is served, by its whole name");
    memset(copy_name, 'c', sizeof(copy_name) - 1);
    copy_name[sizeof(copy_name) - 1] = '\0';
    snprintf(want, sizeof(want), "%s/edited/%s/configs/%s.npc", name40, copy_name, copy_name);
    check(Editor_AllocCopyOverlayPath("npc", copy_name, name40, path, sizeof(path)) && strcmp(path, want) == 0,
        "Copy to new under a 40-character world: the overlay's path, whole");
    snprintf(want, sizeof(want), "npc:%s@%s", copy_name, path);
    check(strlen(want) < EDITOR_DOC_KEY_MAX,
        "...and its document key fits for a 34-byte name, as it did before worlds");

    /* One past it: refused by the tool's rule, with the tool's reason, never
     * served under a name cut to fit. */
    snprintf(rel, sizeof(rel), "pack_revconfig_%s.ini", name41);
    world_case(root, rel, EDITOR_ALLOC_WORLD_UNMADE, "", name41);
    Editor_AllocSetPackRevconfig(rel);
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_UNMADE
              && strstr(line, "cannot be served") && strstr(line, "41 characters: a name is 2 to 40")
              && strstr(line, name41),
        "a 41-character world is refused, and the line names the limit");
    Editor_AllocSetPackRevconfig("pack_revconfig_World.ini");
    check(Editor_AllocWorldDescribe(root, line, sizeof(line)) == EDITOR_ALLOC_WORLD_UNMADE
              && strstr(line, "starts with 'W'"),
        "a name the tool would not make is refused with its reason");

    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

int
main(
    int argc,
    char** argv)
{
    if( argc < 3 )
    {
        fprintf(stderr, "usage: editor_alloc_test <content-dir> <scratch-dir> <namespace>...\n");
        return 2;
    }
    test_world(argv[2]);
    test_world_name(argv[2]);
    test_rules(argv[2]);
    test_plan(argv[2]);
    test_copy_overlay();
    test_copy(argv[1]);
    test_against_loader(argv[1], argv[2], argv + 3, argc - 3);
    printf("editor_alloc_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
