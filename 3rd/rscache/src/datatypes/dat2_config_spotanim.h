#ifndef RSCACHE_DATATYPES_DAT2_CONFIG_SPOTANIM_H
#define RSCACHE_DATATYPES_DAT2_CONFIG_SPOTANIM_H

#include "../rscache_presence.h"
#include "../rscache_profile.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * Spotanim (graphical effect) config from the dat2 config group (kind 13).
 * Mirrors Runelite's SpotAnimLoader / the OSRS SpotAnimType format, whose
 * core opcodes match the dat1 SpotType.decode:
 *   1: model g2        2: animation/seq g2   3: model g4_1234 (rev237+)
 *   4: resizeh g2      5: resizev g2      6: rotation g2
 *   7: ambient g1      8: contrast g1
 *   40..49: recolor_to_find[code-40] g2   50..59: recolor_to_replace[code-50] g2
 *   60..69: retexture_to_find[code-60] g2 70..79: retexture_to_replace[code-70] g2
 *   0: terminator
 */
/** The dat1 spotanim's recolour slots (dat1_config_spotanim.h: opcodes 40..49
 *  and 50..59 index ten slots), and the capacity a decoded dat2 record's
 *  colour lists never fall below. NOT a bound on the dat2 lists: those are
 *  count-prefixed (a u8, so up to 255 pairs) and `RSCache_Dat2ConfigSpotanim`
 *  carries every pair the stream states. (The dat2 lists used to be arrays of
 *  this size and dropped every pair past it.) */
#define RSCACHE_SPOTANIM_COLOUR_SLOTS 16

/** The fields a spotanim stream can state, for `RSCache_Dat2ConfigSpotanim.present`. */
enum RSCache_Dat2ConfigSpotanimField
{
    RSCACHE_SPOTANIM_FIELD_MODEL = 0, /* 1 (u16) or 3 (u32) */
    RSCACHE_SPOTANIM_FIELD_ANIM,      /* 2 */
    RSCACHE_SPOTANIM_FIELD_RESIZEH,   /* 4 */
    RSCACHE_SPOTANIM_FIELD_RESIZEV,   /* 5 */
    RSCACHE_SPOTANIM_FIELD_ANGLE,     /* 6 */
    RSCACHE_SPOTANIM_FIELD_AMBIENT,   /* 7 */
    RSCACHE_SPOTANIM_FIELD_CONTRAST,  /* 8 */
    RSCACHE_SPOTANIM_FIELD_NAME,      /* OldSchool 9 */
    RSCACHE_SPOTANIM_FIELD_UNKNOWN10, /* 10 */
    RSCACHE_SPOTANIM_FIELD_TERRAIN,   /* RS2-727 9, 11..16 (spotanim_rs2_v1 only) */
    RSCACHE_SPOTANIM_FIELD_RECOL,     /* 40 */
    RSCACHE_SPOTANIM_FIELD_RETEX,     /* 41 */
    RSCACHE_SPOTANIM_FIELD_COUNT
};

struct RSCache_Dat2ConfigSpotanim
{
    /** Which `RSCache_Dat2ConfigSpotanimField`s the stream stated. The encoder
     *  writes exactly these. */
    struct RSCache_Presence present;
    int model;
    /** The opcode the model came in, 1 (u16) or 3 (u32), so a re-encode keeps
     *  its width; 0 for a record built by hand, which picks by revision. */
    int model_opcode;
    int anim; /* seq id, or -1 */
    int resizeh;
    int resizev;
    int angle;
    int ambient;
    int contrast;
    /** Opcode 10 — payload-free flag (present on some osrs239 records). */
    bool unknown10;
    /** RS2 terrain-conformance mode and magnitude (opcodes 9, 11..16).
     *  OldSchool has no equivalent field, so a cross-revision porter consumes
     *  and reports these but deliberately does not encode them into OSRS. */
    int terrain_mode;
    int terrain_height;
    /** The terrain opcode the record came in (9, 11..16; the last one when
     *  several), so spotanim_rs2_v1 re-encodes it; 0 for a record built by
     *  hand, which takes the shortest opcode that states mode and height. */
    int terrain_opcode;
    /** The recolour / retexture pairs, `recol_count` / `retex_count` of each:
     *  every pair the stream stated (a u8 count, so up to 255). A decoded
     *  record owns them (FreeInplace releases them), allocated for the count
     *  and never fewer than RSCACHE_SPOTANIM_COLOUR_SLOTS, so slots 0..15 of a
     *  decoded record are writable whatever its count; the count says which
     *  are the record's. NULL in a record that was only Init'ed. A record
     *  built by hand that states RECOL / RETEX with a positive count points
     *  these at that many ints, allocated with RSCACHE_MALLOC if FreeInplace
     *  is to release them; the encoder asserts they are there. */
    int* recol_s;
    int* recol_d;
    int* retex_s;
    int* retex_d;

