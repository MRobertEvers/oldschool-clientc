/*
 * The server revconfig: see torirs_server_revconfig.h.
 */
#include "mem/torirs_mem.h"
#include "torirs_server_revconfig.h"

#include "torirs_server_wire.h"

#include "rscache_packrevconfig.h"
#include "devstore/devstore.h"
#include "torirs_server_servcache.h"
#include "torirspack/torirspack_format.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct ToriRSServerRevconfig g_revconfig;
static int g_revconfig_loaded;

const char*
ToriRSServer_RevconfigEnv(void)
{
    const char* env = getenv(TORIRSSERVER_REVCONFIG_ENV);

    return env && env[0] ? env : NULL;
}

/* ---- parsing ------------------------------------------------------------- */

enum RevconfigSection
{
    RC_SECTION_NONE,
    RC_SECTION_SERVER,
    RC_SECTION_LOGOUT,
    RC_SECTION_LOGIN,
};

/* Every key the file may state, with its section. */
enum RevconfigKey
{
    RC_KEY_PACK_REVCONFIG,
    RC_KEY_WIRE,
    RC_KEY_NO_CONNECTION_TICKS,
    RC_KEY_NO_RESPONSE_TICKS,
    RC_KEY_CHECK_CRCS,
    RC_KEY_COUNT,
};

static const struct
{
    enum RevconfigSection section;
    const char* name;
} k_keys[RC_KEY_COUNT] = {
    [RC_KEY_PACK_REVCONFIG] = { RC_SECTION_SERVER, "pack_revconfig" },
    [RC_KEY_WIRE] = { RC_SECTION_SERVER, "wire" },
    [RC_KEY_NO_CONNECTION_TICKS] = { RC_SECTION_LOGOUT, "no_connection_ticks" },
    [RC_KEY_NO_RESPONSE_TICKS] = { RC_SECTION_LOGOUT, "no_response_ticks" },
    [RC_KEY_CHECK_CRCS] = { RC_SECTION_LOGIN, "check_crcs" },
};

static const char*
section_name(enum RevconfigSection section)
{
    if( section == RC_SECTION_SERVER )
        return "server";
    if( section == RC_SECTION_LOGOUT )
        return "logout";
    if( section == RC_SECTION_LOGIN )
        return "login";
    return "";
}

static int
is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

/* Trim [*start, *end) in place. */
static void
trim(
    const char** start,
    const char** end)
{
    while( *start < *end && is_space(**start) )
        (*start)++;
    while( *end > *start && is_space((*end)[-1]) )
        (*end)--;
}

/* A positive tick count that fits an int32. */
static int
parse_ticks(
    const char* value,
    int32_t* out)
{
    char* end = NULL;
    long ticks;

    errno = 0;
    ticks = strtol(value, &end, 10);
    if( end == value || *end != '\0' || errno != 0 || ticks <= 0 || ticks > 0x7FFFFFFF )
        return 0;
    *out = (int32_t)ticks;
    return 1;
}

/* The directory part of `path` (with its trailing '/'), "" when it has none. */
static void
dir_of(
    const char* path,
    char* out,
    size_t out_size)
{
    const char* slash = strrchr(path, '/');
#ifdef _WIN32
    const char* back = strrchr(path, '\\');

    if( back && (!slash || back > slash) )
        slash = back;
#endif
    if( !slash )
    {
        out[0] = '\0';
        return;
    }
    snprintf(out, out_size, "%.*s", (int)(slash - path + 1), path);
}

static int
is_absolute(const char* path)
{
    if( path[0] == '/' )
        return 1;
#ifdef _WIN32
    if( path[0] == '\\' || (path[0] && path[1] == ':') )
        return 1;
#endif
    return 0;
}

