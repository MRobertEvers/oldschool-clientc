#include "revisions.h"
#include <assert.h>
#include <stdint.h>

#include <stdio.h>
#include <string.h>

/*
 * Names to tables, in the spirit of rsprot's ProtRepository: name in, profile
 * out, no allocation and no hashing. Every canonical table name resolves
 * through the registry (rscache_revs[], src/rscache_rev.c); this list holds
 * only the extra spellings the manifests' [net:boot] rev= field and --rev
 * use, so a caller can hand either straight through.
 */

struct revision_alias
{
    const char* name;
    const struct RSCache_Rev* rev;
};

static const struct revision_alias REVISION_ALIASES[] = {
    /* `cache.osrs184` is a Kronos-shaped cache (EXCEPTIONS.md D9) and is
     * opened as "kronos"; "osrs184" is the stock build. */
    { "kronos", &RSCACHE_REV_OSRS184_KRONOS },
    { "530", &RSCACHE_REV_RS530 },
    { "558", &RSCACHE_REV_RS558 },
    { "634", &RSCACHE_REV_RS634 },
    /* Same revision, plus the repack quirk that cache's map locs need. */
    { "void634", &RSCACHE_REV_RS634_VOID },
    { "643", &RSCACHE_REV_RS643 },
    { "727", &RSCACHE_REV_RS727 },
};

#define REVISION_ALIAS_COUNT ((int)(sizeof(REVISION_ALIASES) / sizeof(REVISION_ALIASES[0])))

struct RSCache
RSCache_ProfileFromRev(const struct RSCache_Rev* rev)
{
    assert(rev);

    struct RSCache cache = RSCache_ProfileZero();
    cache.game = rev->game;
    cache.epoch = rev->epoch;
    cache.revision = rev->revision;
    cache.quirks = rev->quirks;
    cache.rev = rev;
    return cache;
}

struct RSCache
RSCache_ProfileDat2Osrs242(void)
{
    return RSCache_ProfileFromRev(&RSCACHE_REV_OSRS242);
}

struct RSCache
RSCache_ProfileDat1Lc254(void)
{
    return RSCache_ProfileFromRev(&RSCACHE_REV_LC254);
}

bool
RSCache_ProfileByName(
    const char* name,
    struct RSCache* out)
{
    assert(name);
    assert(out);

    for( int i = 0; i < rscache_revs_count; i++ )
    {
        if( strcmp(rscache_revs[i]->name, name) == 0 )
        {
            *out = RSCache_ProfileFromRev(rscache_revs[i]);
            return true;
        }
    }
    for( int i = 0; i < REVISION_ALIAS_COUNT; i++ )
    {
        if( strcmp(REVISION_ALIASES[i].name, name) == 0 )
        {
            *out = RSCache_ProfileFromRev(REVISION_ALIASES[i].rev);
            return true;
        }
    }
    /* osrs243's derived revisions (osrs243_<set>): by name, as the registry's. */
    for( int i = 0; i < RSCACHE_REV_OSRS243_DERIVED_COUNT; i++ )
    {
        if( strcmp(RSCACHE_REV_OSRS243_DERIVED[i].name, name) == 0 )
        {
            *out = RSCache_ProfileFromRev(&RSCACHE_REV_OSRS243_DERIVED[i]);
            return true;
        }
    }
    return false;
}

struct RSCache
RSCache_ProfileForIdentity(
    int game,
    int epoch,
    int revision,
    uint32_t quirks)
{
    struct RSCache profile = RSCache_ProfileZero();
    profile.game = game;
    profile.epoch = epoch;
    profile.revision = revision;
    profile.quirks = quirks;

    /* The table is matched on all four fields, quirks included: a stock 184
     * must not pick up the Kronos build's forms. NULL when none is listed. */
    profile.rev = RSCache_RevForIdentity(game, epoch, revision, quirks);

    return profile;
}

/* ---- wide ids ------------------------------------------------------------ */

static const struct
{
    const char* name;
    uint32_t bit;
} k_wide_types[] = {
    { "loc", RSCACHE_WIDE_LOC },
    { "npc", RSCACHE_WIDE_NPC },
    { "obj", RSCACHE_WIDE_OBJ },
    { "seq", RSCACHE_WIDE_SEQ },
    { "varp", RSCACHE_WIDE_VARP },
    { "varbit", RSCACHE_WIDE_VARBIT },
    { "param", RSCACHE_WIDE_PARAM },
};

#define WIDE_TYPE_COUNT ((int)(sizeof(k_wide_types) / sizeof(k_wide_types[0])))

/* The mask of a wide table, or -1 for any other table (compared entry by
 * entry: ordering pointers into different objects is undefined). */
static int
wide_table_mask(const struct RSCache_Rev* rev)
{
    if( rev == &RSCACHE_REV_OSRS243 )
        return 0;
    for( int i = 0; i < RSCACHE_REV_OSRS243_DERIVED_COUNT; i++ )
    {
        if( rev == &RSCACHE_REV_OSRS243_DERIVED[i] )
            return (int)RSCACHE_REV_OSRS243_DERIVED_MASK[i];
    }
    return -1;
}

uint32_t
RSCache_WideTypeBit(
    const char* name,
    size_t length)
{
    assert(name);
    for( int i = 0; i < WIDE_TYPE_COUNT; i++ )
    {
        if( strlen(k_wide_types[i].name) == length &&
            memcmp(k_wide_types[i].name, name, length) == 0 )
            return k_wide_types[i].bit;
    }
    return 0;
}

