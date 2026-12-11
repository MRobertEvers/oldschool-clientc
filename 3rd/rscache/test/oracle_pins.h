#ifndef RSCACHE_TEST_ORACLE_PINS_H
#define RSCACHE_TEST_ORACLE_PINS_H

/*
 * The profile the verbatim pre-forms oracles (test/<area>_oracle/<file>_old.inc,
 * test/test_model_forms_oracle.inc) were written against, and what they read
 * from it that the library no longer has.
 *
 * Before the revision tables, `struct RSCache` carried a per-type `codec[]`
 * pin array and `group_revision[]`, and the decoders derived their layout
 * through RSCache_RevisionAtLeastOsrs / RSCache_RevisionAtLeastRs2 /
 * RSCache_CodecVersionOr. The tables replaced all of it and it was deleted
 * from the library. The oracles still call it, so this header keeps a
 * self-contained copy:
 *
 *   struct RSCacheOracle      the old profile layout (identity, group_revision,
 *                             codec, rev), built from a real profile by
 *                             oracle_profile()
 *   oracle_* functions        the old ladder, codec-pin and identity helpers
 *   ORACLE_TYPE_*             the old RSCache_Type numbering, incl. the slots
 *                             that only indexed those arrays
 *   RSCACHE_CODEC_* copies    the deleted codec ids
 *   oracle_historical_pins()  the pins the old profile functions set
 *
 * A test includes test/oracle_enter.h before an oracle's prototypes and
 * sources, and test/oracle_leave.h after them: between the two, `struct
 * RSCache` and those names mean this header's copies, so the oracle compiles
 * unchanged. Outside, a test hands an oracle `oracle_profile(&real)` (or
 * oracle_historical_pins(real)), and may set `.codec[]` on it to drive one
 * old codec.
 */

#include "rscache.h"
#include "dat2disk.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The old enum RSCache_Type, every slot in its old order. */
enum Oracle_Type
{
    ORACLE_TYPE_OBJ = 0,
    ORACLE_TYPE_NPC,
    ORACLE_TYPE_LOC,
    ORACLE_TYPE_SEQUENCE,
    ORACLE_TYPE_SPOTANIM,
    ORACLE_TYPE_IDK,
    ORACLE_TYPE_UNDERLAY,
    ORACLE_TYPE_OVERLAY,
    ORACLE_TYPE_ENUM,
    ORACLE_TYPE_STRUCT,
    ORACLE_TYPE_PARAM,
    ORACLE_TYPE_MAPELEMENT,
    ORACLE_TYPE_DBROW,
    ORACLE_TYPE_DBTABLE,
    ORACLE_TYPE_VARBIT,
    ORACLE_TYPE_VARPLAYER,
    ORACLE_TYPE_VARCLIENT,
    ORACLE_TYPE_VARCLIENT_STRING,
    ORACLE_TYPE_INV,
    ORACLE_TYPE_HITSPLAT,
    ORACLE_TYPE_HEALTHBAR,
    ORACLE_TYPE_COMPONENT,
    ORACLE_TYPE_MODEL,
    ORACLE_TYPE_FRAME,
    ORACLE_TYPE_FRAMEMAP,
    ORACLE_TYPE_ANIMAYA,
    ORACLE_TYPE_SPRITE,
    ORACLE_TYPE_FONT,
    ORACLE_TYPE_TEXTURE,
    ORACLE_TYPE_MAP_TERRAIN,
    ORACLE_TYPE_MAP_LOCS,
    ORACLE_TYPE_MAPSQUARES,
    ORACLE_TYPE_CLIENTSCRIPT,
    ORACLE_TYPE_WORLDMAP,
    ORACLE_TYPE_SOUND,
    ORACLE_TYPE_BAS,
    ORACLE_TYPE_COUNT,
};

#define ORACLE_GROUP_REVISION_UNKNOWN (-1)
#define ORACLE_CODEC_AUTO 0

