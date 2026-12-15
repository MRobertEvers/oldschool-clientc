/*
 * torirspack's id policy and carried lines, on small pack revconfigs written
 * under $TMPDIR. No cache is read.
 *
 *   make -C src PLATFORM_OBJ_BASE=<objdir> test-torirspack
 */
#include "torirspack_policy.h"

#include "rscache_packrevconfig.h"
#include "cachepack.h"
#include "cp_merge.h"
#include "rscache_register.h"
#include "rscache_profile.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        g_checks++;                                                                    \
        if( !(cond) )                                                                  \
        {                                                                              \
            g_failures++;                                                              \
            fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                              \
    } while( 0 )

static char g_dir[512];

static void
put(
    const char* rel,
    const char* text)
{
    char path[1024];
    FILE* out;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    for( char* c = path + strlen(g_dir) + 1; *c; c++ )
    {
        if( *c == '/' )
        {
            *c = '\0';
            mkdir(path, 0755);
            *c = '/';
        }
    }
    out = fopen(path, "wb");
    if( !out )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fputs(text, out);
    fclose(out);
}

struct Loaded
{
    struct TorirsPack_Policy policy;
    struct RSCache_PackRevPolicy rs;
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
};

static void
load(
    struct Loaded* l,
    const char* rel)
{
    struct RSCache_PackRevLoadOptions options;
    char path[1024];

    memset(l, 0, sizeof(*l));
    TorirsPack_PolicyInit(&l->policy, &l->rs);
    memset(&options, 0, sizeof(options));
    options.policy = &l->rs;
    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    l->result = RSCache_PackRevLoad(path, &options, &l->config, &l->err);
}

static void
unload(struct Loaded* l)
{
    RSCache_PackRevFree(&l->config);
    TorirsPack_PolicyFree(&l->policy);
}

static uint32_t
id_of(
    const struct RSCache_PackRevConfig* config,
    const char* type,
    const char* name)
{
    const struct RSCache_PackRevType* t = RSCache_PackRevTypeNamed(config, type);
    const struct RSCache_PackRevRecord* r = t ? RSCache_PackRevRecordNamed(t, name) : NULL;

    return r ? r->id : 0xFFFFFFFFu;
}

static int
ends_with(
    const char* text,
    const char* tail)
{
    size_t a = strlen(text);
    size_t b = strlen(tail);

    return a >= b && strcmp(text + a - b, tail) == 0;
}

static int
has_error(
    const struct TorirsPack_Errors* errors,
    const char* file_tail,
    int line,
    const char* words)
{
    for( int e = 0; e < errors->count; e++ )
    {
        const struct RSCache_PackRevError* error = &errors->list[e];

        if( ends_with(error->file, file_tail) && error->line == line &&
            strstr(error->message, words) )
            return 1;
    }
    return 0;
}

static void
write_world(void)
{
    put("world/content/configs/osrs243/all.npc", "");
    put("world/content/server/scripts/x.rs2", "");
    put("world/content/port/renames.compack", "npc old_guard=guard\n");
    put("world/pack/w/pack_revconfig_w.ini",
        "[pack]\nrevision = 243\nepoch = dat2\n"
        "[ids]\nwide = all\n"
        "[sources]\ncontent = ../../content\nbase = /nowhere/cache\nrev = osrs243\n"
        "configs = configs server/scripts\n"
        "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n7 = m.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = s.pack\n7 = m.pack\n");
    /* One id table per type, named on both lines: the client takes its
     * pinned lines, the server every line. */
    put("world/pack/w/c.pack", "9 = npc @ npc.pack\n6 = loc @ loc.pack\n16 = varp @ varp.pack\n");
    put("world/pack/w/s.pack", "9 = npc @ npc.pack\n6 = loc @ loc.pack\n16 = varp @ varp.pack\n");
    put("world/pack/w/m.pack", "0 = model_zero\n5 = model_five\nmodel_new\n");
    put("world/pack/w/npc.pack", "0=hans\n1=man\n5=guard\n40000=added_client_npc\n");
    put("world/pack/w/varp.pack", "0=quest_points\nnew_server_varp\nanother_server_varp\n");
    put("world/pack/w/loc.pack", "70000=big_loc\n70001=next_loc\n");
}

