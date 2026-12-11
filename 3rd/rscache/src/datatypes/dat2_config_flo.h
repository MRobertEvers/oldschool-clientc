#ifndef RSCACHE_DATATYPES_DAT2_CONFIG_FLO_H
#define RSCACHE_DATATYPES_DAT2_CONFIG_FLO_H

#include "../rsbuffer.h"
#include "../rscache_presence.h"

#include <stdbool.h>

struct RSCache;

/*
 * Floor types. Two layouts (src/forms/misc/flo_forms.h): OldSchool/dat1
 * (underlay_osrs_v1, overlay_osrs_v1) and RS2 dat2 (underlay_rs2_v1,
 * overlay_rs2_v1), where overlay opcode 3 is a u16 texture rather than a bare
 * flag -- a conflict extra cases cannot express. The `...Profile` entry points
 * decode and encode with the forms the profile's revision table names; the
 * others decode and encode the OldSchool shape.
 */

/**
 * The fields an underlay stream can state, for `RSCache_Dat2ConfigUnderlay.present`.
 * RS2's flag opcodes 4 and 5 carry no payload: their presence is the value.
 */
enum RSCache_Dat2ConfigUnderlayField
{
    RSCACHE_UNDERLAY_FIELD_COLOUR = 0, /* 1 */
    RSCACHE_UNDERLAY_FIELD_RS2_TEXTURE, /* RS2 2 */
    RSCACHE_UNDERLAY_FIELD_RS2_SCALE,   /* RS2 3 */
    RSCACHE_UNDERLAY_FIELD_RS2_FLAG_4,  /* RS2 4, payload-free */
    RSCACHE_UNDERLAY_FIELD_RS2_FLAG_5,  /* RS2 5, payload-free */
};

/**
 * The fields an overlay stream can state, for `RSCache_Dat2ConfigOverlay.present`.
 *
 * Keyed by meaning: the texture is opcode 2 (u8) on OldSchool and RS2 and
 * opcode 3 (u16) on RS2, and both decode to TEXTURE; RS2_TEXTURE_U16 records
 * that it came as RS2's 3, so the RS2 encoder writes it back in that width.
 * RS2's flag opcodes 8, 10 and 12 carry no payload: their presence is the value.
 */
enum RSCache_Dat2ConfigOverlayField
{
    RSCACHE_OVERLAY_FIELD_COLOUR = 0,      /* 1 */
    RSCACHE_OVERLAY_FIELD_TEXTURE,         /* 2; RS2 3 */
    RSCACHE_OVERLAY_FIELD_FLOTYPE,         /* 3, OldSchool: a bare flag */
    RSCACHE_OVERLAY_FIELD_SHOW_UNDERLAY,   /* 5: clears hide_underlay */
    RSCACHE_OVERLAY_FIELD_FLOTYPE_NAME,    /* 6 */
    RSCACHE_OVERLAY_FIELD_BLEND_COLOUR,    /* 7 */
    RSCACHE_OVERLAY_FIELD_RS2_SCALE,       /* RS2 9 */
    RSCACHE_OVERLAY_FIELD_RS2_OPCODE_11,   /* RS2 11 */
    RSCACHE_OVERLAY_FIELD_RS2_WATER_COLOUR,     /* RS2 13 */
    RSCACHE_OVERLAY_FIELD_RS2_WATER_SCALE,      /* RS2 14 */
    RSCACHE_OVERLAY_FIELD_RS2_SECONDARY_TEXTURE, /* RS2 15 */
    RSCACHE_OVERLAY_FIELD_RS2_WATER_INTENSITY,  /* RS2 16 */
    RSCACHE_OVERLAY_FIELD_RS2_FLAG_8,           /* RS2 8, payload-free */
    RSCACHE_OVERLAY_FIELD_RS2_FLAG_10,          /* RS2 10, payload-free */
    RSCACHE_OVERLAY_FIELD_RS2_FLAG_12,          /* RS2 12, payload-free */
    RSCACHE_OVERLAY_FIELD_RS2_TEXTURE_U16,      /* TEXTURE came as RS2 3 (u16) */
};

struct RSCache_Dat2ConfigUnderlay
{
    /** RS2 only: opcode 2, a u16 texture id (-1 when the record said 65535). */
    int rs2_texture;
    /** RS2 only: opcode 3, already shifted left by 2 as the reference does. */
    int rs2_scale;
    int _id;
    int rgb_color;
    /** Which fields the stream stated (RSCACHE_UNDERLAY_FIELD_*). */
    struct RSCache_Presence present;
};

struct RSCache_Dat2ConfigOverlay
{
    /* RS2 (643) only. Carried under their opcode numbers where the meaning is not
     * established; water_* are named because the reference names them. */
    int rs2_scale;
    int rs2_opcode_11;
    int rs2_water_colour;
    int rs2_water_scale;
    int rs2_water_intensity;
    /** RS2 only: opcode 15, a u16 secondary texture id (-1 when the record said 65535). */
    int rs2_secondary_texture;
    int _id;