int
ToriRSServer_RevconfigParse(
    const char* path,
    const char* text,
    size_t length,
    struct ToriRSServerRevconfig* out,
    char* err,
    size_t err_size)
{
    enum RevconfigSection section = RC_SECTION_NONE;
    int stated[RC_KEY_COUNT];
    const char* p = text;
    const char* end = text + length;
    char dir[1024];
    char pack[1024];
    int line = 0;

    assert(path);
    assert(text);
    assert(out);
    assert(err);
    memset(out, 0, sizeof(*out));
    memset(stated, 0, sizeof(stated));
    pack[0] = '\0';
    snprintf(out->path, sizeof(out->path), "%s", path);
    while( p < end )
    {
        const char* eol = memchr(p, '\n', (size_t)(end - p));
        const char* a = p;
        const char* b = eol ? eol : end;
        const char* eq;
        char key[64];
        char value[1024];
        int k;

        p = eol ? eol + 1 : end;
        line++;
        trim(&a, &b);
        if( a == b || *a == ';' || *a == '#' )
            continue;
        if( *a == '[' )
        {
            const char* close = memchr(a, ']', (size_t)(b - a));
            const char* name = a + 1;
            const char* name_end = close;
            const char* rest = close ? close + 1 : b;

            if( !close )
            {
                snprintf(err, err_size, "%s:%d: a section header with no ']'", path, line);
                return 0;
            }
            trim(&rest, &b);
            if( rest < b && *rest != ';' && *rest != '#' )
            {
                snprintf(err, err_size, "%s:%d: text after the section header", path, line);
                return 0;
            }
            trim(&name, &name_end);
            section = RC_SECTION_NONE;
            for( int s = RC_SECTION_SERVER; s <= RC_SECTION_LOGIN; s++ )
                if( (size_t)(name_end - name) == strlen(section_name(s)) &&
                    memcmp(name, section_name(s), (size_t)(name_end - name)) == 0 )
                    section = (enum RevconfigSection)s;
            if( section == RC_SECTION_NONE )
            {
                snprintf(err, err_size,
                         "%s:%d: unknown section [%.*s] (a server revconfig has [server], "
                         "[logout] and [login])",
                         path, line, (int)(name_end - name), name);
                return 0;
            }
            continue;
        }
        eq = memchr(a, '=', (size_t)(b - a));
        if( !eq )
        {
            snprintf(err, err_size, "%s:%d: not `key = value`: %.*s", path, line, (int)(b - a), a);
            return 0;
        }
        {
            const char* ka = a;
            const char* kb = eq;
            const char* va = eq + 1;
            const char* vb = b;

            trim(&ka, &kb);
            /* A comment after the value: `;` or `#` behind whitespace. */
            for( const char* c = va; c < vb; c++ )
                if( (*c == ';' || *c == '#') && c > va && is_space(c[-1]) )
                {
                    vb = c;
                    break;
                }
            trim(&va, &vb);
            if( kb - ka <= 0 || (size_t)(kb - ka) >= sizeof(key) )
            {
                snprintf(err, err_size, "%s:%d: a key that is empty or too long", path, line);
                return 0;
            }
            if( (size_t)(vb - va) >= sizeof(value) )
            {
                snprintf(err, err_size, "%s:%d: %.*s: the value is too long", path, line,
                         (int)(kb - ka), ka);
                return 0;
            }
            memcpy(key, ka, (size_t)(kb - ka));
            key[kb - ka] = '\0';
            memcpy(value, va, (size_t)(vb - va));
            value[vb - va] = '\0';
        }
        if( section == RC_SECTION_NONE )
        {
            snprintf(err, err_size, "%s:%d: %s is outside any section", path, line, key);
            return 0;
        }
        for( k = 0; k < RC_KEY_COUNT; k++ )
            if( k_keys[k].section == section && strcmp(k_keys[k].name, key) == 0 )
                break;
        if( k == RC_KEY_COUNT )
        {
            snprintf(err, err_size, "%s:%d: unknown key '%s' in [%s]", path, line, key,
                     section_name(section));
            return 0;
        }
        if( stated[k] )
        {
            snprintf(err, err_size, "%s:%d: [%s] %s is stated twice (first on line %d)", path,
                     line, section_name(section), key, stated[k]);
            return 0;
        }
        stated[k] = line;
        switch( (enum RevconfigKey)k )
        {
        case RC_KEY_PACK_REVCONFIG:
        case RC_KEY_WIRE:
            if( !value[0] )
            {
                snprintf(err, err_size, "%s:%d: [%s] %s is empty", path, line,
                         section_name(section), key);
                return 0;
            }
            if( k == RC_KEY_PACK_REVCONFIG )
                snprintf(pack, sizeof(pack), "%s", value);
            else if( strlen(value) >= sizeof(out->wire) )
            {
                snprintf(err, err_size, "%s:%d: [server] wire '%s' is not a wire name", path,
                         line, value);
                return 0;
            }
            else
                snprintf(out->wire, sizeof(out->wire), "%s", value);
            break;
        case RC_KEY_NO_CONNECTION_TICKS:
        case RC_KEY_NO_RESPONSE_TICKS:
            if( !parse_ticks(value, k == RC_KEY_NO_CONNECTION_TICKS ? &out->no_connection_ticks
                                                                     : &out->no_response_ticks) )
            {
                snprintf(err, err_size, "%s:%d: [logout] %s=%s is not a tick count above 0",
                         path, line, key, value);
                return 0;
            }
            break;
        case RC_KEY_CHECK_CRCS:
            if( strcmp(value, "0") != 0 && strcmp(value, "1") != 0 )
            {
                snprintf(err, err_size, "%s:%d: [login] check_crcs=%s: 0 or 1", path, line,
                         value);
                return 0;
            }
            out->check_crcs = value[0] == '1';
            out->check_crcs_stated = 1;
            break;
        case RC_KEY_COUNT:
            break;
        }
    }
    if( !stated[RC_KEY_PACK_REVCONFIG] || !stated[RC_KEY_WIRE] )
    {
        snprintf(err, err_size, "%s: [server] %s is required", path,
                 !stated[RC_KEY_PACK_REVCONFIG] ? "pack_revconfig" : "wire");
        return 0;
    }
    dir_of(path, dir, sizeof(dir));
    if( is_absolute(pack) )
        snprintf(out->pack_revconfig, sizeof(out->pack_revconfig), "%s", pack);
    else
        snprintf(out->pack_revconfig, sizeof(out->pack_revconfig), "%s%s", dir, pack);
    return 1;
}

