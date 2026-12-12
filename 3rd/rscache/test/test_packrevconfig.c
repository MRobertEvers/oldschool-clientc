/*
 * The pack revconfig (rscache_packrevconfig.h): named outputs and the masks
 * that say which output holds what, pinned and unpinned lines, id assignment
 * through a caller's policy, includes, carried sections, build state and the
 * restart outcome, the stamp, and the master index (255/255) built from a
 * cache's reference tables.
 *
 * rscache knows no output by meaning. The names "client" and "server" below
 * are this test's, and so are the rules in `struct rules`: they are the id
 * rules the game server's packer applies, written as that caller would write
 * them, to show the policy interface can say them.
 *
 * A group line and a tree's pack line share one grammar for the fields after
 * the name (rscache_packline.h); test_shared_line feeds the same lines to
 * both readers (this suite links tools/port_lostcity/lc_pack.c for that).
 *
 * The content trees are written here under $TMPDIR (or /tmp). The master index
 * is checked against a small cache written here too, and, when one is found,
 * against a real client cache (argv[1], else ./cache.osrs243 or
 * ../../cache.osrs243); without one that part says SKIP.
 */

#include "rscache.h"
#include "rscache_test.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "lc_pack.h"
#include "reference_table.h"
#include "rscache_packrevconfig.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HIGH 0x01000000u

static char g_dir[512];

static void
path_of(
    char* out,
    size_t size,
    const char* rel)
{
    snprintf(out, size, "%s/%s", g_dir, rel);
}

static void
mkdirs(const char* rel)
{
    char path[1024];

    path_of(path, sizeof(path), rel);
    for( char* c = path + strlen(g_dir) + 1; *c; c++ )
    {
        if( *c == '/' )
        {
            *c = '\0';
            mkdir(path, 0755);
            *c = '/';
        }
    }
    mkdir(path, 0755);
}

static void
put_bytes(
    const char* path,
    const char* text,
    size_t length)
{
    FILE* file = fopen(path, "wb");

    if( !file )
    {
        perror(path);
        exit(2);
    }
    fwrite(text, 1, length, file);
    fclose(file);
}

static void
put(
    const char* rel,
    const char* text)
{
    char path[1024];

    path_of(path, sizeof(path), rel);
    put_bytes(path, text, strlen(text));
}

static int
ends_with(
    const char* text,
    const char* suffix)
{
    size_t a = strlen(text);
    size_t b = strlen(suffix);

    return a >= b && strcmp(text + a - b, suffix) == 0;
}

/* ---- the game server's id rules, as its packer would write them ---------- */

struct rules_width
{
    const char* type;
    int bits;
};

struct rules
{
    /* The output whose ids are seen by something with fixed-width fields. */
    const char* client;
    /* Types whose client field is narrower than 24 bits. */
    const struct rules_width* widths;
    int width_count;
};

/* The highest client id of `type`: its field's width, unless `[ids] wide`
 * names it (or says `all`), and never into the server range. */
static uint32_t
rules_client_limit(
    const struct rules* rules,
    const struct RSCache_PackRevConfig* config,
    const char* type)
{
    for( int v = RSCache_PackRevValueNext(config, "ids", "wide", -1); v >= 0;
         v = RSCache_PackRevValueNext(config, "ids", "wide", v) )
    {
        const char* cursor = config->values[v].value;

        while( *cursor )
        {
            size_t length;

            while( *cursor == ' ' || *cursor == '\t' )
                cursor++;
            length = strcspn(cursor, " \t");
            if( length > 0 && ((length == 3 && strncmp(cursor, "all", 3) == 0) ||
                               (length == strlen(type) && strncmp(cursor, type, length) == 0)) )
                return HIGH - 1;
            cursor += length;
        }
    }
    for( int w = 0; w < rules->width_count; w++ )
    {
        if( strcmp(rules->widths[w].type, type) == 0 )
            return (1u << rules->widths[w].bits) - 1;
    }
    return HIGH - 1;
}

/* Records: "client" after the highest pin up to the field's width; "server"
 * from 0x01000000. Groups (a dat2 index is an array): both after the highest
 * pin, client-listed ones first. */
static int
rules_classes(
    void* ctx,
    const struct RSCache_PackRevConfig* config,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackRevType* type,
    struct RSCache_PackRevIdClass* out,
    int capacity)
{
    const struct rules* rules = ctx;

    (void)index;
    if( capacity < 2 )
        abort();
    out[0].label = "client";
    out[0].after_pinned = 1;
    out[0].base = 0;
    out[0].limit = type ? rules_client_limit(rules, config, type->name) : 0xFFFFFFFFu;
    out[1].label = "server";
    out[1].after_pinned = type ? 0 : 1;
    out[1].base = type ? HIGH : 0;
    out[1].limit = 0xFFFFFFFFu;
    return 2;
}

static int
rules_classify(
    void* ctx,
    const struct RSCache_PackRevConfig* config,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackRevType* type,
    const struct RSCache_PackRevGroup* group,
    const struct RSCache_PackRevRecord* record)
{
    const struct rules* rules = ctx;
    int client = RSCache_PackRevOutputNamed(config, rules->client);
    uint32_t outputs = record ? record->outputs : group->outputs;

    (void)index;
    (void)type;
    return client >= 0 && (outputs & (1u << client)) ? 0 : 1;
}

/* rscache does not judge pinned ids: the caller does. The first client-visible
 * pin past its type's limit, or NULL. */
static const struct RSCache_PackRevRecord*
rules_bad_pin(
    const struct rules* rules,
    const struct RSCache_PackRevConfig* config)
{
    int client = RSCache_PackRevOutputNamed(config, rules->client);

    for( int t = 0; t < config->type_count; t++ )
    {
        const struct RSCache_PackRevType* type = config->types[t];
        uint32_t limit = rules_client_limit(rules, config, type->name);

        for( int r = 0; r < type->record_count; r++ )
        {
            const struct RSCache_PackRevRecord* record = &type->records[r];

            if( record->pinned && (record->outputs & (1u << client)) && record->id > limit )
                return record;
        }
    }
    return NULL;
}

static const struct rules_width k_osrs_widths[] = {
    { "npc", 16 }, { "loc", 16 }, { "obj", 16 }, { "seq", 16 }, { "spotanim", 16 }, { "inv", 16 },
};
static const struct rules k_rules = { "client", k_osrs_widths, 6 };
static const struct RSCache_PackRevPolicy k_policy = { (void*)&k_rules, rules_classes,
                                                       rules_classify };

/* ---- loading ------------------------------------------------------------- */

static enum RSCache_PackRevResult
load(
    const char* rel,
    const struct RSCache_PackRevPolicy* policy,
    const char* state,
    struct RSCache_PackRevConfig* config,
    struct RSCache_PackRevError* err)
{
    struct RSCache_PackRevLoadOptions options;
    char path[1024];

    memset(&options, 0, sizeof(options));
    options.policy = policy;
    options.state = state;
    options.state_length = state ? strlen(state) : 0;
    path_of(path, sizeof(path), rel);
    return RSCache_PackRevLoad(path, &options, config, err);
}

/* Loads `rel` under the rules; wants ERROR saying `want`, and when `file` is
 * given, at that file (suffix) and line. */
static int
load_fails_at(
    const char* rel,
    const char* want,
    const char* file,
    int line)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result = load(rel, &k_policy, NULL, &config, &err);
    int ok = 1;

    RSCache_PackRevFree(&config);
    if( result != RSCACHE_PACKREV_ERROR )
    {
        printf("    %s: result %d, want an error saying '%s'\n", rel, (int)result, want);
        return 0;
    }
    if( !strstr(err.message, want) )
    {
        printf("    error '%s' does not say '%s'\n", err.message, want);
        ok = 0;
    }
    if( file && (!ends_with(err.file, file) || err.line != line) )
    {
        printf("    error at %s:%d, want %s:%d\n", err.file, err.line, file, line);
        ok = 0;
    }
    return ok;
}

static int
load_fails(
    const char* rel,
    const char* want)
{
    return load_fails_at(rel, want, NULL, 0);
}

static int
revconfig_fails(
    const char* text,
    const char* want)
{
    put("bad/pack_revconfig.ini", text);
    return load_fails("bad/pack_revconfig.ini", want);
}

static uint32_t
id_of(
    const struct RSCache_PackRevType* type,
    const char* name)
{
    const struct RSCache_PackRevRecord* record = type ? RSCache_PackRevRecordNamed(type, name) : NULL;

    if( !record )
    {
        printf("    no record %s\n", name);
        return 0xFFFFFFFFu;
    }
    return record->id;
}

static uint32_t
group_id_of(
    const struct RSCache_PackRevConfig* config,
    uint32_t index_id,
    const char* name)
{
    const struct RSCache_PackRevIndex* index = RSCache_PackRevIndexFind(config, index_id);
    const struct RSCache_PackRevGroup* group = index ? RSCache_PackRevGroupNamed(index, name) : NULL;

    if( !group )
    {
        printf("    no group %s in index %u\n", name, index_id);
        return 0xFFFFFFFFu;
    }
    return group->id;
}

static char*
state_of(const struct RSCache_PackRevConfig* config)
{
    size_t length = 0;
    char* state = RSCache_PackRevStateWrite(config, &length);
    char* copy = malloc(length + 1);

    if( !copy )
        exit(2);
    memcpy(copy, state, length);
    copy[length] = '\0';
    RSCache_PackRevStateFree(state);
    return copy;
}

/* ---- the base tree ------------------------------------------------------ */

static const char k_base[] =
    "; a test layout\n"
    "[pack]\n"
    "revision = 243\n"
    "epoch = dat2\n"
    "renames = renames.compack\n"
    "\n"
    "[sources]\n"
    "configs = configs server/scripts\n"
    "\n"
    "[dat2_pack:client]\n"
    "master_index = 255\n"
    "2 = 2_configs.pack\n"
    "7 = 7_models.pack\n"
    "\n"
    "[dat2_pack:server]\n"
    "master_index = 255\n"
    "2  = 2_configs.server.pack   ; the same types, plus the server's tables\n"
    "7  = 7_models.pack\n"
    "7  = 7_models.server.pack\n"
    "24 = 24_scripts.pack\n"
    "\n"
    "[web]\n"
    "note =\n";

