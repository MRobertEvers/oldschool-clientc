/*
 * The game server's packer: id policy and carried lines (torirspack_policy.h).
 */
#include "torirspack_policy.h"

#include "rscache_profile.h"
#include "rscache_revs.h"

#include <assert.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The client's id field per type on osrs243, where it is narrower than the
 * server range (docs/PACK_REVCONFIG.md, "How unpinned names get ids"). */
static const struct
{
    const char* type;
    int bits;
} k_client_widths[] = {
    { "npc", 16 }, { "loc", 16 }, { "obj", 16 },     { "seq", 16 },
    { "spotanim", 16 }, { "inv", 16 }, { "varp", 16 }, { "varbit", 16 },
};

void
TorirsPack_ErrorsFree(struct TorirsPack_Errors* errors)
{
    if( !errors )
        return;
    free(errors->list);
    memset(errors, 0, sizeof(*errors));
}

int
TorirsPack_ErrorAdd(
    struct TorirsPack_Errors* errors,
    const char* file,
    int line,
    const char* fmt,
    ...)
{
    struct RSCache_PackRevError* error;
    va_list args;

    assert(errors);
    assert(fmt);
    if( errors->count == errors->capacity )
    {
        errors->capacity = errors->capacity ? errors->capacity * 2 : 16;
        errors->list = realloc(errors->list, (size_t)errors->capacity * sizeof(*errors->list));
        assert(errors->list);
    }
    error = &errors->list[errors->count++];
    memset(error, 0, sizeof(*error));
    snprintf(error->file, sizeof(error->file), "%s", file ? file : "");
    error->line = line;
    va_start(args, fmt);
    vsnprintf(error->message, sizeof(error->message), fmt, args);
    va_end(args);
    return 0;
}

int
TorirsPack_OutputIsClient(const char* name)
{
    assert(name);
    return strcmp(name, "client") == 0;
}

uint32_t
TorirsPack_ClientOutputs(const struct RSCache_PackRevConfig* config)
{
    uint32_t bits = 0;

    assert(config);
    for( int o = 0; o < config->output_count; o++ )
        if( TorirsPack_OutputIsClient(config->outputs[o].name) )
            bits |= 1u << o;
    return bits;
}

uint32_t
TorirsPack_ClientLimit(
    const struct TorirsPack_Wide* wide,
    const char* type)
{
    assert(wide);
    assert(type);
    /* `all` is every type with a wide form (RSCACHE_WIDE_ALL); the rest keep
     * their client field until they get one. */
    if( wide->all && RSCache_WideTypeBit(type, strlen(type)) )
        return TORIRSPACK_SERVER_BASE - 1;
    for( int w = 0; w < wide->count; w++ )
        if( strcmp(wide->types[w], type) == 0 )
            return TORIRSPACK_SERVER_BASE - 1;
    for( size_t i = 0; i < sizeof(k_client_widths) / sizeof(k_client_widths[0]); i++ )
        if( strcmp(k_client_widths[i].type, type) == 0 )
            return (1u << k_client_widths[i].bits) - 1;
    return TORIRSPACK_SERVER_BASE - 1;
}

/* Whitespace-separated words; calls `each` per word. */
static int
for_words(
    const char* text,
    int (*each)(void* ctx, const char* word, size_t length),
    void* ctx)
{
    int ok = 1;

    while( *text )
    {
        size_t length = 0;

        while( *text && isspace((unsigned char)*text) )
            text++;
        if( !*text )
            break;
        while( text[length] && !isspace((unsigned char)text[length]) )
            length++;
        if( !each(ctx, text, length) )
            ok = 0;
        text += length;
    }
    return ok;
}

struct wide_ctx
{
    const struct RSCache_PackRevConfig* config;
    const struct RSCache_PackRevValue* value;
    struct TorirsPack_Wide* out;
    struct TorirsPack_Errors* errors;
};

