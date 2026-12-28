/**
 * The catalog's saved index (torirsmaped/torirs_maped_catalog.h, "The saved
 * index"; torirs_maped_catalog_persist.c).
 *
 *   catalog_persist_test <scratch-dir> [<content-dir>]
 *
 * Over a small tree written under <scratch-dir> (its files dated a minute
 * back, so none is racy unless a case makes it so), each case ends with the
 * served index's canonical dump equal, byte for byte, to a fresh build's:
 *   - round trip: a saved index loads, serves before its validation, and a
 *     validation of an unchanged tree parses nothing again;
 *   - an edited file, a new file, a deleted file and a renamed record, each
 *     made between two starts, are each the only thing parsed again;
 *   - a racy file (saved within 2 s of its stat) edited to other bytes of the
 *     same size under the same mtime is read again;
 *   - a truncated file, a damaged byte, another schema and another content
 *     tree are each refused (a build from nothing) with the reason;
 *   - the editor server (ToriRSMapEd over the tree) started twice: the second
 *     start answers a Catalog query at once, from the saved index, and after
 *     another process edits a record file between the starts the answer
 *     carries the edit once the validation has run.
 * With <content-dir>: the real tree's saved index loads equal to a fresh
 * build, and the timings are printed.
 */

#include "editor/test/editor_test_lists.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_buf.h"
#include "torirsmaped/torirs_maped_catalog.h"
#include "torirsmaped/torirs_maped_live.h"
#include "torirsmaped/torirs_maped_links.h"
#include "editor/editor_alloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <utime.h>
#if !defined(_WIN32)
#include <fcntl.h>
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