/* The deleted codec ids, as they stood. */
#ifndef RSCACHE_CODEC_SEQUENCE_V1
#define RSCACHE_CODEC_SEQUENCE_V1 1
#define RSCACHE_CODEC_SEQUENCE_V2 2
#define RSCACHE_CODEC_SEQUENCE_V3 3
#define RSCACHE_CODEC_SEQUENCE_RS2_530 4
#define RSCACHE_CODEC_SEQUENCE_RS2_727 5
#endif
#ifndef RSCACHE_CODEC_OBJ_DEFAULT
#define RSCACHE_CODEC_OBJ_DEFAULT 1
#define RSCACHE_CODEC_OBJ_RS2_BUILD670 2
#define RSCACHE_CODEC_OBJ_RS2_530 3
#define RSCACHE_CODEC_OBJ_RS2_634 4
#endif
#ifndef RSCACHE_CODEC_BAS_RS2_U16
#define RSCACHE_CODEC_BAS_RS2_U16 1
#define RSCACHE_CODEC_BAS_RS2_727 2
#endif
#ifndef RSCACHE_NPC_ARCHIVE_REV_210
#define RSCACHE_NPC_ARCHIVE_REV_210 1493
#endif
#ifndef RSCACHE_CODEC_NPC_OSRS
#define RSCACHE_CODEC_NPC_OSRS 1
#define RSCACHE_CODEC_NPC_RS2 2
#define RSCACHE_CODEC_NPC_RS2_BUILD669 3
#endif
#ifndef RSCACHE_SEQUENCE_ARCHIVE_REV_220
/** Archive revision at which the frame-sound record split (game rev 220). */
#define RSCACHE_SEQUENCE_ARCHIVE_REV_220 1141
/** Archive revision at which the weight byte appeared (game rev 226). */
#define RSCACHE_SEQUENCE_ARCHIVE_REV_226 1268
#endif
#ifndef RSCACHE_CODEC_LOC_OSRS
#define RSCACHE_CODEC_LOC_OSRS 1
#define RSCACHE_CODEC_LOC_RS2 2
#define RSCACHE_CODEC_LOC_RS2_727 3
#define RSCACHE_CODEC_LOC_RS2_530 4
#endif

/* The old `struct RSCache`. */
struct RSCacheOracle
{
    int game;
    int epoch;
    int revision;
    uint32_t quirks;
    int32_t group_revision[ORACLE_TYPE_COUNT];
    int16_t codec[ORACLE_TYPE_COUNT];
    const struct RSCache_Rev* rev;
};

/** `p`'s identity with every group revision unknown and every codec on
 *  AUTO: what the old profile functions started from. */
static inline struct RSCacheOracle
oracle_profile(const struct RSCache* p)
{
    struct RSCacheOracle o;
    assert(p);
    memset(&o, 0, sizeof(o));
    o.game = p->game;
    o.epoch = p->epoch;
    o.revision = p->revision;
    o.quirks = p->quirks;
    o.rev = p->rev;
    for( int i = 0; i < ORACLE_TYPE_COUNT; i++ )
    {
        o.group_revision[i] = ORACLE_GROUP_REVISION_UNKNOWN;
        o.codec[i] = ORACLE_CODEC_AUTO;
    }
    return o;
}

/** `oracle_profile(p)` as a pointer to a compound literal (lives to the end
 *  of the enclosing block): for handing a real profile straight to an
 *  oracle function. */
#define ORACLE_OF(p) ((const struct RSCacheOracle*)(struct RSCacheOracle[1]){ oracle_profile(p) })

/* The old RSCache_RevisionAtLeastOsrs / Rs2: the declared game revision in
 * the threshold's lineage, else the group's archive revision against
 * `archive_rev_threshold`, else `default_when_unknown`. */
static inline bool
oracle_revision_at_least_in_game(
    const struct RSCacheOracle* cache,
    int type,
    int required_game,
    int game_rev,
    int32_t archive_rev_threshold,
    bool default_when_unknown)
{
    assert(cache);
    assert(type >= 0 && type < ORACLE_TYPE_COUNT);
    if( cache->game == required_game && cache->revision != RSCACHE_REVISION_UNKNOWN )
        return cache->revision >= game_rev;
    int32_t group_revision = cache->group_revision[type];
    if( group_revision != ORACLE_GROUP_REVISION_UNKNOWN &&
        archive_rev_threshold != ORACLE_GROUP_REVISION_UNKNOWN )
        return group_revision >= archive_rev_threshold;
    return default_when_unknown;
}