static int
wide_word(
    void* opaque,
    const char* word,
    size_t length)
{
    struct wide_ctx* ctx = opaque;
    char name[64];

    if( length >= sizeof(name) )
        return TorirsPack_ErrorAdd(ctx->errors, ctx->value->revconfig, ctx->value->line,
                                   "[ids] wide: a %zu-character type name", length);
    memcpy(name, word, length);
    name[length] = '\0';
    if( strcmp(name, "all") == 0 )
    {
        ctx->out->all = 1;
        return 1;
    }
    if( !RSCache_PackRevTypeNamed(ctx->config, name) )
        return TorirsPack_ErrorAdd(ctx->errors, ctx->value->revconfig, ctx->value->line,
                                   "[ids] wide: %s is no config type of this layout", name);
    /* Codecs, wire and client readers exist per type (docs/PACK_REVCONFIG.md,
     * "Wide ids on the client"); a type without them cannot be wide. */
    if( !RSCache_WideTypeBit(name, length) )
        return TorirsPack_ErrorAdd(ctx->errors, ctx->value->revconfig, ctx->value->line,
                                   "[ids] wide: %s has no wide form yet (wide types: loc npc obj "
                                   "seq varp varbit param)",
                                   name);
    for( int w = 0; w < ctx->out->count; w++ )
        if( strcmp(ctx->out->types[w], name) == 0 )
            return 1;
    if( ctx->out->count == TORIRSPACK_WIDE_MAX )
        return TorirsPack_ErrorAdd(ctx->errors, ctx->value->revconfig, ctx->value->line,
                                   "[ids] wide: more than %d types", TORIRSPACK_WIDE_MAX);
    snprintf(ctx->out->types[ctx->out->count++], sizeof(ctx->out->types[0]), "%s", name);
    return 1;
}

int
TorirsPack_WideRead(
    const struct RSCache_PackRevConfig* config,
    struct TorirsPack_Wide* out,
    struct TorirsPack_Errors* errors)
{
    int ok = 1;
    int stated = 0;
    const struct RSCache_PackRevValue* last = NULL;

    assert(config);
    assert(out);
    assert(errors);
    memset(out, 0, sizeof(*out));
    for( int v = 0; v < config->value_count; v++ )
    {
        const struct RSCache_PackRevValue* value = &config->values[v];
        struct wide_ctx ctx;

        if( strcmp(value->section, "ids") != 0 )
            continue;
        if( strcmp(value->key, "wide") != 0 )
        {
            ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                     "[ids] %s: this server reads only `wide`", value->key);
            continue;
        }
        stated = 1;
        ctx.config = config;
        ctx.value = value;
        ctx.out = out;
        ctx.errors = errors;
        {
            uint32_t none_mask = 1;
            char none_bad[8];

            /* `none`: the narrow set, stated (RSCache_WideParse). */
            if( RSCache_WideParse(value->value, &none_mask, none_bad, sizeof(none_bad)) &&
                none_mask == 0 && strstr(value->value, "none") )
            {
                last = value;
                continue;
            }
        }
        if( !for_words(value->value, wide_word, &ctx) )
        {
            ok = 0;
            continue;
        }
        /* One spelling per set: the types in RSCACHE_WIDE_* order, none
         * twice -- what names the revision (osrs243_loc_npc_obj_seq_varp_varbit). */
        {
            uint32_t ignored = 0;
            char bad[64];
            char order[96];

            if( !RSCache_WideParse(value->value, &ignored, bad, sizeof(bad)) )
            {
                RSCache_WideName(RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM, order, sizeof(order));
                ok = TorirsPack_ErrorAdd(
                    errors, value->revconfig, value->line,
                    "[ids] wide: %s is out of order or named twice; a set is spelled with its "
                    "types in the order %s",
                    bad, order);
                continue;
            }
        }
        last = value;
    }
    /* Stated, always: `none` or a set. A pack revconfig that says nothing is
     * refused, not read as narrow (docs/PACK_REVCONFIG.md: no optional keys). */
    if( !stated )
        return TorirsPack_ErrorAdd(errors, config->path, 0,
                                   "[ids] wide is not stated: every pack revconfig says "
                                   "`wide = none` or names its set");
    /* A set is a revision: the build is refused unless one speaks it. */
    if( ok && last && TorirsPack_WideMask(out) &&
        !RSCache_RevDerivedClient(
            RSCache_RevForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, config->revision, 0),
            TorirsPack_WideMask(out)) )
    {
        char words[96];
        char set[96];
        char client[96];

        RSCache_WideName(TorirsPack_WideMask(out), words, sizeof(words));
        RSCache_WideName(RSCACHE_WIDE_ALL, client, sizeof(client));
        snprintf(set, sizeof(set), "%s", words);
        for( char* c = set; *c; c++ )
            if( *c == ' ' )
                *c = '_';
        ok = TorirsPack_ErrorAdd(
            errors, last->revconfig, last->line,
            "[ids] wide = %s: no revision speaks this set; it needs "
            "3rd/rsprot/spec/tables/osrs%d_%s.ini (and its forms and server wire). The set "
            "with one: %s (`all`)",
            words, config->revision, set, client);
    }
    return ok;
}