static void
test_policy(void)
{
    struct Loaded l;
    struct TorirsPack_Carried carried;
    struct TorirsPack_Errors errors;
    struct TorirsPack_TypeCounts counts[8];
    const struct RSCache_PackRevType* npc;

    write_world();
    load(&l, "world/pack/w/pack_revconfig_w.ini");
    if( l.result != RSCACHE_PACKREV_OK )
        fprintf(stderr, "%s:%d: %s\n", l.err.file, l.err.line, l.err.message);
    CHECK(l.result == RSCACHE_PACKREV_OK);
    CHECK(l.policy.wide_errors.count == 0);
    CHECK(TorirsPack_ClientOutputs(&l.config) == 1u);

    /* Pinned lines keep their ids. */
    CHECK(id_of(&l.config, "npc", "hans") == 0);
    CHECK(id_of(&l.config, "npc", "guard") == 5);
    CHECK(id_of(&l.config, "npc", "added_client_npc") == 40000);
    /* A bare line is server-only: from 0x01000000, by its place among the
     * table's bare lines. */
    CHECK(id_of(&l.config, "varp", "quest_points") == 0);
    CHECK(id_of(&l.config, "varp", "new_server_varp") == TORIRSPACK_SERVER_BASE);
    CHECK(id_of(&l.config, "varp", "another_server_varp") == TORIRSPACK_SERVER_BASE + 1);
    npc = RSCache_PackRevTypeNamed(&l.config, "npc");
    CHECK(npc != NULL);
    /* Wide loc: a pin past 16 bits is fine. */
    CHECK(id_of(&l.config, "loc", "big_loc") == 70000);
    CHECK(id_of(&l.config, "loc", "next_loc") == 70001);
    /* Groups: after the highest pinned group. */
    {
        const struct RSCache_PackRevIndex* models = RSCache_PackRevIndexFind(&l.config, 7);
        const struct RSCache_PackRevGroup* g =
            models ? RSCache_PackRevGroupNamed(models, "model_new") : NULL;

        CHECK(g && g->id == 6);
    }

    memset(&errors, 0, sizeof(errors));
    CHECK(TorirsPack_CarriedRead(&l.config, &carried, &errors));
    for( int e = 0; e < errors.count; e++ )
        fprintf(stderr, "unexpected: %s:%d: %s\n", errors.list[e].file, errors.list[e].line,
                errors.list[e].message);
    CHECK(carried.wide.all);
    CHECK(TorirsPack_WideMask(&carried.wide) == RSCACHE_WIDE_ALL);
    CHECK(ends_with(carried.sources.content, "/pack/w/../../content"));
    CHECK(strcmp(carried.sources.base, "/nowhere/cache") == 0);
    CHECK(strcmp(carried.sources.rev, "osrs243") == 0);
    CHECK(carried.sources.root_count == 2 &&
          strcmp(carried.sources.roots[1], "server/scripts") == 0);
    CHECK(ends_with(carried.renames.path, "/content/port/renames.compack"));
    CHECK(carried.renames.count == 1 &&
          strcmp(carried.renames.list[0].old_name, "old_guard") == 0 &&
          strcmp(carried.renames.list[0].new_name, "guard") == 0);
    CHECK(TorirsPack_CheckPinned(&l.config, &carried.wide, &errors));
    CHECK(TorirsPack_ClientLimit(&carried.wide, "npc") == TORIRSPACK_SERVER_BASE - 1);
    CHECK(TorirsPack_ClientLimit(&carried.wide, "spotanim") == 0xFFFF);
    CHECK(TorirsPack_ClientLimit(&carried.wide, "loc") == TORIRSPACK_SERVER_BASE - 1);
    CHECK(TorirsPack_ClientLimit(&carried.wide, "enum") == TORIRSPACK_SERVER_BASE - 1);
    /* `all` widens varp and varbit; narrow, their client ids are two bytes
     * (VARP_SMALL's id, a varbit's basevar). */
    CHECK(TorirsPack_ClientLimit(&carried.wide, "varp") == TORIRSPACK_SERVER_BASE - 1);
    CHECK(TorirsPack_ClientLimit(&carried.wide, "varbit") == TORIRSPACK_SERVER_BASE - 1);
    {
        struct TorirsPack_Wide narrow;

        memset(&narrow, 0, sizeof(narrow));
        CHECK(TorirsPack_ClientLimit(&narrow, "varp") == 0xFFFF);
        CHECK(TorirsPack_ClientLimit(&narrow, "varbit") == 0xFFFF);
    }

    CHECK(l.config.type_count <= 8);
    TorirsPack_CountTypes(&l.config, &carried.wide, counts);
    for( int t = 0; t < l.config.type_count; t++ )
    {
        if( strcmp(counts[t].type, "npc") == 0 )
        {
            CHECK(counts[t].pinned[TORIRSPACK_CLASS_CLIENT] == 4);
            CHECK(counts[t].assigned[TORIRSPACK_CLASS_CLIENT] == 0);
            CHECK(counts[t].pinned[TORIRSPACK_CLASS_SERVER] == 0);
            CHECK(counts[t].highest[TORIRSPACK_CLASS_CLIENT] == 40000);
        }
        if( strcmp(counts[t].type, "varp") == 0 )
        {
            /* The bare lines: the server's alone, numbered by the table. */
            CHECK(counts[t].pinned[TORIRSPACK_CLASS_CLIENT] == 1);
            CHECK(counts[t].pinned[TORIRSPACK_CLASS_SERVER] == 2);
            CHECK(counts[t].assigned[TORIRSPACK_CLASS_SERVER] == 0);
            CHECK(counts[t].highest[TORIRSPACK_CLASS_SERVER] == TORIRSPACK_SERVER_BASE + 1);
        }
    }
    TorirsPack_CarriedFree(&carried);
    TorirsPack_ErrorsFree(&errors);
    unload(&l);
}