static inline bool
oracle_revision_at_least_osrs(
    const struct RSCacheOracle* cache,
    int type,
    int game_rev,
    int32_t archive_rev_threshold,
    bool default_when_unknown)
{
    return oracle_revision_at_least_in_game(
        cache, type, RSCACHE_GAME_OLDSCHOOL, game_rev, archive_rev_threshold,
        default_when_unknown);
}

static inline bool
oracle_revision_at_least_rs2(
    const struct RSCacheOracle* cache,
    int type,
    int game_rev,
    int32_t archive_rev_threshold,
    bool default_when_unknown)
{
    return oracle_revision_at_least_in_game(
        cache, type, RSCACHE_GAME_RS2, game_rev, archive_rev_threshold, default_when_unknown);
}

/* The old RSCache_CodecVersionOr: an explicit pin, else `derived`. */
static inline int
oracle_codec_version_or(
    const struct RSCacheOracle* cache,
    int type,
    int derived)
{
    assert(cache);
    assert(type >= 0 && type < ORACLE_TYPE_COUNT);
    int16_t explicit_version = cache->codec[type];
    return explicit_version == ORACLE_CODEC_AUTO ? derived : (int)explicit_version;
}

static inline bool
oracle_is_dat1(const struct RSCacheOracle* cache)
{
    return cache && cache->epoch == RSCACHE_EPOCH_DAT1;
}

static inline bool
oracle_is_osrs(const struct RSCacheOracle* cache)
{
    return cache && cache->game == RSCACHE_GAME_OLDSCHOOL;
}

static inline bool
oracle_is_rs2_dat2(const struct RSCacheOracle* cache)
{
    return cache && cache->game == RSCACHE_GAME_RS2 && cache->epoch == RSCACHE_EPOCH_DAT2;
}

static inline bool
oracle_has_quirk(
    const struct RSCacheOracle* cache,
    uint32_t quirk)
{
    return cache && (cache->quirks & quirk) != 0u;
}

/* RSCache_Dat2DiskProfile for oracle code: the disk's profile, as the old
 * layout. One per thread of control is enough for the oracles' use (a map
 * loc archive load reads it once). */
static inline const struct RSCacheOracle*
oracle_disk_profile(struct RSCache_Dat2Disk* disk)
{
    static struct RSCacheOracle held;
    const struct RSCache* profile = RSCache_Dat2DiskProfile(disk);
    if( !profile )
        return NULL;
    held = oracle_profile(profile);
    return &held;
}

/** `p`, as the old layout, with the obj / npc / loc / seq / bas pins its
 *  profile function used to set (the stock and quirk builds of a revision
 *  alike). The values are the deleted assignments, as they stood at the
 *  commit that removed them. */
static inline struct RSCacheOracle
oracle_historical_pins(struct RSCache real)
{
    struct RSCacheOracle p = oracle_profile(&real);
    if( p.epoch != RSCACHE_EPOCH_DAT2 )
        return p;
    if( p.game == RSCACHE_GAME_OLDSCHOOL )
    {
        if( p.revision == 184 )
            p.codec[ORACLE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V1;
        else if( p.revision >= 230 && p.revision <= 243 && p.revision != 240 )
            p.codec[ORACLE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V3;
        return p;
    }
    if( p.game != RSCACHE_GAME_RS2 )
        return p;
    if( p.revision == 530 || p.revision == 558 )
    {
        p.codec[ORACLE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2_530;
        p.codec[ORACLE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_530;
        p.codec[ORACLE_TYPE_SEQUENCE] = p.revision == 530 ? RSCACHE_CODEC_SEQUENCE_RS2_530
                                                          : RSCACHE_CODEC_SEQUENCE_RS2_727;
    }
    else if( p.revision == 634 || p.revision == 643 )
    {
        p.codec[ORACLE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2;
        p.codec[ORACLE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_634;
        p.codec[ORACLE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_RS2_727;
    }
    else if( p.revision == 727 )
    {
        p.codec[ORACLE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2_727;
        p.codec[ORACLE_TYPE_NPC] = RSCACHE_CODEC_NPC_RS2_BUILD669;
        p.codec[ORACLE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_BUILD670;
        p.codec[ORACLE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_RS2_727;
        p.codec[ORACLE_TYPE_BAS] = RSCACHE_CODEC_BAS_RS2_727;
    }
    return p;
}

#endif