uint32_t
TorirsPack_WideMask(const struct TorirsPack_Wide* wide)
{
    uint32_t mask;

    assert(wide);
    mask = wide->all ? RSCACHE_WIDE_ALL : 0;
    for( int w = 0; w < wide->count; w++ )
        mask |= RSCache_WideTypeBit(wide->types[w], strlen(wide->types[w]));
    return mask;
}

/* ---- the policy -------------------------------------------------------- */

static void
policy_read_wide(
    struct TorirsPack_Policy* self,
    const struct RSCache_PackRevConfig* config)
{
    if( self->wide_read )
        return;
    self->wide_read = 1;
    TorirsPack_WideRead(config, &self->wide, &self->wide_errors);
}

static int
policy_classes(
    void* ctx,
    const struct RSCache_PackRevConfig* config,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackRevType* type,
    struct RSCache_PackRevIdClass* out,
    int capacity)
{
    struct TorirsPack_Policy* self = ctx;

    (void)index;
    assert(capacity >= TORIRSPACK_CLASS_COUNT);
    policy_read_wide(self, config);
    out[TORIRSPACK_CLASS_CLIENT].label = "client";
    out[TORIRSPACK_CLASS_CLIENT].after_pinned = 1;
    out[TORIRSPACK_CLASS_CLIENT].base = 0;
    out[TORIRSPACK_CLASS_SERVER].label = "server";
    if( type )
    {
        out[TORIRSPACK_CLASS_CLIENT].limit = TorirsPack_ClientLimit(&self->wide, type->name);
        out[TORIRSPACK_CLASS_SERVER].after_pinned = 0;
        out[TORIRSPACK_CLASS_SERVER].base = TORIRSPACK_SERVER_BASE;
        out[TORIRSPACK_CLASS_SERVER].limit = TORIRSPACK_ID_MAX;
    }
    else
    {
        /* Groups: a dat2 index is an array by group id, so both classes take
         * the next ids after the highest pin, client-listed ones first. */
        out[TORIRSPACK_CLASS_CLIENT].limit = TORIRSPACK_ID_MAX;
        out[TORIRSPACK_CLASS_SERVER].after_pinned = 1;
        out[TORIRSPACK_CLASS_SERVER].base = 0;
        out[TORIRSPACK_CLASS_SERVER].limit = TORIRSPACK_ID_MAX;
    }
    return TORIRSPACK_CLASS_COUNT;
}

static int
policy_classify(
    void* ctx,
    const struct RSCache_PackRevConfig* config,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackRevType* type,
    const struct RSCache_PackRevGroup* group,
    const struct RSCache_PackRevRecord* record)
{
    uint32_t outputs;

    (void)ctx;
    (void)index;
    (void)type;
    assert(record || group);
    outputs = record ? record->outputs : group->outputs;
    return (outputs & TorirsPack_ClientOutputs(config)) ? TORIRSPACK_CLASS_CLIENT
                                                        : TORIRSPACK_CLASS_SERVER;
}