static void
write_base(void)
{
    mkdirs("base/qbd");
    mkdirs("base/server");
    put("base/pack_revconfig.ini", k_base);
    put("base/2_configs.pack",
        "9  = npc  @ npc.compack qbd/npc.compack client_only.compack\n"
        "16 = varp @ varp.compack\n");
    put("base/2_configs.server.pack",
        "9  = npc  @ npc.compack qbd/npc.compack\n"
        "16 = varp @ varp.compack server/varp.compack\n");
    put("base/npc.compack", "0=hans\n1=man\n5=guard\n");
    put("base/qbd/npc.compack", "queen_black_dragon\ntormented_demon\n");
    put("base/client_only.compack", "zz_client_only\n");
    put("base/varp.compack", "0=mcannon\n1672=blah\nshared_new\n");
    put("base/server/varp.compack",
        "// ours, server only\nbankpin_code\n100=pinned_server_low\nmock_zone_clock\n");
    put("base/7_models.pack", "11 = npc/fairy\n12 = npc/other\nnpc/qbd_head\nnpc/td_head\n");
    put("base/7_models.server.pack", "npc/server_model\n");
    put("base/24_scripts.pack", "0 = scripts/all\nscripts/qbd\n");
    put("base/renames.compack", "npc old=new\n");
}

static void
test_layout(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    const struct RSCache_PackRevType* npc;
    const struct RSCache_PackRevType* varp;
    const struct RSCache_PackRevRecord* record;
    const struct RSCache_PackRevIndex* index;
    int v;
    char want[1024];

    RSCACHE_TEST_GROUP("layout: named outputs, indexes, masks");
    write_base();
    result = load("base/pack_revconfig.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result != RSCACHE_PACKREV_OK )
    {
        printf("    %s\n", err.message);
        RSCache_PackRevFree(&config);
        return;
    }
    RSCACHE_CHECK_EQ(config.revision, 243);
    RSCACHE_CHECK_EQ(config.output_count, 2);
    RSCACHE_CHECK_EQ(RSCache_PackRevOutputNamed(&config, "client"), 0);
    RSCACHE_CHECK_EQ(RSCache_PackRevOutputNamed(&config, "server"), 1);
    RSCACHE_CHECK_EQ(RSCache_PackRevOutputNamed(&config, "nope"), -1);
    RSCACHE_CHECK_STR_EQ(config.outputs[1].name, "server");
    RSCACHE_CHECK_EQ(config.outputs[1].master_index, 255);
    RSCACHE_CHECK_EQ(config.outputs[1].line, 15);
    RSCACHE_CHECK_EQ(config.index_count, 3);
    RSCACHE_CHECK_EQ(config.indexes[0].id, 2);
    RSCACHE_CHECK_EQ(config.indexes[2].id, 24);
    index = RSCache_PackRevIndexFind(&config, 24);
    RSCACHE_CHECK(index && index->outputs == 2u);
    RSCACHE_CHECK(RSCache_PackRevIndexFind(&config, 3) == NULL);
    /* Index 7 has one pack in the client section, two in the server's. */
    index = RSCache_PackRevIndexFind(&config, 7);
    RSCACHE_CHECK(index && index->pack_count == 3 && index->outputs == 3u);
    /* A comment after an index line is not part of the pack file's name. */
    index = RSCache_PackRevIndexFind(&config, 2);
    RSCACHE_CHECK(index && ends_with(index->packs[1].path, "/base/2_configs.server.pack") &&
                  index->packs[1].output == 1 && index->packs[1].line == 17);

    RSCACHE_TEST_GROUP("carried: what rscache does not own is kept, with where it came from");
    v = RSCache_PackRevValueNext(&config, "sources", "configs", -1);
    RSCACHE_CHECK(v >= 0);
    if( v >= 0 )
    {
        RSCACHE_CHECK_STR_EQ(config.values[v].value, "configs server/scripts");
        RSCACHE_CHECK_EQ(config.values[v].line, 8);
        snprintf(want, sizeof(want), "%s/base", g_dir);
        RSCACHE_CHECK_STR_EQ(config.values[v].dir, want);
        RSCACHE_CHECK(ends_with(config.values[v].revconfig, "/base/pack_revconfig.ini"));
        RSCACHE_CHECK_EQ(RSCache_PackRevValueNext(&config, "sources", "configs", v), -1);
    }
    /* [pack] keys that are not rscache's are carried under "pack". */
    v = RSCache_PackRevValueNext(&config, "pack", "renames", -1);
    RSCACHE_CHECK(v >= 0 && strcmp(config.values[v].value, "renames.compack") == 0);
    RSCACHE_CHECK_EQ(RSCache_PackRevValueNext(&config, "pack", "revision", -1), -1);
    RSCACHE_CHECK_EQ(RSCache_PackRevValueNext(&config, "pack", "epoch", -1), -1);
    /* Any section; an empty value is a value. */
    v = RSCache_PackRevValueNext(&config, "web", NULL, -1);
    RSCACHE_CHECK(v >= 0 && strcmp(config.values[v].key, "note") == 0 &&
                  config.values[v].value[0] == '\0');
    RSCACHE_CHECK_EQ(config.value_count, 3);
    /* Every file reached, once: the revconfig, 5 pack files (7_models.pack is
     * in both sections) and 5 tables. The renames file is only named. */
    RSCACHE_CHECK_EQ(config.file_count, 11);

    RSCACHE_TEST_GROUP("names: pinned as written; outputs from which packs list the table");
    npc = RSCache_PackRevTypeNamed(&config, "npc");
    varp = RSCache_PackRevTypeNamed(&config, "varp");
    RSCACHE_CHECK(npc && varp);
    if( !npc || !varp )
    {
        RSCache_PackRevFree(&config);
        return;
    }
    RSCACHE_CHECK_EQ(npc->index, 2);
    RSCACHE_CHECK_EQ(npc->group, 9);
    RSCACHE_CHECK_EQ(varp->group, 16);
    RSCACHE_CHECK_EQ(id_of(npc, "hans"), 0);
    RSCACHE_CHECK_EQ(id_of(npc, "guard"), 5);
    RSCACHE_CHECK_EQ(id_of(varp, "blah"), 1672);
    /* A table only one output lists may pin a low id. */
    RSCACHE_CHECK_EQ(id_of(varp, "pinned_server_low"), 100);
    record = RSCache_PackRevRecordNamed(varp, "bankpin_code");
    RSCACHE_CHECK(record && record->outputs == 2u && !record->pinned && record->id_class == 1);
    RSCACHE_CHECK(record && ends_with(varp->tables[record->table].path, "/base/server/varp.compack"));
    RSCACHE_CHECK(record && record->line == 2);
    record = RSCache_PackRevRecordNamed(npc, "queen_black_dragon");
    RSCACHE_CHECK(record && record->outputs == 3u && record->id_class == 0);
    record = RSCache_PackRevRecordNamed(npc, "hans");
    RSCACHE_CHECK(record && record->pinned && record->id_class == -1);
    /* A table only the first output lists: in that output only. */
    record = RSCache_PackRevRecordNamed(npc, "zz_client_only");
    RSCACHE_CHECK(record && record->outputs == 1u);
    RSCACHE_CHECK_EQ(npc->table_count, 3);
    RSCACHE_CHECK(npc->table_count == 3 && npc->tables[2].outputs == 1u &&
                  npc->tables[0].outputs == 3u);
    RSCACHE_CHECK_EQ(varp->tables[1].outputs, 2u);
    RSCACHE_CHECK(RSCache_PackRevRecordNamed(npc, "nosuch") == NULL);
    RSCACHE_CHECK_EQ(npc->class_count, 2);
    RSCACHE_CHECK(npc->class_count == 2 && strcmp(npc->class_labels[1], "server") == 0);

    RSCACHE_TEST_GROUP("ids under the rules: client after the highest pin, server from 0x01000000");
    /* Table order, then line order: qbd's two, then the one-output table. */
    RSCACHE_CHECK_EQ(id_of(npc, "queen_black_dragon"), 6);
    RSCACHE_CHECK_EQ(id_of(npc, "tormented_demon"), 7);
    RSCACHE_CHECK_EQ(id_of(npc, "zz_client_only"), 8);
    RSCACHE_CHECK_EQ(id_of(varp, "shared_new"), 1673);
    RSCACHE_CHECK_EQ(id_of(varp, "bankpin_code"), HIGH);
    RSCACHE_CHECK_EQ(id_of(varp, "mock_zone_clock"), HIGH + 1);
    RSCACHE_CHECK_STR_EQ(RSCache_PackRevRecordFind(varp, HIGH + 1)->name, "mock_zone_clock");
    RSCACHE_CHECK_STR_EQ(RSCache_PackRevRecordFind(npc, 7)->name, "tormented_demon");
    RSCACHE_CHECK(RSCache_PackRevRecordFind(npc, 4) == NULL);
    /* by_id and by_name walk the records in order. */
    RSCACHE_CHECK_EQ(npc->record_count, 6);
    for( int i = 1; i < npc->record_count; i++ )
    {
        RSCACHE_CHECK(npc->records[npc->by_id[i - 1]].id < npc->records[npc->by_id[i]].id);
        RSCACHE_CHECK(strcmp(npc->records[npc->by_name[i - 1]].name,
                             npc->records[npc->by_name[i]].name) < 0);
    }

    RSCACHE_TEST_GROUP("groups under the rules: after the highest pin, client-listed first");
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/fairy"), 11);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/qbd_head"), 13);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/td_head"), 14);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/server_model"), 15);
    RSCACHE_CHECK_EQ(group_id_of(&config, 24, "scripts/qbd"), 1);
    index = RSCache_PackRevIndexFind(&config, 7);
    if( index )
    {
        const struct RSCache_PackRevGroup* group = RSCache_PackRevGroupFind(index, 15);

        RSCACHE_CHECK(group && strcmp(group->name, "npc/server_model") == 0);
        RSCACHE_CHECK(group && group->outputs == 2u && group->id_class == 1);
        RSCACHE_CHECK(group && ends_with(group->pack, "/base/7_models.server.pack") &&
                      group->line == 1);
        group = RSCache_PackRevGroupFind(index, 11);
        RSCACHE_CHECK(group && group->outputs == 3u && group->pinned && group->type == NULL);
        RSCACHE_CHECK(RSCache_PackRevGroupFind(index, 16) == NULL);
    }
    index = RSCache_PackRevIndexFind(&config, 2);
    if( index )
    {
        const struct RSCache_PackRevGroup* group = RSCache_PackRevGroupFind(index, 9);

        RSCACHE_CHECK(group && group->type == npc);
        RSCACHE_CHECK(RSCache_PackRevGroupNamed(index, "varp") &&
                      RSCache_PackRevGroupNamed(index, "varp")->type == varp);
    }
    RSCACHE_CHECK(rules_bad_pin(&k_rules, &config) == NULL);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("no policy: one class after the highest pin, table then line order");
    result = load("base/pack_revconfig.ini", NULL, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result == RSCACHE_PACKREV_OK )
    {
        varp = RSCache_PackRevTypeNamed(&config, "varp");
        RSCACHE_CHECK_EQ(id_of(varp, "shared_new"), 1673);
        RSCACHE_CHECK_EQ(id_of(varp, "bankpin_code"), 1674);
        RSCACHE_CHECK_EQ(id_of(varp, "mock_zone_clock"), 1675);
        RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/server_model"), 15);
        RSCACHE_CHECK(varp && varp->class_count == 1 && strcmp(varp->class_labels[0], "all") == 0);
    }
    RSCache_PackRevFree(&config);
}