/* `[ids] wide` is stated in every pack revconfig: `none` or a set, never
 * left out. */
static void
test_wide_stated(void)
{
    struct Loaded l;

    put("unstated/r.ini", "[pack]\nrevision = 243\nepoch = dat2\n"
                          "[sources]\ncontent = content\nconfigs = configs\n"
                          "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n");
    put("unstated/c.pack", "9 = npc @ npc.compack\n");
    put("unstated/npc.compack", "0=hans\n");
    put("unstated/content/configs/osrs243/all.npc", "");
    load(&l, "unstated/r.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    CHECK(has_error(&l.policy.wide_errors, "r.ini", 0, "is not stated"));
    unload(&l);

    put("none/r.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
                      "[sources]\ncontent = content\nconfigs = configs\n"
                      "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n");
    put("none/c.pack", "9 = npc @ npc.compack\n");
    put("none/npc.compack", "0=hans\n");
    put("none/content/configs/osrs243/all.npc", "");
    load(&l, "none/r.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    CHECK(l.policy.wide_errors.count == 0);
    CHECK(TorirsPack_WideMask(&l.policy.wide) == 0);
    unload(&l);
}

/* A wide set is a revision: one no table file names, or spelled another way,
 * is refused at build, with a sentence naming the file it would need. */
static void
test_wide_sets(void)
{
    static const struct
    {
        const char* wide;
        const char* error; /* NULL: accepted */
    } k_cases[] = {
        { "loc npc obj seq varp varbit", NULL },
        /* The sets before seq, then varp and varbit, joined: spelled, but no
         * revision speaks them. */
        { "loc npc obj", "3rd/rsprot/spec/tables/osrs243_loc_npc_obj.ini" },
        { "loc npc obj seq", "3rd/rsprot/spec/tables/osrs243_loc_npc_obj_seq.ini" },
        { "loc npc obj seq varp", "3rd/rsprot/spec/tables/osrs243_loc_npc_obj_seq_varp.ini" },
        { "varbit varp", "out of order or named twice" },
        { "all", NULL },
        { "", NULL },
        { "loc", "3rd/rsprot/spec/tables/osrs243_loc.ini" },
        { "npc obj", "3rd/rsprot/spec/tables/osrs243_npc_obj.ini" },
        /* No client set has param (a layout without params refuses it earlier). */
        { "param", "param" },
        { "obj npc loc", "out of order or named twice" },
        { "loc loc npc obj", "out of order or named twice" },
    };

    put("sets/content/configs/osrs243/all.npc", "");
    put("sets/c.pack", "9 = npc @ npc.compack\n6 = loc @ loc.compack\n10 = obj @ obj.compack\n"
                       "12 = seq @ seq.compack\n16 = varp @ varp.compack\n"
                       "14 = varbit @ varbit.compack\n");
    put("sets/varp.compack", "0=quest_points\n");
    put("sets/varbit.compack", "0=door_open\n");
    put("sets/npc.compack", "0=hans\n");
    put("sets/loc.compack", "0=tree\n");
    put("sets/obj.compack", "0=coins\n");
    put("sets/seq.compack", "0=idle\n");
    for( size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++ )
    {
        struct Loaded l;
        char text[512];

        snprintf(text, sizeof(text),
                 "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = %s\n"
                 "[sources]\ncontent = content\nconfigs = configs\n"
                 "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n",
                 k_cases[i].wide);
        put("sets/r.ini", text);
        load(&l, "sets/r.ini");
        CHECK(l.result == RSCACHE_PACKREV_OK);
        if( k_cases[i].error )
        {
            if( !has_error(&l.policy.wide_errors, "r.ini", 5, k_cases[i].error) )
                fprintf(stderr, "wide = %s: want an error naming %s\n", k_cases[i].wide,
                        k_cases[i].error);
            CHECK(has_error(&l.policy.wide_errors, "r.ini", 5, k_cases[i].error));
        }
        else
        {
            for( int e = 0; e < l.policy.wide_errors.count; e++ )
                fprintf(stderr, "wide = %s: unexpected %s\n", k_cases[i].wide,
                        l.policy.wide_errors.list[e].message);
            CHECK(l.policy.wide_errors.count == 0);
        }
        unload(&l);
    }
}

/* A narrow type's pin past its field, bad carried lines: every one reported
 * at its own file and line. */
static void
test_errors(void)
{
    struct Loaded l;
    struct TorirsPack_Carried carried;
    struct TorirsPack_Errors errors;

    put("bad/content/configs/osrs243/all.npc", "");
    put("bad/content/renames.txt", "npc a=b\nnot a rename\nnpc c=c\nnpc d = e\n");
    put("bad/pack_revconfig_bad.ini",
        "[pack]\nrevision = 243\nepoch = dat2\nrenames = content/renames.txt\n"
        "frobnicate = yes\n"
        "[ids]\nwide = nosuchtype\nnarrow = npc\n"
        "[sources]\ncontent = content\nconfigs = configs missing_dir\ncolour = blue\n"
        "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = s.pack\n");
    put("bad/c.pack", "9 = npc @ npc.compack\n");
    put("bad/s.pack", "9 = npc @ npc.compack srv.compack\n");
    put("bad/npc.compack", "0=hans\n70000=too_big\n");
    put("bad/srv.compack", "80000=server_big_is_fine\n");

    load(&l, "bad/pack_revconfig_bad.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    /* The policy read the wide line during the load and kept its error. */
    CHECK(has_error(&l.policy.wide_errors, "pack_revconfig_bad.ini", 7, "nosuchtype"));

    memset(&errors, 0, sizeof(errors));
    CHECK(!TorirsPack_CarriedRead(&l.config, &carried, &errors));
    CHECK(has_error(&errors, "pack_revconfig_bad.ini", 7, "nosuchtype"));
    CHECK(has_error(&errors, "pack_revconfig_bad.ini", 8, "only `wide`"));
    CHECK(has_error(&errors, "pack_revconfig_bad.ini", 11, "missing_dir"));
    CHECK(has_error(&errors, "pack_revconfig_bad.ini", 12, "colour"));
    CHECK(has_error(&errors, "pack_revconfig_bad.ini", 5, "frobnicate"));
    CHECK(has_error(&errors, "renames.txt", 2, "not `<type> <old>=<new>`"));
    CHECK(has_error(&errors, "renames.txt", 3, "to itself"));
    CHECK(has_error(&errors, "renames.txt", 4, "not `<type> <old>=<new>`"));
    CHECK(carried.renames.count == 1);

    CHECK(!TorirsPack_CheckPinned(&l.config, &carried.wide, &errors));
    CHECK(has_error(&errors, "/bad/npc.compack", 2, "too_big"));
    for( int e = 0; e < errors.count; e++ )
        CHECK(strstr(errors.list[e].message, "server_big_is_fine") == NULL);
    TorirsPack_CarriedFree(&carried);
    TorirsPack_ErrorsFree(&errors);
    unload(&l);

    /* `[ids] wide = all` lifts every type. */
    put("all/c.pack", "9 = npc @ npc.compack\n");
    put("all/npc.compack", "70000=big\n");
    put("all/r.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = all\n"
                     "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n");
    load(&l, "all/r.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    memset(&errors, 0, sizeof(errors));
    TorirsPack_CarriedRead(&l.config, &carried, &errors);
    CHECK(carried.wide.all);
    CHECK(TorirsPack_CheckPinned(&l.config, &carried.wide, &errors));
    /* No [sources] configs is the server's error, not rscache's. */
    CHECK(has_error(&errors, "r.ini", 0, "[sources] configs is not stated"));
    TorirsPack_CarriedFree(&carried);
    TorirsPack_ErrorsFree(&errors);
    unload(&l);
}

/* A bare npc line stops the load, naming the type: every npc ships in the
 * world's client, so its table pins it. */
static void
test_full(void)
{
    struct Loaded l;

    put("full/c.pack", "9 = npc @ npc.pack\n");
    put("full/npc.pack", "65535=last\none_more\n");
    put("full/r.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
                      "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n");
    load(&l, "full/r.ini");
    CHECK(l.result == RSCACHE_PACKREV_ERROR);
    CHECK(strstr(l.err.message, "npc") != NULL);
    unload(&l);
}

/*
 * The server agrees with the cache (docs/PACK_REVCONFIG.md): what a server
 * section's line for a client key is, by the field register's
 * `server_section` class. The build-level proof is the pure client's
 * byte-for-byte equality with the cache while 3,852 loc and 32 obj server
 * sections add a category; this pins the rule itself.
 */
static void
test_client_key_rules(void)
{
    static const char text[] = "[loc.category]\nscope = client\nclient = native\n"
                               "server_section = adds\n"
                               "[loc.desc]\nscope = client\nclient = native\n"
                               "server_section = own\n"
                               "[loc.name]\nscope = client\nclient = native\n";
    static const char bad[] = "[loc.category]\nscope = client\nserver_section = maybe\n";
    static const struct CP_KeySpec keys[] = {
        { "category", 0, NULL, NULL },
        { "desc", 0, NULL, NULL },
        { "name", 0, NULL, NULL },
        { "type", CP_KEY_TEXT_ONLY, NULL, NULL },
        { NULL, 0, NULL, NULL },
    };
    struct RSCache_Register* reg = calloc(1, sizeof(*reg));
    struct RSCache_Register* reg_bad = calloc(1, sizeof(*reg_bad));
    struct CP_MergeSet set;
    const struct RSCache_RegisterField* category;
    const struct RSCache_RegisterField* name;

    assert(reg);
    assert(reg_bad);
    RSCache_RegisterParse(reg, "loc", text, sizeof(text) - 1);
    CHECK(reg->rejected == 0);
    category = RSCache_RegisterFindLine(reg, "category");
    name = RSCache_RegisterFindLine(reg, "name");
    CHECK(category && category->server_section == RSCACHE_REGISTER_SERVER_SECTION_ADDS);
    CHECK(name && name->server_section == RSCACHE_REGISTER_SERVER_SECTION_NONE);
    RSCache_RegisterParse(reg_bad, "loc", bad, sizeof(bad) - 1);
    CHECK(reg_bad->rejected == 1);

    /* adds: allowed only where the cache's copy states none. */
    CHECK(cp_client_key_verdict(category, 0, 0) == CP_CLIENT_KEY_ACCEPT);
    CHECK(cp_client_key_verdict(category, 1, 1) == CP_CLIENT_KEY_REDUNDANT);
    CHECK(cp_client_key_verdict(category, 1, 0) == CP_CLIENT_KEY_DIFFERS);
    /* Any other client key: stating what the cache lacks is a fabrication. */
    CHECK(cp_client_key_verdict(name, 0, 0) == CP_CLIENT_KEY_DIFFERS);
    CHECK(cp_client_key_verdict(name, 1, 0) == CP_CLIENT_KEY_DIFFERS);
    CHECK(cp_client_key_verdict(name, 1, 1) == CP_CLIENT_KEY_REDUNDANT);
    CHECK(cp_client_key_verdict(NULL, 0, 0) == CP_CLIENT_KEY_DIFFERS);
    /* Both stating nothing is the cache's own (absent) value. */
    CHECK(cp_client_key_verdict(category, 0, 1) == CP_CLIENT_KEY_REDUNDANT);

    /* Which keys are client keys at all: `own` and text-only keys are not. */
    memset(&set, 0, sizeof(set));
    set.keys = keys;
    set.fields = reg;
    CHECK(cp_merge_client_key(&set, "category") == 1);
    CHECK(cp_merge_client_key(&set, "name") == 1);
    CHECK(cp_merge_client_key(&set, "desc") == 0);
    CHECK(cp_merge_client_key(&set, "type") == 0);
    CHECK(cp_merge_client_key(&set, "hitpoints") == 0);
    free(reg);
    free(reg_bad);
}

int
main(void)
{
    const char* tmp = getenv("TMPDIR");
    char command[700];

    snprintf(g_dir, sizeof(g_dir), "%s/torirspack_policy_test_%d", tmp && *tmp ? tmp : "/tmp",
             (int)getpid());
    mkdir(g_dir, 0755);
    test_policy();
    test_wide_sets();
    test_wide_stated();
    test_errors();
    test_full();
    test_client_key_rules();
    snprintf(command, sizeof(command), "rm -rf '%s'", g_dir);
    if( system(command) != 0 )
        fprintf(stderr, "could not remove %s\n", g_dir);
    printf("torirspack policy: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