    int rgb_color;
    int texture;
    int secondary_rgb_color;
    bool hide_underlay;

    // Used in dat. Not used in dat2.
    bool flotype_overlay;
    char* flotype_name;
    /** Which fields the stream stated (RSCACHE_OVERLAY_FIELD_*). */
    struct RSCache_Presence present;
};

/** Encode an overlay record: exactly the OldSchool fields `present` states. The
 *  name field uses the newline terminator its decoder expects. The RS2 fields are
 *  decoded but this encoder cannot write them: a record stating one is refused
 *  (returns 0) rather than written without it. */
uint32_t
RSCache_Dat2ConfigOverlayEncode(
    const struct RSCache_Dat2ConfigOverlay* overlay,
    uint8_t* out,
    uint32_t out_capacity);

/** Encode an underlay record — opcode 1 when `present` states the colour (0 is a
 *  colour), else a bare terminator. A record stating an RS2 field is refused
 *  (returns 0): the OldSchool shape has no opcode for it. */
uint32_t
RSCache_Dat2ConfigUnderlayEncode(
    const struct RSCache_Dat2ConfigUnderlay* underlay,
    uint8_t* out,
    uint32_t out_capacity);

/**
 * Encode with the form the profile's revision table decodes with
 * (misc.overlay / misc.underlay): the OldSchool shape, or RS2's
 * (overlay_rs2_v1, underlay_rs2_v1), which writes every RS2 field back in
 * the opcode and width it came in. Returns bytes written, or 0 for a record
 * the layout cannot carry (a field it has no opcode for, a value past its
 * width, a scale that is not a multiple of 4, a u16 texture of 65535 -- the
 * spelling of "none"). `out_capacity` is at least the EncodeBound.
 */
uint32_t
RSCache_Dat2ConfigOverlayEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigOverlay* overlay,
    uint8_t* out,
    uint32_t out_capacity);

uint32_t
RSCache_Dat2ConfigUnderlayEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigUnderlay* underlay,
    uint8_t* out,
    uint32_t out_capacity);

struct RSCache_Dat2ConfigOverlay*
RSCache_Dat2ConfigOverlayNewDecode(
    char* buffer,
    int buffer_size);
/** Decode with the revision table's overlay form; returns bytes consumed
 *  (0 for a record that runs out before its terminator). *
 *  S1: the record may be uninitialised memory, so whatever it held is
 *  overwritten, not freed: FreeInplace a record before decoding into it
 *  again. Every pointer in it afterwards (flotype_name) is the decoder's,
 *  released by FreeInplace. */
int
RSCache_Dat2ConfigOverlayDecodeInplaceProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigOverlay* overlay,
    char* data,
    int data_size);

/** Decode with the revision table's underlay form. Returns bytes consumed:
 *  0 for a record that runs out before its terminator (D1), as the overlay
 *  decoders. */
int
RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigUnderlay* underlay,
    char* data,
    int data_size);

/** Whether RSCache_Dat2ConfigOverlayEncode (the OldSchool shape) writes this
 *  profile's overlays (misc.overlay_encode): false on RS2, whose texture is a
 *  u16 under opcode 3 that the OldSchool u8 opcode 2 cannot carry. RS2
 *  overlays are written with RSCache_Dat2ConfigOverlayEncodeProfile. */
bool
RSCache_Dat2ConfigOverlayHasEncoder(const struct RSCache* cache);

int
RSCache_Dat2ConfigOverlayDecodeInplace(
    struct RSCache_Dat2ConfigOverlay* overlay,
    char* buffer,
    int buffer_size);
void
RSCache_Dat2ConfigOverlayFree(struct RSCache_Dat2ConfigOverlay* overlay);
void
RSCache_Dat2ConfigOverlayFreeInplace(struct RSCache_Dat2ConfigOverlay* overlay);

struct RSCache_Dat2ConfigUnderlay*
RSCache_Dat2ConfigUnderlayNewDecode(
    char* buffer,
    int buffer_size);
/** As DecodeInplaceProfile with underlay_osrs_v1; returns bytes consumed. */
int
RSCache_Dat2ConfigUnderlayDecodeInplace(
    struct RSCache_Dat2ConfigUnderlay* underlay,
    char* buffer,
    int buffer_size);
void
RSCache_Dat2ConfigUnderlayFree(struct RSCache_Dat2ConfigUnderlay* underlay);
void
RSCache_Dat2ConfigUnderlayFreeInplace(struct RSCache_Dat2ConfigUnderlay* underlay);

/** Upper bounds on what the encoders above will write. */
uint32_t
RSCache_Dat2ConfigOverlayEncodeBound(const struct RSCache_Dat2ConfigOverlay* overlay);

uint32_t
RSCache_Dat2ConfigUnderlayEncodeBound(const struct RSCache_Dat2ConfigUnderlay* underlay);

#endif