/* Outputs are names, not meanings: a third one, and one a table is in alone. */
static void
test_outputs(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;

    RSCACHE_TEST_GROUP("outputs: any name, any number up to the maximum");
    mkdirs("three");
    put("three/pack_revconfig.ini",
        "[pack]\nrevision = 1\n"
        "[dat2_pack:client]\nmaster_index = 255\n2 = c.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = s.pack\n"
        "[dat2_pack:tools-1.x]\nmaster_index = 254\n2 = t.pack\n5 = t5.pack\n");
    put("three/c.pack", "9 = npc @ npc.compack\n");
    put("three/s.pack", "npc @ npc.compack\nmockthing @ mockthing.compack\n");
    put("three/t.pack", "npc @ npc.compack tools.compack\n");
    put("three/t5.pack", "only_tools\n");
    put("three/npc.compack", "0=hans\nshared\n");
    put("three/tools.compack", "tool_npc\n");
    put("three/mockthing.compack", "a\nb\n");
    result = load("three/pack_revconfig.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result == RSCACHE_PACKREV_OK )
    {
        const struct RSCache_PackRevType* npc = RSCache_PackRevTypeNamed(&config, "npc");
        const struct RSCache_PackRevType* thing = RSCache_PackRevTypeNamed(&config, "mockthing");
        const struct RSCache_PackRevRecord* record;

        RSCACHE_CHECK_EQ(config.output_count, 3);
        RSCACHE_CHECK_EQ(RSCache_PackRevOutputNamed(&config, "tools-1.x"), 2);
        RSCACHE_CHECK_EQ(config.outputs[2].master_index, 254);
        RSCACHE_CHECK_EQ(RSCache_PackRevIndexFind(&config, 2)->outputs, 7u);
        RSCACHE_CHECK_EQ(RSCache_PackRevIndexFind(&config, 5)->outputs, 4u);
        record = npc ? RSCache_PackRevRecordNamed(npc, "shared") : NULL;
        RSCACHE_CHECK(record && record->outputs == 7u && record->id == 1);
        record = npc ? RSCache_PackRevRecordNamed(npc, "tool_npc") : NULL;
        RSCACHE_CHECK(record && record->outputs == 4u && record->id == HIGH);
        /* A type only the server lists: its group after the highest pin, its
         * records in the high range. */
        RSCACHE_CHECK(thing && thing->group == 10);
        RSCACHE_CHECK_EQ(id_of(thing, "a"), HIGH);
        RSCACHE_CHECK_EQ(id_of(thing, "b"), HIGH + 1);
        RSCACHE_CHECK_EQ(group_id_of(&config, 5, "only_tools"), 0);
    }
    else
        printf("    %s\n", err.message);
    RSCache_PackRevFree(&config);

    {
        char text[4096];
        size_t used = (size_t)snprintf(text, sizeof(text), "[pack]\nrevision = 1\n");

        for( int o = 0; o <= RSCACHE_PACKREV_MAX_OUTPUTS; o++ )
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "[dat2_pack:o%d]\nmaster_index = 255\n", o);
        mkdirs("bad");
        RSCACHE_CHECK(revconfig_fails(text, "more than 32 outputs"));
    }
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[dat2_pack:a b]\n", "output name"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[dat2_pack:]\n", "section name"));
}

/* cachepack's `id=name` files put a comment after a line, ` // ...`: a name
 * table may be one of them, listed unchanged. */
static void
test_trailing_comments(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    const struct RSCache_PackRevType* param;

    RSCACHE_TEST_GROUP("comments: ` //` after a line ends it; `//` inside a name does not");
    mkdirs("comments");
    put("comments/pack_revconfig.ini",
        "[pack]\nrevision = 243\nepoch = dat2\n"
        "[dat2_pack:client]\nmaster_index = 255\n"
        "2 = 2_configs.pack   // the configs\n"
        "7 = 7_models.pack\n");
    put("comments/2_configs.pack", "11 = param @ param.compack\t// the cache's\n");
    put("comments/7_models.pack", "0 = npc//head\n1 = npc/body // a body\n");
    put("comments/param.compack",
        "// cachepack's header\n"
        "388=trail_item_group  // cache: param_258\n"
        "389=plain\n"
        "unpinned_one // ours\n");
    result = load("comments/pack_revconfig.ini", NULL, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result != RSCACHE_PACKREV_OK )
    {
        printf("    %s\n", err.message);
        RSCache_PackRevFree(&config);
        return;
    }
    param = RSCache_PackRevTypeNamed(&config, "param");
    RSCACHE_CHECK(param && param->record_count == 3);
    RSCACHE_CHECK_EQ(id_of(param, "trail_item_group"), 388);
    RSCACHE_CHECK_EQ(id_of(param, "unpinned_one"), 390);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc//head"), 0);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/body"), 1);
    RSCache_PackRevFree(&config);
}

static void
test_except_field(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    const struct RSCache_PackRevType* npc;
    const struct RSCache_PackRevRecord* guard;

    RSCACHE_TEST_GROUP("except(\"<name>\"): a later table states the record instead");
    write_base();
    put("base/2_configs.pack",
        "9  = npc  @ npc.compack except(\"guard\") except(\"man\") qbd/npc.compack "
        "client_only.compack\n"
        "16 = varp @ varp.compack\n");
    put("base/2_configs.server.pack",
        "9  = npc  @ npc.compack except(\"man\") except(\"guard\") qbd/npc.compack\n"
        "16 = varp @ varp.compack server/varp.compack\n");
    put("base/qbd/npc.compack", "queen_black_dragon\ntormented_demon\n5=guard\n");
    result = load("base/pack_revconfig.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result != RSCACHE_PACKREV_OK )
    {
        printf("    %s\n", err.message);
        RSCache_PackRevFree(&config);
        return;
    }
    npc = RSCache_PackRevTypeNamed(&config, "npc");
    guard = npc ? RSCache_PackRevRecordNamed(npc, "guard") : NULL;
    RSCACHE_CHECK(guard != NULL);
    if( guard )
    {
        RSCACHE_CHECK_EQ(guard->id, 5);
        RSCACHE_CHECK(ends_with(npc->tables[guard->table].path, "/base/qbd/npc.compack"));
    }
    /* Taken out and stated nowhere else: gone from the type. */
    RSCACHE_CHECK(npc && RSCache_PackRevRecordNamed(npc, "man") == NULL);
    RSCACHE_CHECK_EQ(id_of(npc, "hans"), 0);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("except(): errors");
    /* Without it, the second table's line is the error, and it says how. */
    write_base();
    put("base/qbd/npc.compack", "queen_black_dragon\n5=guard\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "except(\"guard\") after",
                                "/base/qbd/npc.compack", 2));

    write_base();
    put("base/2_configs.pack", "9  = npc  @ npc.compack except(\"nobody\") qbd/npc.compack\n"
                               "16 = varp @ varp.compack\n");
    put("base/2_configs.server.pack", "9  = npc  @ npc.compack except(\"nobody\")\n"
                                      "16 = varp @ varp.compack\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "holds no record of that name",
                                "/base/2_configs.pack", 1));

    write_base();
    put("base/2_configs.pack", "9  = npc  @ except(\"man\") npc.compack\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "follows no table",
                                "/base/2_configs.pack", 1));

    write_base();
    put("base/2_configs.pack", "9  = npc  @ npc.compack except(man)\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "want except(\"<name>\")"));

    write_base();
    put("base/2_configs.pack", "9  = npc  @ npc.compack except(\"man\") except(\"man\")\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "named twice"));

    /* One table, one set: the client and the server cannot disagree. */
    write_base();
    put("base/2_configs.pack", "9  = npc  @ npc.compack except(\"man\") qbd/npc.compack\n"
                               "16 = varp @ varp.compack\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "different except() names",
                                "/base/2_configs.server.pack", 1));
}