void
TorirsPack_PolicyInit(
    struct TorirsPack_Policy* self,
    struct RSCache_PackRevPolicy* out)
{
    assert(self);
    assert(out);
    memset(self, 0, sizeof(*self));
    memset(out, 0, sizeof(*out));
    out->ctx = self;
    out->classes = policy_classes;
    out->classify = policy_classify;
}

void
TorirsPack_PolicyFree(struct TorirsPack_Policy* self)
{
    if( !self )
        return;
    TorirsPack_ErrorsFree(&self->wide_errors);
}

/* ---- carried lines ----------------------------------------------------- */

static void
resolve(
    const struct RSCache_PackRevValue* value,
    const char* text,
    char* out,
    size_t out_size)
{
    if( text[0] == '/' || (text[0] && text[1] == ':') )
        snprintf(out, out_size, "%s", text);
    else
        snprintf(out, out_size, "%s/%s", value->dir, text);
}

static int
is_dir(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

struct words_ctx
{
    char* out;
    size_t word_size;
    int capacity;
    int* count;
    const struct RSCache_PackRevValue* value;
    struct TorirsPack_Errors* errors;
};

static int
store_word(
    void* opaque,
    const char* word,
    size_t length)
{
    struct words_ctx* ctx = opaque;

    if( *ctx->count == ctx->capacity )
        return TorirsPack_ErrorAdd(ctx->errors, ctx->value->revconfig, ctx->value->line,
                                   "[sources] %s: more than %d entries", ctx->value->key,
                                   ctx->capacity);
    if( length >= ctx->word_size )
        return TorirsPack_ErrorAdd(ctx->errors, ctx->value->revconfig, ctx->value->line,
                                   "[sources] %s: an entry of %zu characters", ctx->value->key,
                                   length);
    memcpy(ctx->out + (size_t)*ctx->count * ctx->word_size, word, length);
    ctx->out[(size_t)*ctx->count * ctx->word_size + length] = '\0';
    (*ctx->count)++;
    return 1;
}

static int
read_sources(
    const struct RSCache_PackRevConfig* config,
    struct TorirsPack_Sources* out,
    struct TorirsPack_Errors* errors)
{
    const struct RSCache_PackRevValue* content = NULL;
    const struct RSCache_PackRevValue* configs = NULL;
    const struct RSCache_PackRevValue* spawns = NULL;
    int ok = 1;

    for( int v = 0; v < config->value_count; v++ )
    {
        const struct RSCache_PackRevValue* value = &config->values[v];
        struct words_ctx words;

        if( strcmp(value->section, "sources") != 0 )
            continue;
        memset(&words, 0, sizeof(words));
        words.value = value;
        words.errors = errors;
        if( strcmp(value->key, "content") == 0 )
        {
            content = value;
            resolve(value, value->value, out->content, sizeof(out->content));
        }
        else if( strcmp(value->key, "base") == 0 )
            resolve(value, value->value, out->base, sizeof(out->base));
        else if( strcmp(value->key, "rev") == 0 )
            snprintf(out->rev, sizeof(out->rev), "%s", value->value);
        else if( strcmp(value->key, "configs") == 0 )
        {
            configs = value;
            out->root_count = 0;
            words.out = &out->roots[0][0];
            words.word_size = sizeof(out->roots[0]);
            words.capacity = TORIRSPACK_ROOTS_MAX;
            words.count = &out->root_count;
            if( !for_words(value->value, store_word, &words) )
                ok = 0;
        }
        else if( strcmp(value->key, "lanes") == 0 )
        {
            out->lane_count = 0;
            words.out = &out->lanes[0][0];
            words.word_size = sizeof(out->lanes[0]);
            words.capacity = TORIRSPACK_LANES_MAX;
            words.count = &out->lane_count;
            if( !for_words(value->value, store_word, &words) )
                ok = 0;
        }
        else if( strcmp(value->key, "scripts") == 0 )
        {
            resolve(value, value->value, out->scripts, sizeof(out->scripts));
            if( !is_dir(out->scripts) )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] scripts: %s is not a directory (compile "
                                         "the scripts into it, or regenerate the layout)",
                                         out->scripts);
        }
        else if( strcmp(value->key, "spawns") == 0 )
        {
            spawns = value;
            if( !value->value[0] || strlen(value->value) >= sizeof(out->spawns) ||
                strchr(value->value, '\t') )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] spawns: directories under the content "
                                         "root, by spaces (the tree's, then a world's own)");
            else
                snprintf(out->spawns, sizeof(out->spawns), "%s", value->value);
        }
        else if( strcmp(value->key, "client_keys") == 0 )
            ; /* cachepack's (cp_rev_open): the client keys server sections still
               * state, the list the build holds them to */
        else if( strcmp(value->key, "statements") == 0 )
        {
            /* cachepack's (cp_rev_open): the revision folder whose statements
             * a world over that revision's cache reads. */
            char dir[1100];

            resolve(value, value->value, dir, sizeof(dir));
            if( !is_dir(dir) )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] statements: %s is not a directory", dir);
        }
        else if( strcmp(value->key, "registers") == 0 )
        {
            char path[1100];

            resolve(value, value->value, out->registers, sizeof(out->registers));
            snprintf(path, sizeof(path), "%s/fields", out->registers);
            if( !is_dir(path) )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] registers: %s holds no fields/ directory",
                                         out->registers);
        }
        else if( strcmp(value->key, "server_keys") == 0 )
        {
            if( strcmp(value->value, "optional") != 0 && strcmp(value->value, "stated") != 0 )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] server_keys: `stated` or `optional`");
            else
                snprintf(out->server_keys, sizeof(out->server_keys), "%s", value->value);
        }
        else if( strcmp(value->key, "keys") == 0 )
        {
            FILE* probe;

            resolve(value, value->value, out->keys, sizeof(out->keys));
            probe = fopen(out->keys, "rb");
            if( !probe )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] keys: %s does not read", out->keys);
            else
                fclose(probe);
        }
        else if( strcmp(value->key, "names") == 0 )
        {
            if( strcmp(value->value, "revision") == 0 )
                out->names_revision = 1;
            else if( strcmp(value->value, "tree") == 0 )
                out->names_revision = 0;
            else
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] names = %s: `tree` or `revision`",
                                         value->value);
        }
        else if( strcmp(value->key, "ids") == 0 )
        {
            FILE* probe;

            resolve(value, value->value, out->ids, sizeof(out->ids));
            probe = fopen(out->ids, "rb");
            if( !probe )
                ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                         "[sources] ids: %s does not read", out->ids);
            else
                fclose(probe);
        }
        else
            ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                     "[sources] %s: not one of content, base, rev, configs, "
                                     "lanes, scripts, spawns, registers, server_keys, keys, ids, "
                                     "names, statements, client_keys",
                                     value->key);
    }
    if( !configs )
        return TorirsPack_ErrorAdd(errors, config->path, 0,
                                   "[sources] configs is not stated: the server finds no "
                                   "record blocks");
    if( !content )
        return TorirsPack_ErrorAdd(errors, config->path, 0, "[sources] content is not stated");
    if( !is_dir(out->content) )
        return TorirsPack_ErrorAdd(errors, content->revconfig, content->line,
                                   "[sources] content: %s is not a directory", out->content);
    if( out->root_count == 0 )
        ok = TorirsPack_ErrorAdd(errors, configs->revconfig, configs->line,
                                 "[sources] configs names no directory");
    for( int r = 0; r < out->root_count; r++ )
    {
        char path[1600];

        snprintf(path, sizeof(path), "%s/%s", out->content, out->roots[r]);
        if( !is_dir(path) )
            ok = TorirsPack_ErrorAdd(errors, configs->revconfig, configs->line,
                                     "[sources] configs: %s is not a directory", path);
    }
    for( int l = 0; l < out->lane_count; l++ )
    {
        char path[1600];

        snprintf(path, sizeof(path), "%s/ported/%s", out->content, out->lanes[l]);
        if( !is_dir(path) )
            ok = TorirsPack_ErrorAdd(errors, config->path, 0, "[sources] lanes: no lane %s",
                                     path);
    }
    if( spawns && out->spawns[0] )
    {
        char path[1600];
        const char* word = out->spawns;

        /* Each of its directories (the tree's, then a world's own). */
        while( *word )
        {
            size_t length = strcspn(word, " ");

            if( length > 0 )
            {
                snprintf(path, sizeof(path), "%s/%.*s", out->content, (int)length, word);
                if( !is_dir(path) )
                    ok = TorirsPack_ErrorAdd(errors, spawns->revconfig, spawns->line,
                                             "[sources] spawns: %s is not a directory", path);
            }
            word += length;
            while( *word == ' ' )
                word++;
        }
    }
    return ok;
}