static double
now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void
make_dirs(const char* path)
{
    char buf[1024];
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

/** Write `text` to <root>/<rel>, dated `age_s` seconds back (0: now). */
static void
put(
    const char* root,
    const char* rel,
    const char* text,
    int age_s)
{
    char path[1024];
    char dir[1024];
    FILE* f;
    snprintf(path, sizeof(path), "%s/%s", root, rel);
    snprintf(dir, sizeof(dir), "%s", path);
    *strrchr(dir, '/') = '\0';
    make_dirs(dir);
    f = fopen(path, "wb");
    if( !f )
    {
        check(0, "write a tree file");
        return;
    }
    fputs(text, f);
    fclose(f);
    if( age_s > 0 )
    {
        struct utimbuf times;
        times.actime = time(NULL) - age_s;
        times.modtime = time(NULL) - age_s;
        (void)utime(path, &times);
    }
}

static void
rm_rf(const char* path)
{
    char command[1200];
#ifdef _WIN32
    char native[1024];
    snprintf(native, sizeof(native), "%s", path);
    for( char* p = native; *p; p++ )
        if( *p == '/' )
            *p = '\\';
    snprintf(command, sizeof(command), "if exist \"%s\" rmdir /s /q \"%s\"", native, native);
#else
    snprintf(command, sizeof(command), "rm -rf '%s'", path);
#endif
    (void)system(command);
}

static const char* k_all_loc = "[door_a]\nname=Door A\nop1=Open\nwidth=1\n\n"
                               "[door_b]\nname=Door B\nop1=Open\nmodel=m_b\n\n"
                               "[lever]\nname=Lever\nop1=Pull\nmultivarbit=varb9000_state\n";

/** The small tree: a revision `t` (its one world) with records, a script, a
 *  spawn file, a square and an area, its files in the feature folder
 *  scripts/area_a/t/ (the area, then the world) and named by its lists.
 *  Every file a minute old. */
static void
write_tree(const char* root)
{
    rm_rf(root);
    put(root, "meta.ini", "[cache]\nrev_name = t\n\n[worlds]\nlist = t\n", 60);
    put(root, "scripts/area_a/t/doors.loc", k_all_loc, 60);
    put(root, "pack/t/loc.pack", "0=door_a\n1=door_b\n2=lever\n", 60);
    put(root, "scripts/area_a/t/guide.npc", "[guide]\nname=Guide\nop1=Talk-to\n", 60);
    put(root, "pack/t/npc.pack", "0=guide\n", 60);
    put(root, "scripts/area_a/t/state.varbit", "[varb9000_state]\nbasevar=varp1\nstartbit=0\nendbit=1\n", 60);
    put(root, "pack/t/varbit.pack", "9000=varb9000_state\n", 60);
    put(root, "scripts/area_a/t/a.loc", "[gate_a]\ncategory=gate_cat\n", 60);
    put(root, "scripts/area_a/t/b.npc", "[helper]\nname=Helper\nvislevel=3\n", 60);
    put(root, "scripts/area_a/t/a.rs2", "[opnpc1,guide]\n~chatnpc(\"hi\");\n\n[oploc1,door_a]\n", 60);
    put(root, "scripts/area_a/t/m50_50.spawn", "==== NPC ====\nguide 3200 3200 0\nguide 3201 3200 0\n", 60);
    put(root, "maps/t/m50_50.jl2", "==== LOC ====\n0 1 2 10 0 door_a\n0 3 4 10 0 lever\n", 60);
    put(root, "maps/t/m50_50.jm2", "0 0 0: u1 o0\n0 1 0: u1 o0\n", 60);
    /* The world t compiles the scripts its list names (the links) and
     * spawns from the spawn file its spawn list names. */
    put(root, "pack/t/script.packsources", "scripts/area_a/t/a.rs2\n", 60);
    put(root, "pack/t/spawn.packsources", "// t\nscripts/area_a/t/m50_50.spawn\n", 60);
    put(root, "pack/t/pack_revconfig_t.ini", "[sources]\nrev = t\n", 60);
    /* Its record lists: the catalog takes a record file only when one names
     * it (editor/editor_records.h). */
    editor_test_lists_write(root, "t");
}

static char*
fresh_dump(const char* root)
{
    struct ToriRSMapEdCatalog* fresh = ToriRSMapEdCatalog_Create(root);
    size_t length;
    char* dump;
    (void)ToriRSMapEdCatalog_Refresh(fresh, 1, NULL);
    dump = ToriRSMapEdCatalog_Dump(fresh, &length);
    {
        /* Copied out: the catalog's memory goes with it. */
        char* copy = malloc(length + 1);
        memcpy(copy, dump, length + 1);
        ToriRSMapEdCatalog_DumpFree(dump);
        dump = copy;
    }
    ToriRSMapEdCatalog_Free(fresh);
    return dump;
}

/** Service until the index is built and any validation has ended. */
static void
settle(struct ToriRSMapEdCatalog* catalog)
{
    struct ToriRSMapEdCatalogPersistState state;
    double const until = now_ms() + 600000.0;
    /* A warm build on its thread answers "more" at once until it is done. */
    while( now_ms() < until )
    {
        int more = ToriRSMapEdCatalog_Service(catalog, 50.0);
        ToriRSMapEdCatalog_PersistState(catalog, &state);
        if( !more && !state.validating && ToriRSMapEdCatalog_Built(catalog) )
            return;
    }
    check(0, "the catalog settles");
}

/** 1 when the catalog's dump equals `want`; says the first difference. */
static int
same_as(
    struct ToriRSMapEdCatalog* catalog,
    const char* want,
    const char* what)
{
    size_t length;
    char* dump = ToriRSMapEdCatalog_Dump(catalog, &length);
    int const same = strcmp(dump, want) == 0;
    if( !same )
    {
        const char* a = dump;
        const char* b = want;
        while( *a && *a == *b )
            a++, b++;
        fprintf(stderr, "%s: dumps differ at byte %ld: served \"%.80s\" / fresh \"%.80s\"\n", what,
            (long)(a - dump), a, b);
    }
    ToriRSMapEdCatalog_DumpFree(dump);
    check(same, what);
    return same;
}

/** One start over `root` saving in `dir`: load (or build), settle, save.
 *  Returns the catalog (the caller frees). */
static struct ToriRSMapEdCatalog*
start(
    const char* root,
    const char* dir,
    struct ToriRSMapEdCatalogPersistState* out_state)
{
    struct ToriRSMapEdCatalog* catalog = ToriRSMapEdCatalog_Create(root);
    (void)ToriRSMapEdCatalog_PersistIn(catalog, dir, 0);
    ToriRSMapEdCatalog_PersistState(catalog, out_state);
    return catalog;
}

static void
stop(struct ToriRSMapEdCatalog* catalog)
{
    settle(catalog);
    (void)ToriRSMapEdCatalog_PersistFlush(catalog);
    ToriRSMapEdCatalog_Free(catalog);
}

static long
file_size(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

/** Overwrite `path` with `text` keeping its mtime exactly (the racy case). */
static void
rewrite_same_mtime(
    const char* path,
    const char* text)
{
    struct stat st;
    FILE* f;
    check(stat(path, &st) == 0, "stat the racy file");
    f = fopen(path, "wb");
    if( !f )
        return;
    fputs(text, f);
    fclose(f);
#if defined(_WIN32)
    {
        /* The catalog reads whole seconds on Windows (cat_mtime_ns). */
        struct utimbuf times;
        times.actime = st.st_atime;
        times.modtime = st.st_mtime;
        (void)utime(path, &times);
    }
#else
    {
        struct timespec times[2];
#if defined(__APPLE__)
        times[0] = st.st_atimespec;
        times[1] = st.st_mtimespec;
#else
        times[0] = st.st_atim;
        times[1] = st.st_mtim;
#endif
        (void)utimensat(AT_FDCWD, path, times, 0);
    }
#endif
}

static void
test_cases(const char* scratch)
{
    char root[1024];
    char dir[1024];
    char index[1100];
    char path[1100];
    char* want;
    struct ToriRSMapEdCatalog* catalog;
    struct ToriRSMapEdCatalogPersistState state;

    snprintf(root, sizeof(root), "%s/tree", scratch);
    snprintf(dir, sizeof(dir), "%s/session/catalog", scratch);
    snprintf(index, sizeof(index), "%s/index.bin", dir);
    rm_rf(dir);
    write_tree(root);
    want = fresh_dump(root);
    check(strstr(want, "R loc door_a ") != NULL, "the fresh dump lists door_a");

    /* First start: nothing saved, a build from nothing, saved on close. */
    catalog = start(root, dir, &state);
    check(!state.loaded, "first start: nothing to load");
    stop(catalog);
    check(file_size(index) > 0, "first start: the index is saved in the session folder");

    /* Round trip: served from the file at once, equal before validation. */
    catalog = start(root, dir, &state);
    check(state.loaded, "second start: the saved index loads");
    check(ToriRSMapEdCatalog_Built(catalog), "second start: built before any service pass");
    same_as(catalog, want, "round trip: the loaded index equals a fresh build (before validation)");
    settle(catalog);
    ToriRSMapEdCatalog_PersistState(catalog, &state);
    check(state.validated == 1 && state.validate_parsed == 0 && state.validate_removed == 0,
        "round trip: an unchanged tree's validation parses nothing again");
    same_as(catalog, want, "round trip: equal after validation");
    stop(catalog);

    /* An edited file (another size, another mtime). */
    put(root, "scripts/area_a/t/a.loc", "[gate_a]\ncategory=edited_category\n", 30);
    free(want);
    want = fresh_dump(root);
    check(strstr(want, "category=edited_category") != NULL, "the fresh dump has the edit");
    catalog = start(root, dir, &state);
    check(state.loaded, "edited: loads");
    settle(catalog);
    ToriRSMapEdCatalog_PersistState(catalog, &state);
    check(state.validate_parsed == 1, "edited: only the edited file is parsed again");
    same_as(catalog, want, "edited: equal to a fresh build");
    stop(catalog);

    /* A new file. */
    put(root, "scripts/area_a/t/c.loc", "[lever_b]\ncategory=new_file_cat\n", 30);
    /* Named in its list, as a save in the editor names it. */
    editor_test_lists_write(root, "t");
    free(want);
    want = fresh_dump(root);
    catalog = start(root, dir, &state);
    settle(catalog);
    ToriRSMapEdCatalog_PersistState(catalog, &state);
    check(state.validate_parsed == 1 && state.validate_removed == 0, "new file: only it is parsed");
    same_as(catalog, want, "new file: equal to a fresh build");
    stop(catalog);

    /* A deleted file. */
    snprintf(path, sizeof(path), "%s/scripts/area_a/t/b.npc", root);
    check(remove(path) == 0, "delete a record file");
    editor_test_lists_write(root, "t");
    free(want);
    want = fresh_dump(root);
    catalog = start(root, dir, &state);
    settle(catalog);
    ToriRSMapEdCatalog_PersistState(catalog, &state);
    check(state.validate_parsed == 0 && state.validate_removed == 1, "deleted file: its source is dropped");
    same_as(catalog, want, "deleted file: equal to a fresh build");
    stop(catalog);

    /* A renamed record (the same length: door_b -> door_c). */
    put(root, "scripts/area_a/t/doors.loc",
        "[door_a]\nname=Door A\nop1=Open\nwidth=1\n\n[door_c]\nname=Door B\nop1=Open\nmodel=m_b\n\n"
        "[lever]\nname=Lever\nop1=Pull\nmultivarbit=varb9000_state\n",
        20);
    free(want);
    want = fresh_dump(root);
    check(strstr(want, "R loc door_c id=-1 display=Door B") != NULL && strstr(want, "R loc door_b id=1 display=-") != NULL,
        "renamed: door_c has the block, door_b only its compack line");
    catalog = start(root, dir, &state);
    settle(catalog);
    same_as(catalog, want, "renamed record: equal to a fresh build");
    stop(catalog);

    /* Racy: a file written now is saved smudged; rewritten to other bytes
     * of the same size under the same mtime, it is still read again. */
    put(root, "scripts/area_a/t/c.loc", "[lever_b]\ncategory=racy_one_cat\n", 0);
    catalog = start(root, dir, &state);
    settle(catalog);
    stop(catalog); /* saved with c.loc's stat taken in the same second it was written */
    snprintf(path, sizeof(path), "%s/scripts/area_a/t/c.loc", root);
    rewrite_same_mtime(path, "[lever_b]\ncategory=racy_two_cat\n");
    free(want);
    want = fresh_dump(root);
    check(strstr(want, "racy_two_cat") != NULL, "racy: the fresh dump has the second bytes");
    catalog = start(root, dir, &state);
    settle(catalog);
    same_as(catalog, want, "racy same-size same-mtime edit: read again, equal to a fresh build");
    stop(catalog);

    /* A truncated file. */
    {
        long const size = file_size(index);
        FILE* f;
        char* bytes = malloc((size_t)size);
        f = fopen(index, "rb");
        check(f && fread(bytes, 1, (size_t)size, f) == (size_t)size, "read the index");
        if( f )
            fclose(f);
        f = fopen(index, "wb");
        fwrite(bytes, 1, (size_t)size / 2, f);
        fclose(f);
        catalog = start(root, dir, &state);
        check(!state.loaded && strstr(state.why, "bytes where its header says") != NULL,
            "truncated: refused, saying so");
        same_as(catalog, want, "truncated: a build from nothing equals a fresh build");
        stop(catalog);
        check(file_size(index) == size, "truncated: the rebuilt index is saved whole again");

        /* A damaged byte in the middle. */
        f = fopen(index, "rb");
        check(f && fread(bytes, 1, (size_t)size, f) == (size_t)size, "read the index again");
        if( f )
            fclose(f);
        bytes[size / 2] ^= 0x5A;
        f = fopen(index, "wb");
        fwrite(bytes, 1, (size_t)size, f);
        fclose(f);
        catalog = start(root, dir, &state);
        check(!state.loaded && strstr(state.why, "checksum") != NULL, "damaged byte: refused by a checksum");
        same_as(catalog, want, "damaged: a build from nothing equals a fresh build");
        stop(catalog);
        free(bytes);
    }

    /* Another schema (a server whose parsers record something else). */
    {
        static char salt[] = "TORIRS_CATALOG_SCHEMA_SALT=test-other-schema";
        static char unsalt[] = "TORIRS_CATALOG_SCHEMA_SALT=";
        putenv(salt);
        catalog = start(root, dir, &state);
        check(!state.loaded && strstr(state.why, "schema") != NULL, "another schema: refused");
        same_as(catalog, want, "another schema: a build from nothing equals a fresh build");
        settle(catalog);
        ToriRSMapEdCatalog_Free(catalog); /* saved under the other schema */
        putenv(unsalt);
        catalog = start(root, dir, &state);
        check(!state.loaded && strstr(state.why, "schema") != NULL, "and back: refused again, rebuilt");
        same_as(catalog, want, "and back: equal to a fresh build");
        stop(catalog);
    }

    /* Another content tree: the same file in another tree's session is
     * not that tree's index. */
    {
        char other[1024];
        snprintf(other, sizeof(other), "%s/tree2", scratch);
        write_tree(other);
        catalog = start(other, dir, &state);
        check(!state.loaded && strstr(state.why, "content tree") != NULL, "another tree: refused");
        settle(catalog);
        ToriRSMapEdCatalog_Free(catalog);
        rm_rf(other);
    }

    /* The verify mode compares a fresh build with what is served. */
    {
        char diff[1024];
        catalog = start(root, dir, &state);
        settle(catalog);
        check(ToriRSMapEdCatalog_VerifyNow(catalog, diff, sizeof(diff)) == 0, "verify: no difference");
        stop(catalog);
    }
    free(want);
}

/* ---- the editor server, started twice --------------------------------------- */

static void
put_u32(
    struct ToriRSMapEdBuf* buf,
    uint32_t value)
{
    uint8_t bytes[4] = { (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
    (void)ToriRSMapEd_BufWrite(buf, bytes, 4);
}

static void
put_str(
    struct ToriRSMapEdBuf* buf,
    const char* text)
{
    put_u32(buf, (uint32_t)strlen(text));
    (void)ToriRSMapEd_BufWrite(buf, (const uint8_t*)text, (int)strlen(text));
}

/** CATALOG_QUERY (kind, filter) with the PROGRESS flag through the server's
 *  handler: the rows' names joined, the page flags. */
static void
ask(
    struct ToriRSMapEd* maped,
    uint32_t kind,
    const char* filter,
    char* names,
    size_t names_size,
    uint32_t* out_page_flags,
    uint32_t* out_total)
{
    struct ToriRSMapEdBuf request;
    struct ToriRSMapEdBuf answer;
    const uint8_t* p;
    const uint8_t* end;
    uint32_t rows;

    memset(&request, 0, sizeof(request));
    memset(&answer, 0, sizeof(answer));
    put_u32(&request, kind);
    put_str(&request, filter);
    put_u32(&request, TORIRSMAPED_CATALOG_PROGRESS);
    put_u32(&request, 0);
    put_u32(&request, 50);
    if( !ToriRSMapEdCatalog_HandleQuery(maped->catalog, ToriRSMapEd_BufPeek(&request),
            (uint32_t)ToriRSMapEd_BufAvailable(&request), &answer) )
        check(0, "the query is well formed");
    names[0] = '\0';
    p = ToriRSMapEd_BufPeek(&answer);
    end = p + ToriRSMapEd_BufAvailable(&answer);
#define U32(out_)                                                                                                    \
    do                                                                                                               \
    {                                                                                                                \
        if( p + 4 > end )                                                                                            \
            goto done;                                                                                               \
        out_ = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);             \
        p += 4;                                                                                                      \
    } while( 0 )
    {
        uint32_t status, total, page, page_size, ignore = 0;
        U32(status);
        U32(total);
        U32(page);
        U32(page_size);
        U32(rows);
        (void)status;
        (void)page;
        (void)page_size;
        (void)ignore;
        *out_total = total;
        for( uint32_t r = 0; r < rows; r++ )
        {
            uint32_t length;
            uint32_t fields;
            U32(ignore); /* kind */
            U32(ignore); /* id */
            U32(length);
            if( p + length > end )
                goto done;
            if( strlen(names) + length + 2 < names_size )
            {
                strncat(names, (const char*)p, length);
                strcat(names, " ");
            }
            p += length;
            U32(length);
            p += length; /* display */
            U32(ignore); /* provenance */
            U32(fields);
            for( uint32_t f = 0; f < fields; f++ )
            {
                U32(length);
                p += length;
                U32(length);
                p += length;
            }
        }
        U32(*out_page_flags);
    }
done:
#undef U32
    ToriRSMapEd_BufFree(&request);
    ToriRSMapEd_BufFree(&answer);
}


/* ---- the links' saved state ----------------------------------------------------- */

static char*
links_fresh_dump(const char* root)
{
    struct ToriRSMapEdLinksState fresh;
    char why[512];
    char* dump;
    check(ToriRSMapEd_LinksStateBuild(root, "t", NULL, &fresh, why, sizeof(why)) == 1, "links: a fresh build");
    dump = ToriRSMapEd_LinksStateDump(&fresh);
    ToriRSMapEd_LinksStateFree(&fresh);
    return dump;
}

/** Load the saved state, build with it as the cache, compare with a fresh
 *  build; the files read again. */
static int
links_round(
    const char* root,
    const char* path,
    const char* what)
{
    struct ToriRSMapEdLinksState loaded;
    struct ToriRSMapEdLinksState next;
    char why[512];
    char* want = links_fresh_dump(root);
    char* got;
    int reread = -1;
    char label[256];

    snprintf(label, sizeof(label), "links %s: the saved state loads", what);
    check(ToriRSMapEd_LinksStateLoad(path, root, "t", &loaded, why, sizeof(why)) == 1, label);
    check(ToriRSMapEd_LinksStateBuild(root, "t", &loaded, &next, why, sizeof(why)) == 1, "links: build with a cache");
    got = ToriRSMapEd_LinksStateDump(&next);
    snprintf(label, sizeof(label), "links %s: equal to a fresh build", what);
    check(strcmp(got, want) == 0, label);
    reread = next.reread;
    check(ToriRSMapEd_LinksStateSave(&next, root, path, why, sizeof(why)) == 1, "links: saved again");
    ToriMem_Free(ToriMem_Editor(), got);
    ToriMem_Free(ToriMem_Editor(), want);
    ToriRSMapEd_LinksStateFree(&loaded);
    ToriRSMapEd_LinksStateFree(&next);
    return reread;
}

static void
test_links(const char* scratch)
{
    char root[1024];
    char path[1100];
    char file[1100];
    struct ToriRSMapEdLinksState state;
    char why[512];
    int reread;

    snprintf(root, sizeof(root), "%s/links_tree", scratch);
    snprintf(path, sizeof(path), "%s/links.bin", scratch);
    write_tree(root);
    (void)remove(path);
    check(ToriRSMapEd_LinksStateLoad(path, root, "t", &state, why, sizeof(why)) == 0, "links: nothing saved yet");
    ToriRSMapEd_LinksStateFree(&state);
    check(ToriRSMapEd_LinksStateBuild(root, "t", NULL, &state, why, sizeof(why)) == 1, "links: built from nothing");
    check(state.index.count == 2, "links: the two headers of a.rs2");
    check(ToriRSMapEd_LinksStateSave(&state, root, path, why, sizeof(why)) == 1, "links: saved");
    ToriRSMapEd_LinksStateFree(&state);

    reread = links_round(root, path, "round trip");
    check(reread == 0, "links round trip: an unchanged tree reads no file again");

    put(root, "scripts/area_a/t/a.rs2", "[opnpc1,guide]\n~chatnpc(\"hi\");\n\n[oploc1,door_a]\n\n[oploc1,lever]\n", 30);
    reread = links_round(root, path, "edited script");
    check(reread == 1, "links edited script: only it is read again");

    /* A new file is in no revconfig until its list names it. */
    put(root, "scripts/area_a/t/b.rs2", "[opnpc2,guide]\n", 30);
    reread = links_round(root, path, "unlisted script");
    check(reread == 0, "links unlisted script: in no revconfig, nothing read");
    put(root, "pack/t/script.packsources",
        "scripts/area_a/t/a.rs2\nscripts/area_a/t/b.rs2\n", 30);
    reread = links_round(root, path, "new script");
    check(reread == 1, "links new script: its line added, only it is read");

    snprintf(file, sizeof(file), "%s/scripts/area_a/t/b.rs2", root);
    check(remove(file) == 0, "links: delete a script");
    put(root, "pack/t/script.packsources", "scripts/area_a/t/a.rs2\n", 30);
    reread = links_round(root, path, "deleted script");
    check(reread == 0, "links deleted script: nothing read");

    /* Racy: saved within 2 s of its write, rewritten to other bytes of the
     * same size under the same mtime: still read again. */
    put(root, "scripts/area_a/t/c.rs2", "[opnpc3,guide]\n", 0);
    put(root, "pack/t/script.packsources",
        "scripts/area_a/t/a.rs2\nscripts/area_a/t/c.rs2\n", 30);
    (void)links_round(root, path, "racy (first)");
    snprintf(file, sizeof(file), "%s/scripts/area_a/t/c.rs2", root);
    rewrite_same_mtime(file, "[opnpc4,guide]\n");
    reread = links_round(root, path, "racy same-size same-mtime edit");
    check(reread >= 1, "links racy: the racy file is read again");

    /* An edit to a script the state holds is taken in without a walk; a
     * new script no list names is in no revconfig; a list's change needs
     * one. */
    {
        struct ToriRSMapEdLinksState held;
        const char* edited[] = { "scripts/area_a/t/a.rs2" };
        const char* added[] = { "scripts/area_a/t/d.rs2" };
        char* want;
        char* got;
        check(ToriRSMapEd_LinksStateLoad(path, root, "t", &held, why, sizeof(why)) == 1, "links update: loads");
        put(root, "scripts/area_a/t/a.rs2", "[opnpc1,guide]\n\n[oploc2,door_a]\n", 20);
        check(ToriRSMapEd_LinksStateUpdateFiles(root, &held, edited, 1) == 1, "links update: an edited script, read alone");
        want = links_fresh_dump(root);
        got = ToriRSMapEd_LinksStateDump(&held);
        check(strcmp(want, got) == 0, "links update: equal to a fresh build");
        ToriMem_Free(ToriMem_Editor(), want);
        ToriMem_Free(ToriMem_Editor(), got);
        check(ToriRSMapEd_LinksStateUpdateFiles(root, &held, edited, 1) == 0, "links update: again, nothing changed");
        put(root, "scripts/area_a/t/d.rs2", "[opnpc5,guide]\n", 20);
        check(ToriRSMapEd_LinksStateUpdateFiles(root, &held, added, 1) == 0,
            "links update: a new script no list names changes nothing");
        {
            const char* list[] = { "pack/t/script.packsources" };
            check(ToriRSMapEd_LinksStateUpdateFiles(root, &held, list, 1) == -1, "links update: a list's change asks for a walk");
        }
        ToriRSMapEd_LinksStateFree(&held);
    }

    /* A damaged file and a truncated one are refused. */
    {
        long const size = file_size(path);
        char* bytes = malloc((size_t)size);
        FILE* f = fopen(path, "rb");
        check(f && fread(bytes, 1, (size_t)size, f) == (size_t)size, "links: read the file");
        if( f )
            fclose(f);
        bytes[size - 3] ^= 0x5A;
        f = fopen(path, "wb");
        fwrite(bytes, 1, (size_t)size, f);
        fclose(f);
        check(ToriRSMapEd_LinksStateLoad(path, root, "t", &state, why, sizeof(why)) == 0 && strstr(why, "checksum"),
            "links: a damaged file is refused by its checksum");
        ToriRSMapEd_LinksStateFree(&state);
        f = fopen(path, "wb");
        fwrite(bytes, 1, (size_t)size / 2, f);
        fclose(f);
        check(ToriRSMapEd_LinksStateLoad(path, root, "t", &state, why, sizeof(why)) == 0 && strstr(why, "truncated"),
            "links: a truncated file is refused");
        ToriRSMapEd_LinksStateFree(&state);
        free(bytes);
    }
    check(ToriRSMapEd_LinksStateLoad(path, "/elsewhere", "t", &state, why, sizeof(why)) == 0,
        "links: another tree's file is refused");
    ToriRSMapEd_LinksStateFree(&state);
    rm_rf(root);
}

/* ---- the watcher: an edit outside the editor, and the editor's own save ------- */

static int
links_has(
    struct ToriRSMapEd* maped,
    const char* trigger,
    const char* subject)
{
    for( int i = 0; i < maped->links_state.index.count; i++ )
        if( strcmp(maped->links_state.index.headers[i].trigger, trigger) == 0
            && strcmp(maped->links_state.index.headers[i].subject, subject) == 0 )
            return 1;
    return 0;
}

static void
test_watch(const char* scratch)
{
    char root[1024];
    char dir[1024];
    char names[1024];
    uint32_t flags = 0;
    uint32_t total = 0;
    static struct ToriRSMapEd maped;
    struct ToriRSMapEdCatalogCounters before;
    struct ToriRSMapEdCatalogCounters after;
    double t0;
    double seen_catalog = -1.0;
    double seen_links = -1.0;

    snprintf(root, sizeof(root), "%s/watch_tree", scratch);
    snprintf(dir, sizeof(dir), "%s/watch_session/catalog", scratch);
    rm_rf(dir);
    write_tree(root);
    ToriRSMapEd_Open(&maped, root, NULL);
    (void)ToriRSMapEdCatalog_PersistIn(maped.catalog, dir, 0);
    ToriRSMapEd_LinksPersistIn(&maped, dir, 0);
    ToriRSMapEd_WatchStart(&maped);
    /* By time, not by passes: on a busy machine a million passes can go by
     * before the build's thread is given a turn. */
    for( double const until = now_ms() + 120000.0;
         now_ms() < until && (!ToriRSMapEdCatalog_Built(maped.catalog) || !maped.links_loaded || maped.links_job); )
        ToriRSMapEd_Service(&maped);
    check(links_has(&maped, "oploc1", "door_a"), "watch: the links hold a.rs2's header");
    if( !maped.watch )
    {
        printf("catalog_persist: no file watcher here: the watcher's cases are skipped\n");
        ToriRSMapEd_Close(&maped);
        return;
    }
    /* Another program writes a record file and a script, and names the
     * script in the world's list. */
    t0 = now_ms();
    put(root, "scripts/area_a/t/a.loc",
        "[gate_a]\ncategory=gate_cat\n\n[door_watched]\nname=Door Watched\nop1=Open\n", 0);
    put(root, "scripts/area_a/t/w.rs2", "[oploc1,door_watched]\n", 0);
    put(root, "pack/t/script.packsources",
        "scripts/area_a/t/a.rs2\nscripts/area_a/t/w.rs2\n", 0);
    while( now_ms() - t0 < 5000.0 && (seen_catalog < 0.0 || seen_links < 0.0) )
    {
        ToriRSMapEd_Service(&maped);
        if( seen_catalog < 0.0 )
        {
            ask(&maped, TORIRSMAPED_CATALOG_LOC, "door_watched", names, sizeof(names), &flags, &total);
            if( total == 1 )
                seen_catalog = now_ms() - t0;
        }
        if( seen_links < 0.0 && !maped.links_stale && !maped.links_job && links_has(&maped, "oploc1", "door_watched") )
            seen_links = now_ms() - t0;
    }
    printf("catalog_persist: an edit outside the editor: catalog after %.0f ms, links after %.0f ms\n", seen_catalog,
        seen_links);
    check(seen_catalog >= 0.0 && seen_catalog < 1000.0, "watch: a record file written outside shows within 1 s");
    check(seen_links >= 0.0 && seen_links < 1000.0, "watch: a script written outside is in the links within 1 s");

    /* Another program edits a script the links hold: read alone, at once. */
    t0 = now_ms();
    seen_links = -1.0;
    put(root, "scripts/area_a/t/w.rs2", "[oploc1,door_watched]\n[oploc2,door_watched]\n", 0);
    while( now_ms() - t0 < 5000.0 && seen_links < 0.0 )
    {
        ToriRSMapEd_Service(&maped);
        if( !maped.links_stale && !maped.links_job && links_has(&maped, "oploc2", "door_watched") )
            seen_links = now_ms() - t0;
    }
    printf("catalog_persist: a script edited outside the editor: links after %.0f ms\n", seen_links);
    check(seen_links >= 0.0 && seen_links < 1000.0, "watch: a script edited outside is in the links within 1 s");

    /* The editor's own save: its RefreshPaths takes the file in once; the
     * watcher's events for that write change nothing more. */
    t0 = now_ms();
    while( now_ms() - t0 < 400.0 )
        ToriRSMapEd_Service(&maped);
    ToriRSMapEdCatalog_Counters(maped.catalog, &before);
    put(root, "scripts/area_a/t/a.loc",
        "[gate_a]\ncategory=gate_cat\n\n[door_watched]\nname=Door Watched 2\nop1=Open\n", 0);
    {
        const char* rels[] = { "scripts/area_a/t/a.loc" };
        (void)ToriRSMapEdCatalog_RefreshPaths(maped.catalog, rels, 1);
    }
    t0 = now_ms();
    while( now_ms() - t0 < 600.0 )
        ToriRSMapEd_Service(&maped);
    ToriRSMapEdCatalog_Counters(maped.catalog, &after);
    check(after.merges - before.merges == 1, "watch: the editor's own save is merged once, not again for its events");
    printf("catalog_persist: own save: %ld merge(s)\n", after.merges - before.merges);

    /* A world's first save: its files go in a folder the save makes
     * (scripts/area_b/t/), each through a temporary, and the world's lists
     * name them (pack/t/loc.packsources, pack/t/script.packsources, each
     * through its own temporary) -- the editor server's file host writing
     * as a save (or Make copy) writes, then what the server does after it
     * (catalog_saved). None of it is a change made outside the editor: no
     * path is named to the windows. */
    {
        static const char* const k_loc = "scripts/area_b/t/new.loc";
        static const char* const k_rs2 = "scripts/area_b/t/new.rs2";
        static const char* const k_loc_text = "[door_saved]\nname=Door Saved\nop1=Open\n";
        static const char* const k_rs2_text = "[oploc1,door_saved]\n";
        long const own_before = maped.watch_own_events;
        long named_before = maped.watch_named_paths;
        long own_after;
        char list_path[1100];
        char list[4096];
        size_t got = 0;
        FILE* f;

        t0 = now_ms();
        while( now_ms() - t0 < 400.0 )
            ToriRSMapEd_Service(&maped);
        check(Editor_HostLocalWriteFile(&maped.files, k_loc, k_loc_text, strlen(k_loc_text)) == EDITOR_HOST_OK,
            "watch: the first save writes its record file in a new folder");
        Editor_HostLocalListNote(&maped.files, k_loc, 1);
        check(Editor_HostLocalWriteFile(&maped.files, k_rs2, k_rs2_text, strlen(k_rs2_text)) == EDITOR_HOST_OK,
            "watch: ...and a script beside it");
        Editor_HostLocalListNote(&maped.files, k_rs2, 1);
        {
            const char* rels[] = { k_loc, "pack/t/loc.packsources", k_rs2, "pack/t/script.packsources" };
            (void)ToriRSMapEdCatalog_RefreshPaths(maped.catalog, rels, 4);
            maped.links_stale = 1;
            maped.links_stale_serial++;
        }
        snprintf(list_path, sizeof(list_path), "%s/pack/t/loc.packsources", root);
        f = fopen(list_path, "rb");
        if( f )
        {
            got = fread(list, 1, sizeof(list) - 1, f);
            fclose(f);
        }
        list[got] = '\0';
        check(strstr(list, k_loc) != NULL, "watch: the save's list names the new file");
        t0 = now_ms();
        while( now_ms() - t0 < 1000.0 || maped.links_stale || maped.links_job )
            ToriRSMapEd_Service(&maped);
        own_after = maped.watch_own_events;
        printf("catalog_persist: first save in a new folder: %ld event(s) its own, %ld path(s) named\n",
            own_after - own_before, maped.watch_named_paths - named_before);
        check(own_after - own_before >= 5,
            "watch: the save's events (folder, temporaries, files, lists) reached the watcher as its own");
        check(maped.watch_named_paths == named_before,
            "watch: a save that makes a folder names nothing as changed outside the editor");
        check(links_has(&maped, "oploc1", "door_saved"), "watch: the links hold the saved script");

        /* Then another program edits both files that save made: neither is
         * taken as the server's own, the script is named to the windows,
         * and both are taken in. */
        t0 = now_ms();
        seen_catalog = -1.0;
        seen_links = -1.0;
        named_before = maped.watch_named_paths;
        put(root, k_loc, "[door_saved]\nname=Door Saved\nop1=Open\n\n[door_outside]\nname=Door Outside\n", 0);
        put(root, k_rs2, "[oploc1,door_saved]\n[oploc2,door_saved]\n", 0);
        while( now_ms() - t0 < 5000.0 && (seen_catalog < 0.0 || seen_links < 0.0) )
        {
            ToriRSMapEd_Service(&maped);
            if( seen_catalog < 0.0 )
            {
                ask(&maped, TORIRSMAPED_CATALOG_LOC, "door_outside", names, sizeof(names), &flags, &total);
                if( total == 1 )
                    seen_catalog = now_ms() - t0;
            }
            if( seen_links < 0.0 && !maped.links_stale && !maped.links_job && links_has(&maped, "oploc2", "door_saved") )
                seen_links = now_ms() - t0;
        }
        printf("catalog_persist: another program's edit of the saved files: catalog after %.0f ms, links after %.0f "
               "ms, %ld path(s) named, %ld event(s) taken as own\n",
            seen_catalog, seen_links, maped.watch_named_paths - named_before, maped.watch_own_events - own_after);
        check(seen_catalog >= 0.0, "watch: another program's edit of a record file the editor made is taken in");
        check(seen_links >= 0.0, "watch: another program's edit of a script the editor made is in the links");
        check(maped.watch_own_events == own_after, "watch: another program's edits are not taken as the server's own");
        check(maped.watch_named_paths > named_before,
            "watch: another program's edit of a file the editor made is named as changed outside the editor");
    }
    ToriRSMapEd_Close(&maped);
}


static void
test_prune(const char* scratch)
{
    char sessions[1024];
    char path[1200];
    snprintf(sessions, sizeof(sessions), "%s/prune_sessions", scratch);
    rm_rf(sessions);
    put(sessions, "old/ports.ini", "game = 1\n", 40 * 24 * 3600);
    put(sessions, "old/catalog/index.bin", "x", 40 * 24 * 3600);
    put(sessions, "old/catalog/links.bin", "x", 40 * 24 * 3600);
    put(sessions, "live/ports.ini", "game = 1\n", 40 * 24 * 3600);
    put(sessions, "live/session.json", "{}", 40 * 24 * 3600);
    put(sessions, "live/catalog/index.bin", "x", 40 * 24 * 3600);
    put(sessions, "recent/ports.ini", "game = 1\n", 2 * 24 * 3600);
    put(sessions, "recent/catalog/index.bin", "x", 2 * 24 * 3600);
    put(sessions, "mine/catalog/index.bin", "x", 40 * 24 * 3600);
    snprintf(path, sizeof(path), "%s/mine", sessions);
    check(ToriRSMapEdCatalog_PruneSessions(sessions, path, 30) == 1, "prune: one old session's indexes go");
    snprintf(path, sizeof(path), "%s/old/catalog/index.bin", sessions);
    check(file_size(path) < 0, "prune: the old session's index is gone");
    snprintf(path, sizeof(path), "%s/old/catalog/links.bin", sessions);
    check(file_size(path) < 0, "prune: and its links");
    snprintf(path, sizeof(path), "%s/live/catalog/index.bin", sessions);
    check(file_size(path) > 0, "prune: an open session's index stays");
    snprintf(path, sizeof(path), "%s/recent/catalog/index.bin", sessions);
    check(file_size(path) > 0, "prune: a recent session's index stays");
    snprintf(path, sizeof(path), "%s/mine/catalog/index.bin", sessions);
    check(file_size(path) > 0, "prune: the session that prunes keeps its own");
    rm_rf(sessions);
}

static void
test_server_twice(const char* scratch)
{
    char root[1024];
    char dir[1024];
    char names[1024];
    uint32_t flags = 0;
    uint32_t total = 0;
    static struct ToriRSMapEd maped;
    double t0;

    snprintf(root, sizeof(root), "%s/server_tree", scratch);
    snprintf(dir, sizeof(dir), "%s/server_session/catalog", scratch);
    rm_rf(dir);
    write_tree(root);

    /* First start: builds, answers once built, saves on close. */
    ToriRSMapEd_Open(&maped, root, NULL);
    check(ToriRSMapEdCatalog_PersistIn(maped.catalog, dir, 0) == 0, "server, first start: nothing saved");
    for( double const until = now_ms() + 120000.0; now_ms() < until && !ToriRSMapEdCatalog_Built(maped.catalog); )
        ToriRSMapEd_Service(&maped);
    ask(&maped, TORIRSMAPED_CATALOG_LOC, "door", names, sizeof(names), &flags, &total);
    check(total == 2 && !(flags & TORIRSMAPED_CATALOG_PAGE_PARTIAL), "server, first start: two doors once built");
    ToriRSMapEd_Close(&maped);

    /* Between the starts, another program (the owner's text editor) edits a
     * record file: a new loc in it. */
    put(root, "scripts/area_a/t/a.loc",
        "[gate_a]\ncategory=gate_cat\n\n[door_extra]\nname=Door Extra\nop1=Open\n", 0);

    /* Second start: the first query answers at once, whole, from the file. */
    t0 = now_ms();
    ToriRSMapEd_Open(&maped, root, NULL);
    check(ToriRSMapEdCatalog_PersistIn(maped.catalog, dir, 0) == 1, "server, second start: the saved index loads");
    ask(&maped, TORIRSMAPED_CATALOG_LOC, "door", names, sizeof(names), &flags, &total);
    printf("catalog_persist: second start answered '%s' (%u) %.1f ms after open\n", names, total, now_ms() - t0);
    check(total >= 2 && !(flags & TORIRSMAPED_CATALOG_PAGE_PARTIAL),
        "server, second start: the first query answers whole, from the saved index, before any service pass");
    /* The validation runs on the service pass; then the edit is served. */
    for( double const until = now_ms() + 120000.0; now_ms() < until; )
    {
        struct ToriRSMapEdCatalogPersistState state;
        ToriRSMapEd_Service(&maped);
        ToriRSMapEdCatalog_PersistState(maped.catalog, &state);
        if( state.validated )
            break;
    }
    ask(&maped, TORIRSMAPED_CATALOG_LOC, "door", names, sizeof(names), &flags, &total);
    check(total == 3 && strstr(names, "door_extra") != NULL,
        "server, second start: after validation the other program's new loc is listed");
    {
        char diff[1024];
        check(ToriRSMapEdCatalog_VerifyNow(maped.catalog, diff, sizeof(diff)) == 0,
            "server, second start: equal to a fresh build");
    }
    ToriRSMapEd_Close(&maped);
}

/* ---- the real tree (printed) -------------------------------------------------- */

static void
test_real(
    const char* scratch,
    const char* content)
{
    char dir[1024];
    struct ToriRSMapEdCatalog* catalog;
    struct ToriRSMapEdCatalogPersistState state;
    double t0;
    char diff[2048];

    snprintf(dir, sizeof(dir), "%s/real_session/catalog", scratch);
    rm_rf(dir);
    t0 = now_ms();
    catalog = start(content, dir, &state);
    settle(catalog);
    printf("catalog_persist: real tree from nothing: %.0f ms\n", now_ms() - t0);
    t0 = now_ms();
    check(ToriRSMapEdCatalog_PersistFlush(catalog) == 1, "real tree: saved");
    printf("catalog_persist: real tree saved in %.0f ms\n", now_ms() - t0);
    ToriRSMapEdCatalog_Free(catalog);
    t0 = now_ms();
    catalog = start(content, dir, &state);
    printf("catalog_persist: real tree from the saved index: serving after %.0f ms\n", now_ms() - t0);
    check(state.loaded, "real tree: the saved index loads");
    settle(catalog);
    ToriRSMapEdCatalog_PersistState(catalog, &state);
    printf("catalog_persist: real tree validated in %.0f ms (%d parsed again, %d gone)\n", state.validate_ms,
        state.validate_parsed, state.validate_removed);
    t0 = now_ms();
    check(ToriRSMapEdCatalog_VerifyNow(catalog, diff, sizeof(diff)) == 0, "real tree: equal to a fresh build");
    if( diff[0] )
        fprintf(stderr, "%s", diff);
    printf("catalog_persist: real tree verify (a fresh build and both dumps) %.0f ms\n", now_ms() - t0);
    /* One parse thread and many build the same index. */
    {
        static char one[] = "TORIRS_CATALOG_THREADS=1";
        static char many[] = "TORIRS_CATALOG_THREADS=";
        putenv(one);
        t0 = now_ms();
        check(ToriRSMapEdCatalog_VerifyNow(catalog, diff, sizeof(diff)) == 0,
            "real tree: a build on one parse thread equals the served one (built on many)");
        printf("catalog_persist: real tree verify on one parse thread %.0f ms\n", now_ms() - t0);
        putenv(many);
    }
    /* The links' answers from the indexes equal the answers from reading
     * the files (Open config from the catalog, spawn rows from the state). */
    {
        static const char* const entities[][2] = { { "npc", "hans" }, { "npc", "man" }, { "loc", "loc_1530" },
            { "obj", "coins" }, { "npc", "thistle_elder" } };
        struct ToriRSMapEdLinksState state;
        struct ToriRSMapEdLink* a = calloc(TORIRSMAPED_LINKS_ROWS_MAX, sizeof(*a));
        struct ToriRSMapEdLink* b = calloc(TORIRSMAPED_LINKS_ROWS_MAX, sizeof(*b));
        char why[512];
        double t_build;
        t0 = now_ms();
        check(ToriRSMapEd_LinksStateBuild(content, "torirs", NULL, &state, why, sizeof(why)) == 1,
            "real tree: the links state of torirs builds");
        t_build = now_ms() - t0;
        printf("catalog_persist: real tree links state from nothing: %.0f ms (%d files, %d headers, %d spawn rows)\n",
            t_build, state.set.file_count, state.index.count, state.spawn_row_count);
        for( size_t e = 0; e < sizeof(entities) / sizeof(entities[0]); e++ )
        {
            char rels[64][TORIRSMAPED_CATALOG_RECORD_PATH_MAX];
            int lines[64];
            const char* names[64];
            int na;
            int nb;
            int nr;
            double t_read;
            double t_index;
            char label[200];
            t0 = now_ms();
            na = ToriRSMapEd_LinksConfig(content, &state.set, entities[e][0], entities[e][1], a, TORIRSMAPED_LINKS_ROWS_MAX);
            t_read = now_ms() - t0;
            t0 = now_ms();
            nr = ToriRSMapEdCatalog_RecordLines(catalog, entities[e][0], entities[e][1], rels, lines, 64);
            for( int i = 0; i < nr; i++ )
                names[i] = rels[i];
            nb = ToriRSMapEd_LinksConfigFrom(content, &state.set, entities[e][0], entities[e][1], names, lines,
                nr < 0 ? 0 : nr, b, TORIRSMAPED_LINKS_ROWS_MAX);
            t_index = now_ms() - t0;
            snprintf(label, sizeof(label), "real tree: Open config of %s %s from the catalog equals reading the files",
                entities[e][0], entities[e][1]);
            check(na == nb && memcmp(a, b, (size_t)na * sizeof(*a)) == 0, label);
            if( na != nb || memcmp(a, b, (size_t)na * sizeof(*a)) != 0 )
                for( int i = 0; i < (na > nb ? na : nb); i++ )
                    fprintf(stderr, "  read %s:%d r%d | index %s:%d r%d\n", i < na ? a[i].rel : "-", i < na ? a[i].line : 0,
                        i < na ? a[i].config_rank : 0, i < nb ? b[i].rel : "-", i < nb ? b[i].line : 0,
                        i < nb ? b[i].config_rank : 0);
            t0 = now_ms();
            na = ToriRSMapEd_LinksSpawns(content, &state.set, entities[e][0], entities[e][1], -1, 0, 0, a,
                TORIRSMAPED_LINKS_ROWS_MAX);
            t_read += now_ms() - t0;
            t0 = now_ms();
            nb = ToriRSMapEd_LinksSpawnsIndexed(&state, entities[e][0], entities[e][1], -1, 0, 0, b,
                TORIRSMAPED_LINKS_ROWS_MAX);
            t_index += now_ms() - t0;
            snprintf(label, sizeof(label), "real tree: spawn rows of %s %s from the state equal reading the files",
                entities[e][0], entities[e][1]);
            check(na == nb && memcmp(a, b, (size_t)na * sizeof(*a)) == 0, label);
            printf("catalog_persist: links %s %s: config+spawns by reading %.1f ms, from the indexes %.2f ms\n",
                entities[e][0], entities[e][1], t_read, t_index);
        }
        ToriRSMapEd_LinksStateFree(&state);
        free(a);
        free(b);
    }
    ToriRSMapEdCatalog_Free(catalog);
    rm_rf(dir);
}

int
main(
    int argc,
    char** argv)
{
    if( argc < 2 )
    {
        fprintf(stderr, "usage: catalog_persist_test <scratch-dir> [<content-dir>]\n");
        return 2;
    }
    test_cases(argv[1]);
    test_server_twice(argv[1]);
    test_links(argv[1]);
    test_watch(argv[1]);
    test_prune(argv[1]);
    if( argc > 2 && argv[2][0] )
    {
        struct stat st;
        char meta[1100];
        snprintf(meta, sizeof(meta), "%s/meta.ini", argv[2]);
        if( stat(meta, &st) == 0 )
            test_real(argv[1], argv[2]);
        else
            printf("catalog_persist: no content tree at %s: the real tree's round trip is skipped\n", argv[2]);
    }
    printf("catalog_persist_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