/* ---- the boot ------------------------------------------------------------- */

static char*
read_file(
    const char* path,
    size_t* out_length)
{
    FILE* file = fopen(path, "rb");
    char* data;
    long size;

    if( !file )
        return NULL;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(file);
        return NULL;
    }
    data = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(data);
    if( fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        fclose(file);
        ToriMem_Free(ToriMem_ServerContent(), data);
        return NULL;
    }
    fclose(file);
    data[size] = '\0';
    *out_length = (size_t)size;
    return data;
}

const char*
ToriRSServer_RevconfigName(const struct ToriRSServerRevconfig* rc)
{
    const char* slash;

    assert(rc);
    slash = strrchr(rc->path, '/');
    return slash ? slash + 1 : rc->path;
}

int
ToriRSServer_RevconfigBoot(void)
{
    const char* path = ToriRSServer_RevconfigEnv();
    struct ToriRSServerRevconfig rc;
    struct RSCache_PackRevLoadOptions options;
    struct RSCache_PackRevConfig layout;
    struct RSCache_PackRevError perr;
    enum RSCache_PackRevResult result;
    char err[2600];
    size_t length = 0;
    char* text;

    if( g_revconfig_loaded || !path )
        return 1;
    text = read_file(path, &length);
    if( !text )
    {
        fprintf(stderr, "torirsserver: REFUSING TO BOOT: %s=%s does not read\n",
                TORIRSSERVER_REVCONFIG_ENV, path);
        return 0;
    }
    if( !ToriRSServer_RevconfigParse(path, text, length, &rc, err, sizeof(err)) )
    {
        ToriMem_Free(ToriMem_ServerContent(), text);
        fprintf(stderr, "torirsserver: REFUSING TO BOOT: the server revconfig %s\n", err);
        return 0;
    }
    ToriMem_Free(ToriMem_ServerContent(), text);
    if( !ToriRSServer_WireByName(rc.wire) )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the server revconfig %s: [server] wire '%s' is "
                "not a wire this server writes (osrs1, osrs230, osrs239, osrs241, osrs242, osrs243)\n",
                path, rc.wire);
        return 0;
    }
    if( rc.check_crcs && ToriRSServer_WireByName(rc.wire)->revision < 239 )
    {
        /* Only the revision-239 block carries the CRCs in a body this server
         * decrypts (torirs_server_session.c, step_login). */
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the server revconfig %s: [login] check_crcs=1 "
                "needs a wire whose login block carries the CRCs (osrs239 or later), not %s\n",
                path, rc.wire);
        return 0;
    }
    /* The layout hash is rscache's: the same load torirspack stamps its caches
     * from. Neither the id policy nor the build state enters the hash, so the
     * default policy and no state give the build's hash. */
    memset(&options, 0, sizeof(options));
    memset(&layout, 0, sizeof(layout));
    memset(&perr, 0, sizeof(perr));
    /* A development store's generation (src/devstore/devstore.h) holds
     * everything the server reads, its scripts included; the pack revconfig
     * it was built from is the store's to check (its verifier), and the
     * layout is the generation's own stamp. The revconfig's scripts line
     * names build output no generation keeps. */
    {
        const char* cache_dir = getenv(TORIRSSERVER_SERVCACHE_ENV);
        if( cache_dir && cache_dir[0] && DevStore_DirGeneration(cache_dir) != DEVSTORE_GEN_NONE )
        {
            struct RSCache_PackStamp stamp;
            char why[1024];

            if( !TorirsPack_StampLoadServer(cache_dir, &stamp, why, sizeof(why)) )
            {
                fprintf(stderr, "torirsserver: REFUSING TO BOOT: the generation %s has no stamp: %s\n", cache_dir,
                        why);
                return 0;
            }
            rc.layout_hash = stamp.layout_hash;
            g_revconfig = rc;
            g_revconfig_loaded = 1;
            fprintf(stderr,
                    "torirsserver: server revconfig %s (%s): pack revconfig %s, layout_hash %016llx (generation "
                    "%u's own)\n",
                    path, TORIRSSERVER_REVCONFIG_ENV, rc.pack_revconfig, (unsigned long long)rc.layout_hash,
                    (unsigned)DevStore_DirGeneration(cache_dir));
            return 1;
        }
    }
    /* An editor session's pair was built from scripts compiled into the
     * session folder (torirspack build --scripts-dir): the layout is read
     * the same way, or its hash is not the build's. */
    options.scripts_dir = getenv(TORIRSSERVER_SCRIPTS_DIR_ENV);
    result = RSCache_PackRevLoad(rc.pack_revconfig, &options, &layout, &perr);
    if( result != RSCACHE_PACKREV_OK )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the server revconfig %s names the pack "
                "revconfig %s, which does not load: %s\n",
                path, rc.pack_revconfig, perr.message);
        RSCache_PackRevFree(&layout);
        return 0;
    }
    rc.layout_hash = layout.hash;
    RSCache_PackRevFree(&layout);
    g_revconfig = rc;
    g_revconfig_loaded = 1;
    fprintf(stderr,
            "torirsserver: server revconfig %s (%s): pack revconfig %s, layout_hash %016llx\n",
            path, TORIRSSERVER_REVCONFIG_ENV, rc.pack_revconfig,
            (unsigned long long)rc.layout_hash);
    fprintf(stderr, "torirsserver: login CRC check %s (%s)\n", rc.check_crcs ? "ON" : "off",
            rc.check_crcs_stated ? "the server revconfig's [login] check_crcs"
                                 : "the server revconfig states no [login] check_crcs");
    return 1;
}