static int
read_renames(
    const struct RSCache_PackRevConfig* config,
    const struct TorirsPack_Sources* sources,
    struct TorirsPack_Renames* out,
    struct TorirsPack_Errors* errors)
{
    const struct RSCache_PackRevValue* named = NULL;
    FILE* in;
    char line[1024];
    int number = 0;
    int ok = 1;
    int capacity = 0;

    for( int v = 0; v < config->value_count; v++ )
    {
        const struct RSCache_PackRevValue* value = &config->values[v];

        if( strcmp(value->section, "pack") != 0 )
            continue;
        if( strcmp(value->key, "renames") != 0 )
        {
            ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                     "[pack] %s: this server reads only `renames` among the "
                                     "carried [pack] keys",
                                     value->key);
            continue;
        }
        if( named )
            ok = TorirsPack_ErrorAdd(errors, value->revconfig, value->line,
                                     "[pack] renames: a second one (the first is %s:%d)",
                                     named->revconfig, named->line);
        named = value;
    }
    if( named )
        resolve(named, named->value, out->path, sizeof(out->path));
    else if( sources->content[0] && !sources->names_revision )
        /* Not for a revision that keeps its own names: the tree's renames are
         * the tree's (`names = revision`). */
        snprintf(out->path, sizeof(out->path), "%s/port/renames.compack", sources->content);
    else
        return ok;

    in = fopen(out->path, "rb");
    if( !in )
    {
        if( named )
            return TorirsPack_ErrorAdd(errors, named->revconfig, named->line,
                                       "[pack] renames: cannot read %s", out->path);
        out->path[0] = '\0'; /* the default is optional */
        return ok;
    }
    while( fgets(line, sizeof(line), in) )
    {
        struct TorirsPack_Rename rename;
        char* p = line;
        char* end;
        char* eq;
        size_t length;

        number++;
        end = p + strcspn(p, "\r\n;");
        *end = '\0';
        while( isspace((unsigned char)*p) )
            p++;
        if( !*p || *p == '#' || (p[0] == '/' && p[1] == '/') )
            continue;
        while( end > p && isspace((unsigned char)end[-1]) )
            *--end = '\0';
        memset(&rename, 0, sizeof(rename));
        length = strcspn(p, " \t");
        eq = strchr(p + length, '=');
        if( length == 0 || length >= sizeof(rename.type) || !eq )
        {
            ok = TorirsPack_ErrorAdd(errors, out->path, number, "not `<type> <old>=<new>`");
            continue;
        }
        memcpy(rename.type, p, length);
        p += length;
        while( isspace((unsigned char)*p) )
            p++;
        {
            size_t old_length = (size_t)(eq - p);
            size_t old_word = strcspn(p, " \t");

            if( old_length == 0 || old_word < old_length ||
                old_length >= sizeof(rename.old_name) )
                eq = NULL;
        }
        if( !eq || eq[1] == '\0' || strlen(eq + 1) >= sizeof(rename.new_name) ||
            strpbrk(eq + 1, " \t=") )
        {
            ok = TorirsPack_ErrorAdd(errors, out->path, number, "not `<type> <old>=<new>`");
            continue;
        }
        memcpy(rename.old_name, p, (size_t)(eq - p));
        snprintf(rename.new_name, sizeof(rename.new_name), "%s", eq + 1);
        if( strcmp(rename.old_name, rename.new_name) == 0 )
        {
            ok = TorirsPack_ErrorAdd(errors, out->path, number, "%s %s renamed to itself",
                                     rename.type, rename.old_name);
            continue;
        }
        if( out->count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            out->list = realloc(out->list, (size_t)capacity * sizeof(*out->list));
            assert(out->list);
        }
        out->list[out->count++] = rename;
    }
    fclose(in);
    return ok;
}

