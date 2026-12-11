#ifndef CACHE_WIDE_IDS_H
#define CACHE_WIDE_IDS_H

/*
 * Wide ids: the agreement between a cache, the server that serves it and the
 * client that reads it (docs/PACK_REVCONFIG.md, "Wide ids on the client").
 *
 * The pack revconfig's `[ids] wide` is the source. `torirspack build` writes
 * the set into both caches' stamp as the tag `wide=<types>` (types in
 * RSCACHE_WIDE_* order, space-separated; `wide=` for none): the server cache
 * in its `stamp` group, the client cache in `<cache dir>/pack.stamp`.
 *
 *   - The server reads the set from its server cache's stamp at boot,
 *     resolves its profiles with it once (ToriRSServer_ResolveProfiles) and
 *     serves the revision derived for it (ToriRSServer_BootWire).
 *   - The client is TOLD its set by its client revconfig (`[features]
 *     wide_ids = ...`) and LEARNS the cache's from the `pack.stamp` file beside
 *     the cache it opens: the same file torirspack writes and the server
 *     checks. It refuses to boot when the two disagree, or when the stamp's
 *     pack revconfig is not the one its client revconfig names. A cache with
 *     no pack.stamp (a Jagex cache, or one JS5 filled) is the empty set: a
 *     client whose flag is off reads it as before, one whose flag is on
 *     refuses; the login then holds it to the world's revision and pack
 *     revconfig (torirs_server_session.c, login_build_refused).
 *
 * Header-only, so the client, the server and the tools share one reading of
 * the tag without another object in any link line.
 */

#include "rscache.h"
#include "rscache_packrevconfig.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * The wide set a stamp's tag records. True with `*out_mask`; false when the
 * tag is not `wide=<types>` or names a type this build has no wide form for
 * (a cache from a newer build: it cannot be read).
 */
static inline bool
CacheWide_FromStamp(
    const struct RSCache_PackStamp* stamp,
    uint32_t* out_mask)
{
    char text[RSCACHE_PACKSTAMP_TAG_MAX + 1];
    char bad[64];

    assert(stamp);
    assert(out_mask);
    assert(stamp->tag_length <= RSCACHE_PACKSTAMP_TAG_MAX);
    memcpy(text, stamp->tag, stamp->tag_length);
    text[stamp->tag_length] = '\0';
    if( strncmp(text, "wide=", 5) != 0 )
        return false;
    return RSCache_WideParse(text + 5, out_mask, bad, sizeof(bad));
}

enum CacheWideStamp
{
    /** `<dir>/pack.stamp` read; `*out_mask` is its set. */
    CACHE_WIDE_STAMP_READ = 0,
    /** No pack.stamp: a cache torirspack did not write. The set is empty. */
    CACHE_WIDE_STAMP_NONE,
    /** A pack.stamp that does not parse, or whose tag this build cannot read. */
    CACHE_WIDE_STAMP_BAD,
    /** A pack.stamp written before stamps named their pack revconfig. */
    CACHE_WIDE_STAMP_OLD,
};

/** Read the stamp of the cache in `cache_dir` (its pack.stamp) into
 *  `*out_stamp` and its wide set into `*out_mask`. */
static inline enum CacheWideStamp
CacheWide_ReadDir(
    const char* cache_dir,
    struct RSCache_PackStamp* out_stamp,
    uint32_t* out_mask)
{
    char path[2048];
    char text[2048];
    size_t length;
    int parsed;
    FILE* f;

    assert(cache_dir);
    assert(out_stamp);
    assert(out_mask);
    *out_mask = 0;
    memset(out_stamp, 0, sizeof(*out_stamp));
    snprintf(path, sizeof(path), "%s/pack.stamp", cache_dir);
    f = fopen(path, "rb");
    /* null-sentinel: no file is a Jagex (or JS5-filled) cache, not an error */
    if( !f )
        return CACHE_WIDE_STAMP_NONE;
    length = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[length] = '\0';
    parsed = RSCache_PackStampParse(text, length, out_stamp);
    if( parsed == RSCACHE_PACKSTAMP_OLD )
        return CACHE_WIDE_STAMP_OLD;
    if( parsed != RSCACHE_PACKSTAMP_OK )
        return CACHE_WIDE_STAMP_BAD;
    if( !CacheWide_FromStamp(out_stamp, out_mask) )
        return CACHE_WIDE_STAMP_BAD;
    return CACHE_WIDE_STAMP_READ;
}

/**
 * The client's check of the cache in `cache_dir`, before any profile is
 * built: its flag `flag_mask` against the cache's wide set, and `pack_name`
 * (the stem of its client revconfig's `[pack] revconfig`; "" when it names
 * none) against the pack revconfig the cache was built from. True when they
 * agree; false with one sentence in `why` naming both sides.
 *
 * A cache with no pack.stamp (a Jagex cache, or one JS5 filled) cannot say
 * which build it is: narrow is all this check can hold it to, and the login
 * carries the rest (docs/PACK_REVCONFIG.md, "Wide ids on the client").
 */
static inline bool
CacheWide_Agree(
    uint32_t flag_mask,
    const char* pack_name,
    const char* cache_dir,
    char* why,
    size_t why_size)
{
    struct RSCache_PackStamp stamp;
    uint32_t cache_mask = 0;
    char flag_text[64];
    char cache_text[64];
    enum CacheWideStamp read;

    assert(pack_name);
    assert(cache_dir);
    assert(why);
    assert(why_size > 0);
    why[0] = '\0';
    read = CacheWide_ReadDir(cache_dir, &stamp, &cache_mask);
    if( read == CACHE_WIDE_STAMP_OLD )
    {
        snprintf(why, why_size,
                 "the cache %s has an older build's pack.stamp (it names no pack revconfig): "
                 "rebuild it with `torirspack build`",
                 cache_dir);
        return false;
    }
    if( read == CACHE_WIDE_STAMP_BAD )
    {
        snprintf(why, why_size,
                 "the cache %s has a pack.stamp this client cannot read (a newer build's wide "
                 "set, or a damaged file); rebuild it with `torirspack build`",
                 cache_dir);
        return false;
    }
    if( read == CACHE_WIDE_STAMP_READ && strcmp(stamp.name, pack_name) != 0 )
    {
        snprintf(why, why_size,
                 "the cache %s was built from %s, and the client revconfig's [pack] revconfig "
                 "names %s: a client opens the cache its pack revconfig builds",
                 cache_dir, stamp.name, pack_name[0] ? pack_name : "none");
        return false;
    }
    if( cache_mask == flag_mask )
        return true;
    RSCache_WideName(flag_mask, flag_text, sizeof(flag_text));
    RSCache_WideName(cache_mask, cache_text, sizeof(cache_text));
    snprintf(why, why_size,
             "the client revconfig says [features] wide_ids = %s but the cache %s %s %s%s: "
             "the two must name the same types (docs/PACK_REVCONFIG.md, \"Wide ids on the "
             "client\")",
             flag_mask ? flag_text : "(none)", cache_dir,
             read == CACHE_WIDE_STAMP_NONE ? "has no pack.stamp, so its ids are" : "was built with",
             read == CACHE_WIDE_STAMP_NONE ? "narrow" : "wide = ",
             read == CACHE_WIDE_STAMP_NONE ? "" : (cache_mask ? cache_text : "(none)"));
    return false;
}

#endif