const struct ToriRSServerRevconfig*
ToriRSServer_Revconfig(void)
{
    return g_revconfig_loaded ? &g_revconfig : NULL;
}

int
ToriRSServer_RevconfigLayoutCheck(
    uint64_t layout_hash,
    const char* server_cache_dir,
    const char* refusal)
{
    const struct ToriRSServerRevconfig* rc = ToriRSServer_Revconfig();

    assert(server_cache_dir);
    assert(refusal);
    if( !rc )
        return 1;
    if( rc->layout_hash == layout_hash )
    {
        fprintf(stderr,
                "torirsserver: the server cache %s was built from %s (layout_hash %016llx), the "
                "pack revconfig %s names\n",
                server_cache_dir, rc->pack_revconfig, (unsigned long long)layout_hash,
                ToriRSServer_RevconfigName(rc));
        return 1;
    }
    fprintf(stderr,
            "torirsserver: %s: the server cache %s was not built from the pack revconfig the "
            "server revconfig %s names:\n"
            "torirsserver:   layout_hash  server cache %016llx  %s %016llx  DIFFER\n"
            "torirsserver:   rebuild the pair with `torirspack build %s`, or name the pack "
            "revconfig it was built from\n",
            refusal, server_cache_dir, rc->path, (unsigned long long)layout_hash,
            rc->pack_revconfig, (unsigned long long)rc->layout_hash, rc->pack_revconfig);
    return 0;
}

