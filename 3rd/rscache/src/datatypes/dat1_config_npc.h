#ifndef RSCACHE_DATATYPES_DAT1_CONFIG_NPC_H
#define RSCACHE_DATATYPES_DAT1_CONFIG_NPC_H

#include "../rsbuffer.h"

#include <stdbool.h>

struct RSCache_Dat1ConfigNpc
{
    char* name;
    char* desc;
    int size;
    int* models;
    int models_count;
    int* heads;
    int heads_count;
    int readyanim;
    int walkanim;
    int walkanim_b;
    int walkanim_r;
    int walkanim_l;
    bool animHasAlpha;
    int* recol_s;
    int* recol_d;
    int recol_count;
    char* op[5]; // Options 30-34; NULL when absent or spelled "hidden"
    int resizex;
    int resizey;
    int resizez;
    bool minimap;
    int vislevel;
    int resizeh;
    int resizev;
    bool alwaysontop;
    int headicon;
    int ambient;
    int contrast;
    /** NpcType.turnspeed (opcode 103), default 32; 0 = never turns. */
    int turnspeed;
    /** An op the stream spelled "hidden" (any case) is NULL in `op`, as the
     *  reference drops it; its spelling is kept here so the encoder writes
     *  back the bytes it read. NULL otherwise. */
    char* op_hidden[5];
};

/** Decode a single NPC from a buffer positioned at the start of an entry. Ownership is
 * transferred to the caller. NULL when the entry is malformed -- it runs out
 * before its terminating opcode 0 (or mid-payload), or names an opcode this layout does not
 * have (whose width cannot be guessed) -- with the buffer left where the
 * decode stopped. */
struct RSCache_Dat1ConfigNpc*
RSCache_Dat1ConfigNpcDecodeOne(struct RSCache_Buffer* buffer);

/**
 * Bring a zeroed allocation to this type's defaults.
 *
 * Nineteen fields here differ from zero, and every one of them is a value the
 * type also uses legitimately: `size` 1, the five anim ids at -1 where 0 is a
 * real sequence, `minimap` true, `resizeh`/`resizev` 128, `turnspeed` 32 where
 * 0 means "never turns". Zero-initialising instead would decode with no error
 * and give every NPC sequence 0, a 0-scale model and a frozen heading.
 */
void
RSCache_Dat1ConfigNpcInit(struct RSCache_Dat1ConfigNpc* npc);

/**
 * Handle one opcode, advancing `buffer` past its payload.
 *
 * False means "not mine", which ends the stream — the width of an unknown
 * opcode cannot be guessed. See `opcode_codec.h`.
 */
bool
RSCache_Dat1ConfigNpcDecodeOp(
    struct RSCache_Dat1ConfigNpc* npc,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags);

/** Release what the record owns, leaving the struct itself to the caller. */
void
RSCache_Dat1ConfigNpcFreeInplace(struct RSCache_Dat1ConfigNpc* npc);

void
RSCache_Dat1ConfigNpcFree(struct RSCache_Dat1ConfigNpc* npc);

/** Byte count needed to encode `npc`, including the trailing opcode 0. */
uint32_t
RSCache_Dat1ConfigNpcEncodeBound(const struct RSCache_Dat1ConfigNpc* npc);

/**
 * Encode one NPC record. Strings are newline-terminated. Only non-default fields
 * are written. Returns bytes written, or 0 on failure: `out_capacity` below
 * the bound, or a value the layout cannot carry (a count past 255, an id
 * outside a u16, a byte-wide field out of range).
 */
uint32_t
RSCache_Dat1ConfigNpcEncode(
    const struct RSCache_Dat1ConfigNpc* npc,
    uint8_t* out,
    uint32_t out_capacity);

#endif