bool
RSCache_WideParse(
    const char* text,
    uint32_t* out_mask,
    char* bad,
    size_t bad_size)
{
    uint32_t mask = 0;

    assert(text);
    assert(out_mask);
    assert(bad);
    assert(bad_size > 0);
    bad[0] = '\0';
    /* `none` is the empty set, spelled: every pack and client revconfig states
     * its set, and a narrow one says so. Alone only. */
    {
        const char* t = text;
        size_t n;

        while( *t == ' ' || *t == '\t' || *t == '\r' || *t == '\n' )
            t++;
        n = strlen(t);
        while( n > 0 && (t[n - 1] == ' ' || t[n - 1] == '\t' || t[n - 1] == '\r' || t[n - 1] == '\n') )
            n--;
        if( n == 4 && memcmp(t, "none", 4) == 0 )
        {
            *out_mask = 0;
            return true;
        }
    }
    while( *text )
    {
        size_t length = 0;
        uint32_t bit;

        while( *text == ' ' || *text == '\t' || *text == ',' || *text == '\r' || *text == '\n' )
            text++;
        if( !*text )
            break;
        while( text[length] && text[length] != ' ' && text[length] != '\t' &&
               text[length] != ',' && text[length] != '\r' && text[length] != '\n' )
            length++;
        if( length == 3 && memcmp(text, "all", 3) == 0 )
            bit = RSCACHE_WIDE_ALL;
        else
            bit = RSCache_WideTypeBit(text, length);
        /* One spelling per set: types in bit order, none twice (`all` only
         * where nothing it covers came before). A type whose bit is below one
         * already read is out of order; the word is the bad one. */
        if( !bit || (mask & bit) || bit < mask )
        {
            size_t n = length < bad_size - 1 ? length : bad_size - 1;
            memcpy(bad, text, n);
            bad[n] = '\0';
            return false;
        }
        mask |= bit;
        text += length;
    }
    *out_mask = mask;
    return true;
}

int
RSCache_WideName(
    uint32_t mask,
    char* out,
    size_t out_size)
{
    int at = 0;

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    for( int i = 0; i < WIDE_TYPE_COUNT; i++ )
    {
        if( !(mask & k_wide_types[i].bit) )
            continue;
        at += snprintf(
            out + (at < (int)out_size ? at : (int)out_size - 1),
            at < (int)out_size ? out_size - (size_t)at : 1,
            "%s%s",
            at ? " " : "",
            k_wide_types[i].name);
    }
    return at;
}

const struct RSCache_Rev*
RSCache_RevDerived(
    const struct RSCache_Rev* rev,
    uint32_t mask)
{
    assert(rev);
    if( mask & ~(RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM) )
        return NULL;
    /* A derived revision derives from its base. */
    if( wide_table_mask(rev) >= 0 )
        rev = &RSCACHE_REV_OSRS243;
    if( mask == 0 )
        return rev;
    /* Only the latest revision has wide forms: ours sit beside its layout. */
    if( rev != &RSCACHE_REV_OSRS243 )
        return NULL;
    /* Only the sets listed have a revision (osrs243_wide.c). */
    for( int i = 0; i < RSCACHE_REV_OSRS243_DERIVED_COUNT; i++ )
    {
        if( RSCACHE_REV_OSRS243_DERIVED_MASK[i] == mask )
            return &RSCACHE_REV_OSRS243_DERIVED[i];
    }
    return NULL;
}

const struct RSCache_Rev*
RSCache_RevDerivedClient(
    const struct RSCache_Rev* rev,
    uint32_t mask)
{
    const struct RSCache_Rev* derived = RSCache_RevDerived(rev, mask);

    if( !derived || mask == 0 )
        return derived;
    for( int i = 0; i < RSCACHE_REV_OSRS243_DERIVED_COUNT; i++ )
    {
        if( derived == &RSCACHE_REV_OSRS243_DERIVED[i] )
            return RSCACHE_REV_OSRS243_DERIVED_CLIENT[i] ? derived : NULL;
    }
    return NULL;
}

bool
RSCache_ProfileWiden(
    struct RSCache* cache,
    uint32_t mask)
{
    const struct RSCache_Rev* derived;

    assert(cache);
    derived = RSCache_RevDerived(RSCache_ProfileRev(cache), mask);
    if( !derived )
        return false;
    cache->rev = derived;
    return true;
}

uint32_t
RSCache_ProfileWide(const struct RSCache* cache)
{
    int mask;

    assert(cache);
    mask = wide_table_mask(cache->rev);
    return mask > 0 ? (uint32_t)mask : 0;
}

/* The tables in one order both modules agree on: the registry's, then the
 * derived ones. */
static const struct RSCache_Rev*
rev_at_position(uint32_t position)
{
    if( position < (uint32_t)rscache_revs_count )
        return rscache_revs[position];
    position -= (uint32_t)rscache_revs_count;
    if( position < (uint32_t)RSCACHE_REV_OSRS243_DERIVED_COUNT )
        return &RSCACHE_REV_OSRS243_DERIVED[position];
    return NULL;
}

void
RSCache_ProfileToWire(struct RSCache* cache)
{
    uint32_t position = 0;
    uint32_t const total = (uint32_t)rscache_revs_count + (uint32_t)RSCACHE_REV_OSRS243_DERIVED_COUNT;

    assert(cache);
    if( !cache->rev )
        return;
    while( position < total && rev_at_position(position) != cache->rev )
        position++;
    /* Every table is one of these: a table outside them is a corrupt profile. */
    assert(position < total);
    cache->rev = (const struct RSCache_Rev*)(uintptr_t)(position + 1);
}

void
RSCache_ProfileFromWire(struct RSCache* cache)
{
    uintptr_t const tag = (uintptr_t)cache->rev;

    assert(cache);
    if( tag == 0 )
        return;
    cache->rev = rev_at_position((uint32_t)(tag - 1));
    assert(cache->rev);
    assert(cache->rev->game == cache->game);
}
