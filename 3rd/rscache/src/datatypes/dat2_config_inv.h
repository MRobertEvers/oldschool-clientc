#ifndef RSCACHE_DATATYPES_DAT2_CONFIG_INV_H
#define RSCACHE_DATATYPES_DAT2_CONFIG_INV_H

#include "../rsbuffer.h"
#include "../rscache_presence.h"

#include <stdbool.h>

/**
 * An inventory type (config group 5): how many slots a container has.
 *
 * One record per inventory id — the player's own inventory, the bank, each shop,
 * equipment. Anything that has to know a container's size reads this: an inventory
 * update, a drag bounds check, "is it full".
 *
 * The format is the whole of it: `opcode 2` carrying a u16, then the terminator. That
 * is not an assumption — every one of the 920 records in cache.osrs230 is exactly the
 * four bytes `02 <u16> 00`, and brute-forcing the operand width over 0-4 across five
 * caches leaves exactly one possibility. No record in the corpus carries any other
 * opcode, and none carries a size of zero.
 */
/**
 * The fields an inv stream can state, for `RSCache_Dat2ConfigInv.present`. Keyed
 * by meaning, not opcode number.
 */
enum RSCache_Dat2ConfigInvField
{
    RSCACHE_INV_FIELD_SIZE = 0, /* 2 */
    RSCACHE_INV_FIELD_PARAMS,   /* 249 */
    RSCACHE_INV_FIELD_COUNT
};

struct RSCache_Dat2ConfigInv
{
    /** Which `RSCache_Dat2ConfigInvField`s the stream stated. The encoder writes
     *  exactly these; a field not stated keeps the client default below. */
    struct RSCache_Presence present;
    int id;
    /** Slot count. 0 when the record named none, which no cache record does. */
    int size;
    /** Opcode 249. Stated with zero entries is a real (if useless) record. */
    struct RSCache_Params params;
    /** Bytes consumed. Equal to the record size for a fully understood record. */
    int _consumed;
};

/** Decode from a cursor, so back-to-back records in one buffer can be walked. */
void
RSCache_Dat2ConfigInvDecode(
    struct RSCache_Dat2ConfigInv* entry,
    struct RSCache_Buffer* buffer);

/**
 * Handle one opcode, advancing `buffer`. True when consumed, false when unknown.
 *
 * The extension point: a server-side record that embeds this one calls this first
 * and handles only what comes back false. See `opcode_codec.h`.
 */
bool
RSCache_Dat2ConfigInvDecodeOp(
    struct RSCache_Dat2ConfigInv* entry,
    int opcode,
    struct RSCache_Buffer* buffer);

/** Decode one dat2 record and record `_consumed`. Stops on an unknown opcode rather
 *  than guessing its width, which leaves `_consumed` short — the signal the
 *  round-trip harness asserts on. */
void
RSCache_Dat2ConfigInvDecodeInplace(
    struct RSCache_Dat2ConfigInv* entry,
    const void* data,
    int data_size);

void
RSCache_Dat2ConfigInvFreeInplace(struct RSCache_Dat2ConfigInv* entry);

/** Writes exactly the fields `present` names. Byte-exact on every record in the
 *  corpus. Returns bytes written. */
uint32_t
RSCache_Dat2ConfigInvEncode(
    const struct RSCache_Dat2ConfigInv* entry,
    uint8_t* out,
    uint32_t out_capacity);

uint32_t
RSCache_Dat2ConfigInvEncodeBound(const struct RSCache_Dat2ConfigInv* entry);


struct RSCache;

/*
 * The profile entry points: the record in the form the profile's revision names
 * (`misc.inv`, src/forms/misc/param_record_forms.h). The param map's key
 * width is that form's: 3 bytes on every Jagex revision, 4 where the wide set
 * has `param` (osrs243_param, osrs243_loc_npc_obj_seq_varp_varbit_param) -- the form the
 * server's bodies use for every record. The entry points without a profile
 * above keep 3-byte keys.
 */

/** Decode one record (`data_size` 0: the empty record). Stops on an unknown
 *  opcode; a truncated record states nothing it could not finish. */
void
RSCache_Dat2ConfigInvDecodeProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigInv* entry,
    const void* data,
    int data_size);

/** One opcode whose code byte is read (the server record's delegation, as
 *  RSCache_Dat2ConfigInvDecodeOp), in the profile's form. */
bool
RSCache_Dat2ConfigInvDecodeOpProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigInv* entry,
    int opcode,
    struct RSCache_Buffer* buffer);

/** Encode in the profile's form. Returns bytes written; 0 when the form
 *  refuses the record (a param key it cannot state). */
uint32_t
RSCache_Dat2ConfigInvEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigInv* entry,
    uint8_t* out,
    uint32_t out_capacity);

/** Exactly the bytes RSCache_Dat2ConfigInvEncodeProfile writes for an
 *  accepted record (an upper bound for a refused one). */
uint32_t
RSCache_Dat2ConfigInvEncodeBoundProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigInv* entry);

#endif // RSCACHE_DATATYPES_DAT2_CONFIG_INV_H