static void
test_namespace_errors(void)
{
    RSCACHE_TEST_GROUP("errors: one namespace, nothing overrides anything");
    write_base();
    put("base/qbd/npc.compack", "queen_black_dragon\nman\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "one namespace", "/base/qbd/npc.compack",
                                2));

    write_base();
    put("base/npc.compack", "0=hans\n1=man\n1=other_man\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "id 1 of type npc is pinned twice",
                                "/base/npc.compack", 3));

    /* Pinned twice across tables different outputs list. */
    write_base();
    put("base/server/varp.compack", "1672=server_blah\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "pinned twice", "/base/server/varp.compack",
                                1));

    write_base();
    put("base/npc.compack", "0=hans man\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "is not a name"));

    write_base();
    put("base/npc.compack", "x=hans\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "want `<id>=<name>` or `<name>`",
                                "/base/npc.compack", 1));

    RSCACHE_TEST_GROUP("errors: pack files");
    write_base();
    put("base/7_models.pack", "11 = npc/fairy\n11 = npc/other\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "id 11 of index 7 is pinned twice",
                                "/base/7_models.pack", 2));

    write_base();
    put("base/7_models.pack", "11 = npc/fairy\n12 = npc/fairy\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "already in client's index 7",
                                "/base/7_models.pack", 2));

    /* One group, two pack files, two pins. */
    write_base();
    put("base/pin_conflict.ini",
        "[pack]\nrevision = 243\n[dat2_pack:client]\nmaster_index = 255\n7 = 7_models.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n7 = 7_models.server.pack\n");
    put("base/7_models.server.pack", "13 = npc/fairy\n");
    RSCACHE_CHECK(load_fails("base/pin_conflict.ini", "pinned at 13 here and at 11"));
    /* A pin in one output and none in the other: one group, both outputs. */
    put("base/7_models.server.pack", "npc/fairy\n");
    {
        struct RSCache_PackRevConfig config;
        struct RSCache_PackRevError err;
        enum RSCache_PackRevResult result =
            load("base/pin_conflict.ini", &k_policy, NULL, &config, &err);

        RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
        if( result == RSCACHE_PACKREV_OK )
        {
            const struct RSCache_PackRevGroup* group =
                RSCache_PackRevGroupFind(RSCache_PackRevIndexFind(&config, 7), 11);

            RSCACHE_CHECK(group && group->outputs == 3u && group->pinned);
        }
        RSCache_PackRevFree(&config);
    }

    write_base();
    put("base/2_configs.server.pack", "9 = npc @ npc.compack\n16 = varp\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "varp has no tables here but tables"));

    write_base();
    put("base/2_configs.pack", "9 = npc @ npc.compack npc.compack\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "listed twice for type npc in client"));

    write_base();
    put("base/2_configs.pack", "9 = npc @ npc.compack\n16 = varp @ ./npc.compack\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "a table belongs to one type"));

    write_base();
    put("base/2_configs.pack", "9 = npc @\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "`@` names no table"));

    write_base();
    put("base/2_configs.pack", "9 = npc @ missing.compack\n");
    RSCACHE_CHECK(load_fails_at("base/pack_revconfig.ini", "missing.compack", "/base/2_configs.pack",
                                1));

    write_base();
    put("base/2_configs.pack", "nine = npc @ npc.compack\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "want `<group> = <name>` or `<name>`"));

    /* A type name and a group name share the index's namespace. */
    write_base();
    put("base/7_models.server.pack", "npc/server_model\nnpc @ ../base/npc.compack\n");
    RSCACHE_CHECK(load_fails("base/pack_revconfig.ini", "type npc is already a group of index 2"));
    write_base();
}

static void
test_revconfig_errors(void)
{
    RSCACHE_TEST_GROUP("errors: what a revconfig may not say");
    mkdirs("bad");
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\nepoch = dat1\n", "dat2 caches only"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n", "no [dat2_pack:<output>] section"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nepoch = dat2\n[dat2_pack:a]\nmaster_index = 255\n",
                                  "states no revision"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = x\n", "revision is a number"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[dat2_pack:a]\n",
                                  "[dat2_pack:a] states no master_index"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 256\n",
                                  "master_index is 0..255"));
    RSCACHE_CHECK(revconfig_fails(
        "[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\n255 = a.pack\n",
        "index 255 is a's master index"));
    put("bad/a.pack", "");
    RSCACHE_CHECK(revconfig_fails(
        "[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\n2 = a.pack\n2 = ./a.pack\n",
        "is already index 2's pack in a"));
    RSCACHE_CHECK(revconfig_fails(
        "[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\nmodels = a.pack\n",
        "an index line"));
    RSCACHE_CHECK(revconfig_fails(
        "[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\n2 =\n", "want `key = value`"));
    RSCACHE_CHECK(revconfig_fails(
        "[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\n[dat2_pack:a]\n",
        "twice in one file"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\n"
                                  "2 = absent.pack\n",
                                  "cannot read"));
    RSCACHE_CHECK(revconfig_fails("revision = 1\n", "a key before any section"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[a b]\n", "section name"));
    RSCACHE_CHECK(revconfig_fails("[pack\nrevision = 1\n", "unterminated section header"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\n[web]\nno equals sign\n",
                                  "want `key = value`"));
    RSCACHE_CHECK(revconfig_fails("[pack]\nrevision = 1\ninclude =\n", "include names no file"));
    /* The line of a revconfig error is the line at fault. */
    put("bad/pack_revconfig.ini", "[pack]\nrevision = 1\n[dat2_pack:a]\nmaster_index = 255\n"
                                  "2 = absent.pack\n");
    RSCACHE_CHECK(load_fails_at("bad/pack_revconfig.ini", "absent.pack", "/bad/pack_revconfig.ini",
                                5));
}

static void
test_includes(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;

    RSCACHE_TEST_GROUP("include: a world adds tables and carried lines to its base");
    write_base();
    mkdirs("world");
    put("world/pack_revconfig_world.ini",
        "[pack]\n"
        "revision = 243\n"
        "include = ../base/pack_revconfig.ini\n"
        "[sources]\n"
        "configs = world_configs\n"
        "configs = world_configs\n"
        "[ids]\n"
        "wide = varp\n"
        "[dat2_pack:client]\n"
        "2 = 2_configs.world.pack\n"
        "[dat2_pack:server]\n"
        "2 = 2_configs.world.pack\n"
        "2 = 2_configs.world.server.pack\n");
    put("world/2_configs.world.pack", "9 = npc @ npc.compack\n");
    put("world/2_configs.world.server.pack", "npc @ npc.server.compack\n");
    put("world/npc.compack", "world_pet\n");
    put("world/npc.server.compack", "world_boss\n");
    result = load("world/pack_revconfig_world.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result == RSCACHE_PACKREV_OK )
    {
        const struct RSCache_PackRevType* npc = RSCache_PackRevTypeNamed(&config, "npc");
        const struct RSCache_PackRevIndex* index = RSCache_PackRevIndexFind(&config, 2);
        int v;

        /* The base's tables come first in table order: its ids do not move. */
        RSCACHE_CHECK_EQ(id_of(npc, "queen_black_dragon"), 6);
        RSCACHE_CHECK_EQ(id_of(npc, "zz_client_only"), 8);
        RSCACHE_CHECK_EQ(id_of(npc, "world_pet"), 9);
        RSCACHE_CHECK_EQ(id_of(npc, "world_boss"), HIGH);
        RSCACHE_CHECK(npc && npc->table_count == 5);
        /* The index line appended its pack files to the base's. */
        RSCACHE_CHECK(index && index->pack_count == 5);
        RSCACHE_CHECK_EQ(config.outputs[0].master_index, 255);
        /* Carried lines: the base's first, every duplicate kept, in order. */
        v = RSCache_PackRevValueNext(&config, "sources", "configs", -1);
        RSCACHE_CHECK(v >= 0 && ends_with(config.values[v].dir, "/base"));
        v = RSCache_PackRevValueNext(&config, "sources", "configs", v);
        RSCACHE_CHECK(v >= 0 && ends_with(config.values[v].dir, "/world") &&
                      strcmp(config.values[v].value, "world_configs") == 0 &&
                      config.values[v].line == 5);
        v = RSCache_PackRevValueNext(&config, "sources", "configs", v);
        RSCACHE_CHECK(v >= 0 && config.values[v].line == 6);
        RSCACHE_CHECK_EQ(RSCache_PackRevValueNext(&config, "sources", "configs", v), -1);
        v = RSCache_PackRevValueNext(&config, "ids", "wide", -1);
        RSCACHE_CHECK(v >= 0 && strcmp(config.values[v].value, "varp") == 0);
        /* Every file reached is in the hash's list, once: 2 revconfigs, the
         * base's 5 pack files and 5 tables, the world's 2 pack files and 2
         * tables. */
        RSCACHE_CHECK_EQ(config.file_count, 2 + 5 + 5 + 2 + 2);
    }
    else
        printf("    %s\n", err.message);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("include: a duplicate name across an include is still an error");
    put("world/npc.server.compack", "hans\n");
    RSCACHE_CHECK(load_fails_at("world/pack_revconfig_world.ini", "one namespace",
                                "/world/npc.server.compack", 1));
    put("world/npc.server.compack", "world_boss\n");
    put("world/npc.compack", "0=world_pet\n");
    RSCACHE_CHECK(load_fails("world/pack_revconfig_world.ini", "pinned twice"));
    put("world/npc.compack", "world_pet\n");
    /* Including can only add: a second listing of a base pack file is an
     * error, not a replacement. */
    put("world/again.ini", "[pack]\nrevision = 243\ninclude = ../base/pack_revconfig.ini\n"
                          "[dat2_pack:client]\n2 = ../base/2_configs.pack\n");
    RSCACHE_CHECK(load_fails("world/again.ini", "is already index 2's pack in client"));

    RSCACHE_TEST_GROUP("include: cycles, diamonds, a revision that disagrees");
    mkdirs("cycle");
    put("cycle/a.ini", "[pack]\nrevision = 243\ninclude = b.ini\n");
    put("cycle/b.ini", "[pack]\nrevision = 243\ninclude = sub/../a.ini\n");
    RSCACHE_CHECK(load_fails_at("cycle/a.ini", "include cycle", "/cycle/b.ini", 3));
    put("cycle/self.ini", "[pack]\nrevision = 243\ninclude = ./self.ini\n");
    RSCACHE_CHECK(load_fails("cycle/self.ini", "include cycle"));
    put("cycle/missing.ini", "[pack]\nrevision = 243\ninclude = nowhere.ini\n");
    RSCACHE_CHECK(load_fails_at("cycle/missing.ini", "cannot read include", "/cycle/missing.ini", 3));

    mkdirs("diamond");
    put("diamond/top.ini", "[pack]\nrevision = 243\ninclude = left.ini\ninclude = right.ini\n");
    put("diamond/left.ini", "[pack]\nrevision = 243\ninclude = ../base/pack_revconfig.ini\n");
    put("diamond/right.ini", "[pack]\nrevision = 243\ninclude = ../base/pack_revconfig.ini\n");
    result = load("diamond/top.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result == RSCACHE_PACKREV_OK )
    {
        RSCACHE_CHECK_EQ(id_of(RSCache_PackRevTypeNamed(&config, "npc"), "tormented_demon"), 7);
        /* The base once: its carried lines are not doubled. */
        RSCACHE_CHECK_EQ(config.value_count, 3);
    }
    else
        printf("    %s\n", err.message);
    RSCache_PackRevFree(&config);

    put("diamond/other_rev.ini", "[pack]\nrevision = 239\ninclude = ../base/pack_revconfig.ini\n");
    RSCACHE_CHECK(load_fails("diamond/other_rev.ini", "one build is one revision"));
    put("diamond/other_master.ini",
        "[pack]\nrevision = 243\ninclude = ../base/pack_revconfig.ini\n"
        "[dat2_pack:client]\nmaster_index = 254\n");
    RSCACHE_CHECK(load_fails("diamond/other_master.ini", "master_index 254"));
}

static void
test_policy_limits(void)
{
    static const struct rules_width narrow[] = { { "npc", 3 } };
    static const struct rules narrow_rules = { "client", narrow, 1 };
    static const struct RSCache_PackRevPolicy narrow_policy = { (void*)&narrow_rules, rules_classes,
                                                                rules_classify };
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;

    RSCACHE_TEST_GROUP("classes: a full class is an error naming the type, class and count");
    write_base();
    /* npc's client ids reach 8; a 3-bit field holds 0..7. varp's server ids
     * are far past and do not count. */
    result = load("base/pack_revconfig.ini", &narrow_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCACHE_CHECK(strstr(err.message, "type npc is full in class client: 3 names need ids in 0..7, "
                                      "and 'zz_client_only' has none left") != NULL);
    RSCACHE_CHECK(ends_with(err.file, "/base/client_only.compack") && err.line == 1);
    RSCache_PackRevFree(&config);

    /* One fewer client record fits. */
    put("base/client_only.compack", "");
    result = load("base/pack_revconfig.ini", &narrow_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("classes: a caller reads [ids] wide and lifts its own limit");
    write_base();
    put("base/wide.ini",
        "[pack]\nrevision = 243\ninclude = pack_revconfig.ini\n[ids]\nwide = loc npc\n");
    result = load("base/wide.ini", &narrow_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result == RSCACHE_PACKREV_OK )
        RSCACHE_CHECK_EQ(id_of(RSCache_PackRevTypeNamed(&config, "npc"), "zz_client_only"), 8);
    RSCache_PackRevFree(&config);
    put("base/wide.ini",
        "[pack]\nrevision = 243\ninclude = pack_revconfig.ini\n[ids]\nwide = loc\nwide = all\n");
    result = load("base/wide.ini", &narrow_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("classes: wide or not, the client range ends at 0x01000000");
    put("base/varp.compack", "16777215=last_client\nover_the_top\n");
    RSCACHE_CHECK(load_fails("base/wide.ini", "type varp is full in class client"));

    RSCACHE_TEST_GROUP("classes: pinned ids are the caller's to judge");
    write_base();
    put("base/npc.compack", "0=hans\n70000=big\n");
    result = load("base/pack_revconfig.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result == RSCACHE_PACKREV_OK )
    {
        const struct RSCache_PackRevRecord* bad = rules_bad_pin(&k_rules, &config);

        RSCACHE_CHECK(bad && strcmp(bad->name, "big") == 0);
        /* A pin past the client class's range does not move its floor. */
        RSCACHE_CHECK_EQ(id_of(RSCache_PackRevTypeNamed(&config, "npc"), "queen_black_dragon"), 1);
    }
    RSCache_PackRevFree(&config);
    write_base();
}

static void
test_build_state(void)
{
    static const struct rules_width narrow[] = { { "npc", 3 } };
    static const struct rules narrow_rules = { "client", narrow, 1 };
    static const struct RSCache_PackRevPolicy narrow_policy = { (void*)&narrow_rules, rules_classes,
                                                                rules_classify };
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    const struct RSCache_PackRevType* npc;
    const struct RSCache_PackRevType* varp;
    uint64_t clean_hash;
    char* state1;
    char* state2;
    char* state3;

    RSCACHE_TEST_GROUP("state: unpinned names only, with their class");
    write_base();
    result = load("base/pack_revconfig.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    clean_hash = config.hash;
    state1 = state_of(&config);
    RSCache_PackRevFree(&config);
    RSCACHE_CHECK(strstr(state1, "[type npc]\nqueen_black_dragon=6 client\ntormented_demon=7 client\n"
                                 "zz_client_only=8 client\n") != NULL);
    RSCACHE_CHECK(strstr(state1, "[type varp]\nshared_new=1673 client\nbankpin_code=16777216 server\n"
                                 "mock_zone_clock=16777217 server\n") != NULL);
    RSCACHE_CHECK(strstr(state1, "[index 7]\nnpc/qbd_head=13 client\nnpc/td_head=14 client\n"
                                 "npc/server_model=15 server\n") != NULL);
    RSCACHE_CHECK(strstr(state1, "[index 2]") == NULL);
    RSCACHE_CHECK(strstr(state1, "hans") == NULL);
    RSCACHE_CHECK(strstr(state1, "npc/fairy") == NULL);

    RSCACHE_TEST_GROUP("state: ids stay across builds; a retired id is never reissued");
    /* A new client name ahead of the others, one removed; a new server name
     * ahead of the others; a model removed and one added. On a clean build
     * every id after them would move. */
    put("base/qbd/npc.compack", "new_first\nqueen_black_dragon\n");
    put("base/server/varp.compack", "aaa_new\nbankpin_code\n100=pinned_server_low\nmock_zone_clock\n");
    put("base/7_models.pack", "11 = npc/fairy\n12 = npc/other\nnpc/new_head\nnpc/td_head\n");
    result = load("base/pack_revconfig.ini", &k_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result != RSCACHE_PACKREV_OK )
        printf("    %s\n", err.message);
    npc = RSCache_PackRevTypeNamed(&config, "npc");
    varp = RSCache_PackRevTypeNamed(&config, "varp");
    RSCACHE_CHECK_EQ(id_of(npc, "queen_black_dragon"), 6);
    RSCACHE_CHECK_EQ(id_of(npc, "zz_client_only"), 8);
    RSCACHE_CHECK_EQ(id_of(npc, "new_first"), 9);
    RSCACHE_CHECK(RSCache_PackRevRecordFind(npc, 7) == NULL);
    RSCACHE_CHECK(npc && npc->retired_count == 1 && strcmp(npc->retired[0].name, "tormented_demon") == 0 &&
                  npc->retired[0].id == 7 && strcmp(npc->retired[0].id_class, "client") == 0);
    RSCACHE_CHECK_EQ(id_of(varp, "bankpin_code"), HIGH);
    RSCACHE_CHECK_EQ(id_of(varp, "mock_zone_clock"), HIGH + 1);
    RSCACHE_CHECK_EQ(id_of(varp, "aaa_new"), HIGH + 2);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/td_head"), 14);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/server_model"), 15);
    RSCACHE_CHECK_EQ(group_id_of(&config, 7, "npc/new_head"), 16);
    state2 = state_of(&config);
    RSCache_PackRevFree(&config);
    RSCACHE_CHECK(strstr(state2, "tormented_demon=7 client\n") != NULL);
    RSCACHE_CHECK(strstr(state2, "npc/qbd_head=13 client\n") != NULL);

    /* A third build: the retired id stays spent for a new name, and the name
     * that held it gets it back when it returns. */
    put("base/qbd/npc.compack", "new_first\nqueen_black_dragon\nanother\n");
    result = load("base/pack_revconfig.ini", &k_policy, state2, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    RSCACHE_CHECK_EQ(id_of(RSCache_PackRevTypeNamed(&config, "npc"), "another"), 10);
    state3 = state_of(&config);
    RSCache_PackRevFree(&config);
    put("base/qbd/npc.compack", "new_first\nqueen_black_dragon\nanother\ntormented_demon\n");
    result = load("base/pack_revconfig.ini", &k_policy, state3, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    RSCACHE_CHECK_EQ(id_of(RSCache_PackRevTypeNamed(&config, "npc"), "tormented_demon"), 7);
    RSCache_PackRevFree(&config);
    /* The state is not content: it does not enter the hash. */
    write_base();
    result = load("base/pack_revconfig.ini", &k_policy, state3, &config, &err);
    RSCACHE_CHECK(config.hash == clean_hash);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("state: a namespace the content lost keeps its ids");
    {
        char* with_orphan = malloc(strlen(state1) + 80);
        char* written;

        if( !with_orphan )
            exit(2);
        sprintf(with_orphan, "%s[type gone]\nold_thing=40 client\n[index 30]\nold_group=3 server\n",
                state1);
        result = load("base/pack_revconfig.ini", &k_policy, with_orphan, &config, &err);
        RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
        written = state_of(&config);
        RSCACHE_CHECK(strstr(written, "[type gone]\nold_thing=40 client\n") != NULL);
        RSCACHE_CHECK(strstr(written, "[index 30]\nold_group=3 server\n") != NULL);
        free(written);
        free(with_orphan);
        RSCache_PackRevFree(&config);
    }

    RSCACHE_TEST_GROUP("state: when it cannot be honoured, the build says restart");
    write_base();
    /* A name moved from a table the client lists to one only the server does. */
    put("base/qbd/npc.compack", "tormented_demon\n");
    put("base/2_configs.server.pack",
        "9  = npc  @ npc.compack qbd/npc.compack server/npc.compack\n"
        "16 = varp @ varp.compack server/varp.compack\n");
    put("base/server/npc.compack", "queen_black_dragon\n");
    result = load("base/pack_revconfig.ini", &k_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_RESTART);
    RSCACHE_CHECK(strstr(err.message, "restart needed") != NULL);
    RSCACHE_CHECK(strstr(err.message, "type npc 'queen_black_dragon' moved from class client to "
                                      "class server") != NULL);
    RSCACHE_CHECK(ends_with(err.file, "/base/server/npc.compack") && err.line == 1);
    RSCache_PackRevFree(&config);
    /* A clean build of the same content is fine. */
    result = load("base/pack_revconfig.ini", &k_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    RSCACHE_CHECK_EQ(id_of(RSCache_PackRevTypeNamed(&config, "npc"), "queen_black_dragon"), HIGH);
    RSCache_PackRevFree(&config);

    /* A stored id now pinned to another name (a new revision grew into it). */
    write_base();
    put("base/npc.compack", "0=hans\n1=man\n5=guard\n6=jagex_new\n");
    result = load("base/pack_revconfig.ini", &k_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_RESTART);
    RSCACHE_CHECK(strstr(err.message, "'jagex_new' is now pinned there") != NULL);
    /* Only id 6 was taken, so only one name is reported. */
    RSCACHE_CHECK(strstr(err.message, "more") == NULL);
    RSCache_PackRevFree(&config);

    /* A name now pinned at another id. */
    write_base();
    put("base/qbd/npc.compack", "50=queen_black_dragon\n70=tormented_demon\n");
    result = load("base/pack_revconfig.ini", &k_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_RESTART);
    RSCACHE_CHECK(strstr(err.message, "was given id 6 by an earlier build and is now pinned at 50") !=
                  NULL);
    RSCACHE_CHECK(strstr(err.message, "(and 1 more)") != NULL);
    RSCache_PackRevFree(&config);

    /* A group's stored id now pinned to another group. */
    write_base();
    put("base/7_models.pack", "11 = npc/fairy\n12 = npc/other\n13 = npc/jagex\nnpc/qbd_head\n"
                              "npc/td_head\n");
    result = load("base/pack_revconfig.ini", &k_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_RESTART);
    RSCACHE_CHECK(strstr(err.message, "index 7 'npc/qbd_head' had id 13 from an earlier build; "
                                      "'npc/jagex' is now pinned there") != NULL);
    RSCache_PackRevFree(&config);

    /* A class that narrowed under a stored id (a type stopped being wide). */
    write_base();
    /* A retired id past the narrowed range is only remembered. */
    put("base/client_only.compack", "");
    result = load("base/pack_revconfig.ini", &narrow_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    npc = RSCache_PackRevTypeNamed(&config, "npc");
    RSCACHE_CHECK(npc && npc->retired_count == 1 && npc->retired[0].id == 8);
    RSCache_PackRevFree(&config);
    /* A wide build issues past a pin at the narrow field's top; the pin goes,
     * the type is narrow again, and the content would fit a clean build. */
    put("base/client_only.compack", "zz_client_only\n");
    put("base/npc.compack", "0=hans\n7=seven\n");
    put("base/qbd/npc.compack", "");
    put("base/narrow.ini", "[pack]\nrevision = 243\ninclude = pack_revconfig.ini\n[ids]\nwide = npc\n");
    result = load("base/narrow.ini", &narrow_policy, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    {
        char* wide_state = state_of(&config);

        RSCACHE_CHECK(strstr(wide_state, "zz_client_only=8 client\n") != NULL);
        RSCache_PackRevFree(&config);
        put("base/npc.compack", "0=hans\n");
        result = load("base/pack_revconfig.ini", &narrow_policy, NULL, &config, &err);
        RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
        RSCache_PackRevFree(&config);
        result = load("base/pack_revconfig.ini", &narrow_policy, wide_state, &config, &err);
        RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_RESTART);
        RSCACHE_CHECK(strstr(err.message, "type npc 'zz_client_only' had id 8 from an earlier "
                                          "build, outside class client now (0..7)") != NULL);
        RSCache_PackRevFree(&config);
        free(wide_state);
    }

    /* A label the policy no longer has. */
    write_base();
    result = load("base/pack_revconfig.ini", &k_policy, "[type npc]\nqueen_black_dragon=6 bogus\n",
                  &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_RESTART);
    RSCACHE_CHECK(strstr(err.message, "moved from class bogus to class client") != NULL);
    RSCache_PackRevFree(&config);

    /* A content error outranks a restart. */
    put("base/npc.compack", "0=hans\n0=man\n");
    put("base/qbd/npc.compack", "50=queen_black_dragon\n");
    result = load("base/pack_revconfig.ini", &k_policy, state1, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCache_PackRevFree(&config);

    RSCACHE_TEST_GROUP("state: a malformed state is an error naming its line");
    write_base();
    result = load("base/pack_revconfig.ini", &k_policy, "[type npc]\nqueen_black_dragon\n", &config,
                  &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCACHE_CHECK_STR_EQ(err.file, "build state");
    RSCACHE_CHECK_EQ(err.line, 2);
    RSCache_PackRevFree(&config);
    result = load("base/pack_revconfig.ini", &k_policy, "[type npc]\nqueen_black_dragon=6\n", &config,
                  &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCache_PackRevFree(&config);
    result = load("base/pack_revconfig.ini", &k_policy, "[type npc]\na=6 client\nb=6 client\n", &config,
                  &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCACHE_CHECK(strstr(err.message, "repeats") != NULL);
    RSCache_PackRevFree(&config);
    result = load("base/pack_revconfig.ini", &k_policy, "a=6 client\n", &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCache_PackRevFree(&config);
    result = load("base/pack_revconfig.ini", &k_policy, "[group 7]\n", &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCache_PackRevFree(&config);
    result = load("base/pack_revconfig.ini", &k_policy, "[type npc]\n[type npc]\n", &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_ERROR);
    RSCache_PackRevFree(&config);

    free(state1);
    free(state2);
    free(state3);
}

static void
test_hash_and_stamp(void)
{
    struct RSCache_PackRevConfig a;
    struct RSCache_PackRevConfig b;
    struct RSCache_PackRevError err;
    struct RSCache_PackStamp stamp;
    struct RSCache_PackStamp back;
    struct RSCache_PackStamp other;
    static const uint8_t tag[] = { 'w', 'i', 'd', 'e', 0, 'n', 'p', 'c', 0xff };
    char text[1024];
    int n;

    RSCACHE_TEST_GROUP("hash: follows every revconfig, pack file and table reached");
    write_base();
    load("base/pack_revconfig.ini", &k_policy, NULL, &a, &err);
    load("base/pack_revconfig.ini", &k_policy, NULL, &b, &err);
    RSCACHE_CHECK(a.hash == b.hash);
    RSCache_PackRevFree(&b);
    /* The policy is not content either. */
    load("base/pack_revconfig.ini", NULL, NULL, &b, &err);
    RSCACHE_CHECK(a.hash == b.hash);
    RSCache_PackRevFree(&b);
    put("base/client_only.compack", "zz_client_only\nzz_two\n");
    load("base/pack_revconfig.ini", &k_policy, NULL, &b, &err);
    RSCACHE_CHECK(a.hash != b.hash);
    RSCache_PackRevFree(&b);
    write_base();
    put("base/24_scripts.pack", "0 = scripts/all\nscripts/qbd\nscripts/more\n");
    load("base/pack_revconfig.ini", &k_policy, NULL, &b, &err);
    RSCACHE_CHECK(a.hash != b.hash);
    RSCache_PackRevFree(&b);
    write_base();
    /* A file a carried line only names is not read: it does not enter. */
    put("base/renames.compack", "npc a=b\n");
    load("base/pack_revconfig.ini", &k_policy, NULL, &b, &err);
    RSCACHE_CHECK(a.hash == b.hash);
    RSCache_PackRevFree(&b);
    /* An included file is part of it too. */
    put("base/wide.ini", "[pack]\nrevision = 243\ninclude = pack_revconfig.ini\n");
    load("base/wide.ini", &k_policy, NULL, &b, &err);
    RSCACHE_CHECK(a.hash != b.hash);
    RSCache_PackRevFree(&b);

    RSCACHE_TEST_GROUP("stamp: layout hash, master crc and a caller's tag; text and match");
    RSCache_PackStampInit(&stamp, "pack_revconfig_test", a.hash, 0xdeadbeefu, tag, sizeof(tag));
    RSCACHE_CHECK(stamp.layout_hash == a.hash);
    RSCACHE_CHECK_EQ(stamp.tag_length, sizeof(tag));
    n = RSCache_PackStampWrite(&stamp, text, sizeof(text));
    RSCACHE_CHECK(n > 0 && (size_t)n < sizeof(text));
    RSCACHE_CHECK(strstr(text, "master_crc = deadbeef\ntag = 77696465006e7063ff\n") != NULL);
    RSCACHE_CHECK(RSCache_PackStampParse(text, (size_t)n, &back) == RSCACHE_PACKSTAMP_OK);
    RSCACHE_CHECK(RSCache_PackStampMatch(&stamp, &back));
    RSCACHE_CHECK(strcmp(back.name, "pack_revconfig_test") == 0);
    /* A stamp written before the name field existed is old, not malformed. */
    RSCACHE_CHECK(RSCache_PackStampParse(strstr(text, "layout_hash"),
                                         strlen(strstr(text, "layout_hash")),
                                         &other) == RSCACHE_PACKSTAMP_OLD);
    RSCACHE_CHECK(back.layout_hash == a.hash && back.master_crc == 0xdeadbeefu);
    RSCACHE_CHECK(back.tag_length == sizeof(tag) && memcmp(back.tag, tag, sizeof(tag)) == 0);
    other = stamp;
    other.master_crc ^= 1;
    RSCACHE_CHECK(!RSCache_PackStampMatch(&stamp, &other));
    other = stamp;
    other.layout_hash ^= 1;
    RSCACHE_CHECK(!RSCache_PackStampMatch(&stamp, &other));
    /* Same hash and crc, a different tag: not the same build. */
    RSCache_PackStampInit(&other, "pack_revconfig_test", a.hash, 0xdeadbeefu, tag, sizeof(tag) - 1);
    RSCACHE_CHECK(!RSCache_PackStampMatch(&stamp, &other));
    RSCache_PackStampInit(&other, "pack_revconfig_test", a.hash, 0xdeadbeefu, "widf\0npc\xff", sizeof(tag));
    RSCACHE_CHECK(!RSCache_PackStampMatch(&stamp, &other));
    /* Same build, another pack revconfig's name: not the same stamp. */
    RSCache_PackStampInit(&other, "pack_revconfig_other", a.hash, 0xdeadbeefu, tag, sizeof(tag));
    RSCACHE_CHECK(!RSCache_PackStampMatch(&stamp, &other));
    RSCache_PackRevFree(&a);

    /* No tag is a tag too. */
    RSCache_PackStampInit(&other, "pack_revconfig_test", 1, 2, NULL, 0);
    n = RSCache_PackStampWrite(&other, text, sizeof(text));
    RSCACHE_CHECK(strstr(text, "layout_hash = 0000000000000001\nmaster_crc = 00000002\ntag =\n") !=
                  NULL);
    RSCACHE_CHECK(RSCache_PackStampParse(text, (size_t)n, &back) == RSCACHE_PACKSTAMP_OK);
    RSCACHE_CHECK(RSCache_PackStampMatch(&other, &back));
    {
        static const char hand[] =
            "layout_hash = 0123456789ABCDEF\nmaster_crc = 00000001\ntag = 00Ff\n";

        RSCACHE_CHECK(RSCache_PackStampParse(hand, strlen(hand), &back));
        RSCACHE_CHECK(back.layout_hash == 0x0123456789abcdefull);
        RSCACHE_CHECK(back.tag_length == 2 && back.tag[0] == 0 && back.tag[1] == 0xff);
    }
    {
        static const char no_tag[] = "layout_hash = 0123456789abcdef\nmaster_crc = 00000001\n";
        static const char no_crc[] = "layout_hash = 0123456789abcdef\ntag =\n";
        static const char twice[] = "layout_hash = 0123456789abcdef\nmaster_crc = 00000001\n"
                                    "tag =\ntag = 00\n";
        static const char bad_hex[] = "layout_hash = xyz\nmaster_crc = 00000001\ntag =\n";
        static const char short_crc[] = "layout_hash = 0123456789abcdef\nmaster_crc = 1\ntag =\n";
        static const char odd_tag[] = "layout_hash = 0123456789abcdef\nmaster_crc = 00000001\n"
                                      "tag = 012\n";
        static const char unknown[] = "layout_hash = 0123456789abcdef\nmaster_crc = "
                                      "00000001\ntag =\ncolour = red\n";
        char long_tag[1200];
        size_t used = (size_t)snprintf(long_tag, sizeof(long_tag),
                                       "layout_hash = 0123456789abcdef\nmaster_crc = 00000001\ntag = ");

        for( int i = 0; i <= RSCACHE_PACKSTAMP_TAG_MAX; i++ )
            used += (size_t)snprintf(long_tag + used, sizeof(long_tag) - used, "ab");
        RSCACHE_CHECK(!RSCache_PackStampParse(no_tag, strlen(no_tag), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(no_crc, strlen(no_crc), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(twice, strlen(twice), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(bad_hex, strlen(bad_hex), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(short_crc, strlen(short_crc), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(odd_tag, strlen(odd_tag), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(unknown, strlen(unknown), &back));
        RSCACHE_CHECK(!RSCache_PackStampParse(long_tag, used, &back));
    }
}

/* ---- the master index --------------------------------------------------- */

/* A reference table container: format 7, `version`, no archives. */
static uint8_t*
reference_container(
    int version,
    int compression,
    uint32_t* out_size)
{
    struct RSCache_ReferenceTable table;
    uint8_t raw[64];
    uint32_t raw_size;
    uint32_t bound;
    uint8_t* container;

    memset(&table, 0, sizeof(table));
    table.format = 7;
    table.version = version;
    raw_size = RSCache_ReferenceTableEncode(&table, raw, sizeof(raw));
    bound = RSCache_ArchiveEncodeBound(raw_size, compression);
    container = malloc(bound);
    if( !container || raw_size == 0 )
        exit(2);
    *out_size = RSCache_ArchiveEncode(container, bound, raw, raw_size, compression, NULL);
    return container;
}

static uint32_t
be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void
test_master_index_synthetic(void)
{
    char dir[1024];
    char path[1100];
    uint32_t size0;
    uint32_t size2;
    uint8_t* table0;
    uint8_t* table2;
    uint8_t* with_trailer;
    struct RSCache_Dat2Disk* disk;
    struct RSCache_MasterIndexEntry entry;
    char err[512] = "";
    size_t master_size = 0;
    uint32_t master_crc = 0;
    uint8_t* master;

    RSCACHE_TEST_GROUP("master index: built from a small cache's reference tables");
    path_of(dir, sizeof(dir), "cache");
    mkdirs("cache");
    table0 = reference_container(7, RSCACHE_ARCHIVE_COMPRESSION_GZIP, &size0);
    table2 = reference_container(9, RSCACHE_ARCHIVE_COMPRESSION_NONE, &size2);
    RSCACHE_CHECK(size0 > 0 && size2 > 0);
    /* 255/2 carries a local u32 version trailer: the CRC must not cover it. */
    with_trailer = malloc(size2 + 4);
    if( !with_trailer )
        exit(2);
    memcpy(with_trailer, table2, size2);
    memcpy(with_trailer + size2, "\0\0\0\x09", 4);
    RSCACHE_CHECK_EQ(RSCache_Dat2DiskWriteArchive(dir, 255, 0, table0, (int)size0), 0);
    RSCACHE_CHECK_EQ(RSCache_Dat2DiskWriteArchive(dir, 255, 2, with_trailer, (int)size2 + 4), 0);
    RSCache_Dat2DiskWriteFlush();
    snprintf(path, sizeof(path), "%s/main_file_cache.idx0", dir);
    put_bytes(path, "", 0);
    snprintf(path, sizeof(path), "%s/main_file_cache.idx2", dir);
    put_bytes(path, "", 0);

    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    RSCACHE_CHECK(disk != NULL);
    master = disk ? RSCache_MasterIndexBuild(disk, &master_size, &master_crc, err, sizeof(err))
                  : NULL;
    if( !master )
        printf("    %s\n", err);
    RSCACHE_CHECK(master != NULL);
    if( master )
    {
        /* N = highest present + 1 = 3; index 1 absent, zero-filled. */
        RSCACHE_CHECK_EQ(master_size, 5 + 3 * 8);
        RSCACHE_CHECK_EQ(master[0], 0);
        RSCACHE_CHECK_EQ(be32(master + 1), 24);
        RSCACHE_CHECK(be32(master + 5) == RSCache_Crc32Buffer(table0, size0));
        RSCACHE_CHECK_EQ(be32(master + 9), 7);
        RSCACHE_CHECK_EQ(be32(master + 13), 0);
        RSCACHE_CHECK_EQ(be32(master + 17), 0);
        RSCACHE_CHECK(be32(master + 21) == RSCache_Crc32Buffer(table2, size2));
        RSCACHE_CHECK_EQ(be32(master + 25), 9);
        RSCACHE_CHECK(master_crc == RSCache_Crc32Buffer(master, master_size));
    }
    RSCache_MasterIndexFree(master);
    RSCache_Dat2DiskFree(disk);

    RSCACHE_TEST_GROUP("master index: an entry from a container in hand, and the encoder");
    RSCACHE_CHECK(RSCache_MasterIndexEntryFromContainer(with_trailer, size2 + 4, &entry));
    RSCACHE_CHECK(entry.present && entry.version == 9 &&
                  entry.crc == RSCache_Crc32Buffer(table2, size2));
    RSCACHE_CHECK(RSCache_MasterIndexEntryFromContainer(table0, size0, &entry));
    RSCACHE_CHECK(entry.version == 7 && entry.crc == RSCache_Crc32Buffer(table0, size0));
    /* Three stray bytes after the container are not a version trailer. */
    {
        uint8_t* junk = malloc(size0 + 3);

        if( !junk )
            exit(2);
        memcpy(junk, table0, size0);
        memcpy(junk + size0, "abc", 3);
        RSCACHE_CHECK(!RSCache_MasterIndexEntryFromContainer(junk, size0 + 3, &entry));
        free(junk);
    }
    RSCACHE_CHECK(!RSCache_MasterIndexEntryFromContainer((const uint8_t*)"\x07\0\0", 3, &entry));
    {
        struct RSCache_MasterIndexEntry entries[2] = { { 1, 0x11223344u, 5 }, { 0, 0xffu, 0xffu } };
        size_t size = 0;
        uint8_t* bytes = RSCache_MasterIndexEncode(entries, 2, &size);

        RSCACHE_CHECK_EQ(size, 21);
        RSCACHE_CHECK(be32(bytes + 5) == 0x11223344u && be32(bytes + 9) == 5);
        /* An absent entry is zeros, whatever it carried. */
        RSCACHE_CHECK(be32(bytes + 13) == 0 && be32(bytes + 17) == 0);
        RSCache_MasterIndexFree(bytes);
    }
    RSCache_MasterIndexFree(NULL);

    RSCACHE_TEST_GROUP("master index: a cache with no reference table says so");
    mkdirs("empty_cache");
    path_of(dir, sizeof(dir), "empty_cache");
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    put_bytes(path, "", 0);
    snprintf(path, sizeof(path), "%s/main_file_cache.idx255", dir);
    put_bytes(path, "", 0);
    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    if( disk )
    {
        master = RSCache_MasterIndexBuild(disk, &master_size, &master_crc, err, sizeof(err));
        RSCACHE_CHECK(master == NULL);
        RSCACHE_CHECK(strstr(err, "no reference table") != NULL);
        RSCache_Dat2DiskFree(disk);
    }
    else
        printf("   SKIP an empty cache does not open here\n");
    free(table0);
    free(table2);
    free(with_trailer);
}

/* A real client cache: each entry agrees with decoding its 255/i on its own,
 * and the indexes present are the ones with an idx file (the JS5 server's
 * rule). */
static void
test_master_index_real(const char* cache_dir)
{
    struct RSCache_Dat2Disk* disk;
    char err[512] = "";
    size_t size = 0;
    uint32_t crc = 0;
    uint8_t* master;
    int count;
    int agree = 0;
    int present = 0;

    RSCACHE_TEST_GROUP("master index: a real client cache");
    if( !cache_dir )
    {
        printf("   SKIP no cache.osrs243 found (pass one as argv[1])\n");
        return;
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(cache_dir);
    RSCACHE_CHECK(disk != NULL);
    if( !disk )
        return;
    master = RSCache_MasterIndexBuild(disk, &size, &crc, err, sizeof(err));
    RSCACHE_CHECK(master != NULL);
    if( !master )
    {
        printf("    %s\n", err);
        RSCache_Dat2DiskFree(disk);
        return;
    }
    count = (int)((size - 5) / 8);
    RSCACHE_CHECK_EQ((size - 5) % 8, 0);
    RSCACHE_CHECK_EQ(be32(master + 1), size - 5);
    for( int i = 0; i < count; i++ )
    {
        char path[1100];
        FILE* idx;
        int has_idx;
        struct RSCache_Dat2DiskArchive* raw;
        struct RSCache_MasterIndexEntry entry;
        uint32_t want_crc = be32(master + 5 + 8 * i);
        uint32_t want_version = be32(master + 9 + 8 * i);

        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", cache_dir, i);
        idx = fopen(path, "rb");
        has_idx = idx != NULL;
        if( idx )
            fclose(idx);
        raw = RSCache_Dat2DiskArchiveNewLoadRaw(disk, 255, i);
        if( !raw )
        {
            agree += !has_idx && want_crc == 0 && want_version == 0;
            continue;
        }
        present++;
        memset(&entry, 0, sizeof(entry));
        if( RSCache_MasterIndexEntryFromContainer((const uint8_t*)raw->data,
                                                  (size_t)raw->data_size, &entry) &&
            entry.crc == want_crc && entry.version == want_version && has_idx )
            agree++;
        else
            printf("    index %d: master %08x/%u, decoded %08x/%u, idx file %d\n", i, want_crc,
                   want_version, entry.crc, entry.version, has_idx);
        RSCache_Dat2DiskArchiveFree(raw);
    }
    RSCACHE_CHECK_EQ(agree, count);
    RSCACHE_CHECK(present > 0);
    printf("    %s: %d indexes (%d present), master crc %08x\n", cache_dir, count, present, crc);
    RSCache_MasterIndexFree(master);
    RSCache_Dat2DiskFree(disk);
}

static const char*
find_cache(
    int argc,
    char** argv)
{
    static const char* const candidates[] = { "cache.osrs243", "../../cache.osrs243",
                                              "../../../cache.osrs243" };
    struct stat info;
    char path[1100];

    if( argc > 1 )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx255", argv[1]);
        return stat(path, &info) == 0 ? argv[1] : NULL;
    }
    for( size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++ )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx255", candidates[i]);
        if( stat(path, &info) == 0 )
            return candidates[i];
    }
    return NULL;
}

static void
test_file_field(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    const struct RSCache_PackRevIndex* index;
    const struct RSCache_PackRevGroup* group;

    RSCACHE_TEST_GROUP("file(\"...\"): a group's files, when not at its name");
    mkdirs("files");
    put("files/pack_revconfig.ini",
        "[pack]\nrevision = 1\nepoch = dat2\n"
        "[dat2_pack:client]\nmaster_index = 255\n"
        "7 = 7_models.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n"
        "7 = 7_models.pack\n");
    put("files/7_models.pack",
        "0 = npc_232_head file(\"osrs1/npc/npc_232_head\")\n"
        "1 = npc_206_head\n"
        "2 = body file(\"a b/c\")   // spaces in a path\n");
    result = load("files/pack_revconfig.ini", NULL, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result != RSCACHE_PACKREV_OK )
    {
        printf("    %s\n", err.message);
        RSCache_PackRevFree(&config);
        return;
    }
    index = RSCache_PackRevIndexFind(&config, 7);
    group = index ? RSCache_PackRevGroupNamed(index, "npc_232_head") : NULL;
    RSCACHE_CHECK(group && group->id == 0 && group->file &&
                  strcmp(group->file, "osrs1/npc/npc_232_head") == 0);
    group = index ? RSCache_PackRevGroupNamed(index, "npc_206_head") : NULL;
    RSCACHE_CHECK(group && group->id == 1 && group->file == NULL);
    group = index ? RSCache_PackRevGroupNamed(index, "body") : NULL;
    RSCACHE_CHECK(group && group->file && strcmp(group->file, "a b/c") == 0);
    RSCache_PackRevFree(&config);

    put("files/7_models.pack", "0 = x file(\"/abs\")\n");
    RSCACHE_CHECK(load_fails_at("files/pack_revconfig.ini", "relative path",
                                "/files/7_models.pack", 1));
    put("files/7_models.pack", "0 = x file(\"a/../b\")\n");
    RSCACHE_CHECK(load_fails_at("files/pack_revconfig.ini", "no `..`", "/files/7_models.pack", 1));
    put("files/7_models.pack", "0 = xfile(\"a\")\n");
    RSCACHE_CHECK(load_fails_at("files/pack_revconfig.ini", "whitespace before it",
                                "/files/7_models.pack", 1));
}

/* The same lines, read by the revconfig and by a tree's pack reader, give the
 * same fields; the tree's writer renders them back to the line. */
static const char* const k_shared_lines[] = {
    "0=a hashname(\"sworddecor,1\")",
    "1=b hashcode(-12345)",
    "2=c hashname(\"q\\\"uo\\\\te @x\") file(\"x/y\")",
    "3=d hashcode(2147483647) file(\"z\")",
    "4=e",
    "5=f file(\"a b/c\")",
};

static void
test_shared_line(void)
{
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    const struct RSCache_PackRevIndex* index;
    struct LC_Pack tree;
    char text[1024] = "";
    char path[1024];
    int count = (int)(sizeof(k_shared_lines) / sizeof(k_shared_lines[0]));

    RSCACHE_TEST_GROUP("hashname/hashcode/file: one grammar for a group line and a tree line");
    for( int i = 0; i < count; i++ )
    {
        strcat(text, k_shared_lines[i]);
        strcat(text, "\n");
    }
    mkdirs("shared");
    put("shared/pack_revconfig.ini",
        "[pack]\nrevision = 1\nepoch = dat2\n"
        "[dat2_pack:client]\nmaster_index = 255\n"
        "8 = 8_sprites.pack\n");
    put("shared/8_sprites.pack", text);
    put("shared/sprite.pack", text);

    result = load("shared/pack_revconfig.ini", NULL, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    if( result != RSCACHE_PACKREV_OK )
    {
        printf("    %s\n", err.message);
        RSCache_PackRevFree(&config);
        return;
    }
    memset(&tree, 0, sizeof(tree));
    path_of(path, sizeof(path), "shared/sprite.pack");
    RSCACHE_CHECK(lc_pack_load(&tree, path, "sprite", 0));
    index = RSCache_PackRevIndexFind(&config, 8);
    RSCACHE_CHECK(index != NULL);
    for( int id = 0; index && id < count; id++ )
    {
        const char* name = lc_pack_name(&tree, id);
        const struct RSCache_PackRevGroup* group =
            name ? RSCache_PackRevGroupNamed(index, name) : NULL;
        const char* tree_hashname = lc_pack_hashname(&tree, id);
        const char* tree_file = lc_pack_file(&tree, id);
        int tree_code = 0;
        int tree_has_code = lc_pack_hashcode(&tree, id, &tree_code);

        RSCACHE_CHECK(group != NULL);
        if( !group )
            continue;
        RSCACHE_CHECK_EQ((int)group->id, id);
        RSCACHE_CHECK_EQ(group->hash == RSCACHE_PACKLINE_HASH_NAME, tree_hashname != NULL);
        RSCACHE_CHECK_EQ(group->hash == RSCACHE_PACKLINE_HASH_CODE, tree_has_code);
        if( tree_hashname )
            RSCACHE_CHECK(group->hashname && strcmp(group->hashname, tree_hashname) == 0);
        if( tree_has_code )
            RSCACHE_CHECK_EQ(group->hashcode, (int32_t)tree_code);
        RSCACHE_CHECK_EQ(group->file != NULL, tree_file != NULL);
        if( tree_file )
            RSCACHE_CHECK(group->file && strcmp(group->file, tree_file) == 0);
    }
    {
        const struct RSCache_PackRevGroup* group =
            index ? RSCache_PackRevGroupNamed(index, "c") : NULL;

        RSCACHE_CHECK(group && group->hashname && strcmp(group->hashname, "q\"uo\\te @x") == 0);
    }
    RSCache_PackRevFree(&config);

    /* The tree's writer renders each line back as it was read. */
    path_of(path, sizeof(path), "shared/sprite_out.pack");
    RSCACHE_CHECK(lc_pack_save_quiet(&tree, path));
    lc_pack_free(&tree);
    {
        FILE* file = fopen(path, "rb");
        char written[2048];
        size_t length = file ? fread(written, 1, sizeof(written) - 1, file) : 0;

        if( file )
            fclose(file);
        written[length] = '\0';
        for( int i = 0; i < count; i++ )
        {
            char want[256];

            snprintf(want, sizeof(want), "%s\n", k_shared_lines[i]);
            if( !strstr(written, want) )
                printf("    written pack lacks '%s'\n", k_shared_lines[i]);
            RSCACHE_CHECK(strstr(written, want) != NULL);
        }
    }

    /* The same faults are refused by both readers. */
    {
        static const char* const bad[] = {
            "0=a hashname(\"x\") hashcode(1)",
            "0=a hashcode(12q)",
            "0=a file(\"x\") hashname(\"y\")",
            "0=a hashname(\"x\")file(\"y\")",
            "0=a file(\"../y\")",
        };

        for( size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++ )
        {
            char line[256];

            snprintf(line, sizeof(line), "%s\n", bad[i]);
            put("shared/8_sprites.pack", line);
            put("shared/sprite.pack", line);
            RSCACHE_CHECK(load_fails_at("shared/pack_revconfig.ini", "", "/shared/8_sprites.pack", 1));
            memset(&tree, 0, sizeof(tree));
            path_of(path, sizeof(path), "shared/sprite.pack");
            /* The tree reader refuses the line (says so and lists nothing
             * for it) rather than the file. */
            RSCACHE_CHECK(lc_pack_load(&tree, path, "sprite", 0));
            if( lc_pack_name(&tree, 0) )
                printf("    the tree reader takes '%s'\n", bad[i]);
            RSCACHE_CHECK(lc_pack_name(&tree, 0) == NULL);
            lc_pack_free(&tree);
        }
    }

    /* One group, two outputs: one name hash. */
    put("shared/pack_revconfig.ini",
        "[pack]\nrevision = 1\nepoch = dat2\n"
        "[dat2_pack:client]\nmaster_index = 255\n"
        "8 = 8_sprites.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n"
        "8 = 8_server.pack\n");
    put("shared/8_sprites.pack", "0=a hashname(\"x\")\n");
    put("shared/8_server.pack", "0=a hashcode(5)\n");
    RSCACHE_CHECK(load_fails_at("shared/pack_revconfig.ini", "another name hash",
                                "/shared/8_server.pack", 1));
    put("shared/8_server.pack", "0=a hashname(\"x\")\n");
    result = load("shared/pack_revconfig.ini", NULL, NULL, &config, &err);
    RSCACHE_CHECK_EQ(result, RSCACHE_PACKREV_OK);
    RSCache_PackRevFree(&config);

    /* The retired section says where the hashes are stated now. */
    put("shared/pack_revconfig.ini",
        "[pack]\nrevision = 1\nepoch = dat2\n"
        "[name_hashes]\n8 = 8_sprites.hashes\n"
        "[dat2_pack:client]\nmaster_index = 255\n"
        "8 = 8_sprites.pack\n");
    RSCACHE_CHECK(load_fails_at("shared/pack_revconfig.ini", "stated on its line",
                                "/shared/pack_revconfig.ini", 4));
}

int
main(
    int argc,
    char** argv)
{
    const char* tmp = getenv("TMPDIR");

    snprintf(g_dir, sizeof(g_dir), "%s/test_packrevconfig.%d", tmp && tmp[0] ? tmp : "/tmp",
             (int)getpid());
    mkdir(g_dir, 0755);

    RSCache_PackRevFree(NULL);
    test_layout();
    test_outputs();
    test_trailing_comments();
    test_file_field();
    test_shared_line();
    test_namespace_errors();
    test_except_field();
    test_revconfig_errors();
    test_includes();
    test_policy_limits();
    test_build_state();
    test_hash_and_stamp();
    test_master_index_synthetic();
    test_master_index_real(find_cache(argc, argv));

    {
        char command[700];

        snprintf(command, sizeof(command), "rm -rf '%s'", g_dir);
        if( system(command) != 0 )
            printf("    could not remove %s\n", g_dir);
    }
    return rscache_test_report("packrevconfig");
}