void
TorirsPack_CarriedFree(struct TorirsPack_Carried* carried)
{
    if( !carried )
        return;
    free(carried->renames.list);
    memset(carried, 0, sizeof(*carried));
}

int
TorirsPack_CarriedRead(
    const struct RSCache_PackRevConfig* config,
    struct TorirsPack_Carried* out,
    struct TorirsPack_Errors* errors)
{
    int before;

    assert(config);
    assert(out);
    assert(errors);
    memset(out, 0, sizeof(*out));
    before = errors->count;
    TorirsPack_WideRead(config, &out->wide, errors);
    read_sources(config, &out->sources, errors);
    read_renames(config, &out->sources, &out->renames, errors);
    return errors->count == before;
}

/* ---- checks and counts ------------------------------------------------- */

int
TorirsPack_CheckPinned(
    const struct RSCache_PackRevConfig* config,
    const struct TorirsPack_Wide* wide,
    struct TorirsPack_Errors* errors)
{
    uint32_t client = TorirsPack_ClientOutputs(config);
    int ok = 1;

    assert(config);
    assert(wide);
    assert(errors);
    for( int t = 0; t < config->type_count; t++ )
    {
        const struct RSCache_PackRevType* type = config->types[t];
        uint32_t limit = TorirsPack_ClientLimit(wide, type->name);

        for( int r = 0; r < type->record_count; r++ )
        {
            const struct RSCache_PackRevRecord* record = &type->records[r];

            if( !record->pinned || !(record->outputs & client) || record->id <= limit )
                continue;
            ok = TorirsPack_ErrorAdd(
                errors, type->tables[record->table].path, record->line,
                "%s %s: pinned id %u is past the client's %s field (%u); a client-side "
                "output lists it%s",
                type->name, record->name, record->id, type->name, limit,
                limit < TORIRSPACK_SERVER_BASE - 1 ? " (or name the type in [ids] wide)" : "");
        }
    }
    return ok;
}

void
TorirsPack_CountTypes(
    const struct RSCache_PackRevConfig* config,
    const struct TorirsPack_Wide* wide,
    struct TorirsPack_TypeCounts* out)
{
    uint32_t client = TorirsPack_ClientOutputs(config);

    assert(config);
    assert(wide);
    assert(out);
    for( int t = 0; t < config->type_count; t++ )
    {
        const struct RSCache_PackRevType* type = config->types[t];
        struct TorirsPack_TypeCounts* counts = &out[t];

        memset(counts, 0, sizeof(*counts));
        counts->type = type->name;
        counts->client_limit = TorirsPack_ClientLimit(wide, type->name);
        for( int r = 0; r < type->record_count; r++ )
        {
            const struct RSCache_PackRevRecord* record = &type->records[r];
            int c = (record->outputs & client) ? TORIRSPACK_CLASS_CLIENT : TORIRSPACK_CLASS_SERVER;

            if( record->pinned )
                counts->pinned[c]++;
            else
                counts->assigned[c]++;
            if( record->id > counts->highest[c] || counts->pinned[c] + counts->assigned[c] == 1 )
                counts->highest[c] = record->id;
        }
    }
}