int
ToriRSServer_RevconfigLayoutCheckNow(
    uint64_t layout_hash,
    const char* server_cache_dir,
    const char* refusal)
{
    struct RSCache_PackRevLoadOptions options;
    struct RSCache_PackRevConfig layout;
    struct RSCache_PackRevError perr;

    assert(server_cache_dir);
    assert(refusal);
    if( !g_revconfig_loaded )
        return 1;
    /* The file as it is now: the editor's RUN regenerates it before it
     * builds (a world's own copy of a square, a record made by Copy to new,
     * is a new pack line), so the hash the boot read is not the build's. */
    memset(&options, 0, sizeof(options));
    memset(&layout, 0, sizeof(layout));
    memset(&perr, 0, sizeof(perr));
    options.scripts_dir = getenv(TORIRSSERVER_SCRIPTS_DIR_ENV);
    if( RSCache_PackRevLoad(g_revconfig.pack_revconfig, &options, &layout, &perr) != RSCACHE_PACKREV_OK )
    {
        fprintf(stderr, "torirsserver: %s: the pack revconfig %s the server revconfig %s names does not load "
                        "now: %s\n",
                refusal, g_revconfig.pack_revconfig, g_revconfig.path, perr.message);
        RSCache_PackRevFree(&layout);
        return 0;
    }
    if( layout.hash != g_revconfig.layout_hash )
    {
        fprintf(stderr,
                "torirsserver: the pack revconfig %s changed since it was read (layout_hash %016llx -> "
                "%016llx): the rebuilt cache is held to it as it is now\n",
                g_revconfig.pack_revconfig, (unsigned long long)g_revconfig.layout_hash,
                (unsigned long long)layout.hash);
        g_revconfig.layout_hash = layout.hash;
    }
    RSCache_PackRevFree(&layout);
    return ToriRSServer_RevconfigLayoutCheck(layout_hash, server_cache_dir, refusal);
}

void
ToriRSServer_RevconfigInstall(const struct ToriRSServerRevconfig* rc)
{
    assert(rc);
    g_revconfig = *rc;
    g_revconfig_loaded = 1;
}

void
ToriRSServer_RevconfigReset(void)
{
    memset(&g_revconfig, 0, sizeof(g_revconfig));
    g_revconfig_loaded = 0;
}