    /** How many recolour / retexture pairs the record actually carried. The
     *  lists are count-prefixed on the wire, so the count is data, not derived. */
    int recol_count;
    int retex_count;

    /** Opcode 9 debug/content name, or NULL. Only some caches carry it. */
    char* name;

    /** Bytes consumed by the last decode; compare against the record size to
     *  detect misalignment. Zero if the decode bailed early. */
    int _consumed;
};

/* The layouts are forms (src/forms/misc/spotanim_forms.h): OldSchool
 * (spotanim_osrs_v1/v2) and RS2 727 (spotanim_rs2_v1: BigSmart opcodes 1/2,
 * terrain conformance 9/11..16). A revision table names its decoder in
 * `misc.spotanim` and its encoder in `misc.spotanim_encode`. */

struct RSCache_Dat2ConfigSpotanim*
RSCache_Dat2ConfigSpotanimNewDecode(int revision, char* data, int data_size);

/** Profile-aware decoder. Required for RS2 because a bare revision cannot
 * distinguish the RS2 and OldSchool lineages. */
struct RSCache_Dat2ConfigSpotanim*
RSCache_Dat2ConfigSpotanimNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int data_size);

/**
 * Encode a spotanim record (spotanim_osrs_v1: a record built by hand, with
 * model_opcode 0, writes its model with opcode 1 when the id fits a u16).
 *
 * Emits opcodes in ascending order, exactly the fields `present` names.
 *
 * Returns bytes written, or 0 if `out_capacity` is too small.
 */
uint32_t
RSCache_Dat2ConfigSpotanimEncode(
    const struct RSCache_Dat2ConfigSpotanim* spotanim,
    uint8_t* out,
    uint32_t out_capacity);

/** Like Encode, with the encoder `cache`'s revision table names
 *  (`misc.spotanim_encode`; spotanim_osrs_v2 writes a hand-built model id
 *  with opcode 3). */
uint32_t
RSCache_Dat2ConfigSpotanimEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigSpotanim* spotanim,
    uint8_t* out,
    uint32_t out_capacity);

/** Set the type's non-zero defaults on a record. */
void
RSCache_Dat2ConfigSpotanimInit(struct RSCache_Dat2ConfigSpotanim* spotanim);

/** Decode into a caller-owned record. `NewDecode` is this plus an allocation. *
 *  S1: the record may be uninitialised memory, so whatever it held is
 *  overwritten, not freed: FreeInplace a record before decoding into it
 *  again. Every pointer in it afterwards (name) is the decoder's,
 *  released by FreeInplace. */
void
RSCache_Dat2ConfigSpotanimDecodeInplace(
    struct RSCache_Dat2ConfigSpotanim* spotanim,
    const void* data,
    int data_size);

void
RSCache_Dat2ConfigSpotanimDecodeInplaceProfile(
    struct RSCache_Dat2ConfigSpotanim* spotanim,
    const struct RSCache* cache,
    const void* data,
    int data_size);

/** An upper bound on what `RSCache_Dat2ConfigSpotanimEncode` will write. */
uint32_t
RSCache_Dat2ConfigSpotanimEncodeBound(const struct RSCache_Dat2ConfigSpotanim* spotanim);

/** Release what the record owns (name, the colour lists), leaving the struct
 *  to the caller. */
void
RSCache_Dat2ConfigSpotanimFreeInplace(struct RSCache_Dat2ConfigSpotanim* spotanim);

void
RSCache_Dat2ConfigSpotanimFree(struct RSCache_Dat2ConfigSpotanim* spotanim);

#endif
