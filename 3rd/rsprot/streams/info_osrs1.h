#ifndef RSPROT_STREAMS_INFO_OSRS1_H
#define RSPROT_STREAMS_INFO_OSRS1_H

/*
 * PLAYER_INFO and NPC_INFO at osrs1, Old School's launch build (Feb 2013).
 *
 * The engine is 2007's, so the streams are the classic list shape the rs
 * family reads (info_rs.h): a local-player section, the tracked entries'
 * movement, the newcomers, then byte-aligned extended blocks queued in bit
 * order. What differs from the rs streams is every detail inside that shape,
 * read off the rev-1 client (LostCity's refactor, jagex3/client/Client.java
 * getPlayerPos* / getNpcPos*):
 *
 *  - the local teleport is level(2), x(7), EXTENDED(1), z(7), jump(1) -- the
 *    extended bit sits between the coordinates;
 *  - a new player is pid(11), dz(5), facing(3), dx(5), jump(1), extended(1);
 *    a new npc is slot(15), facing(3), dz(5), extended(1), jump(1), type(14),
 *    dx(5), with 32767 ending the list and 27 bits needed to start a record;
 *  - the player mask is one byte, 0x40 announcing a second; blocks are read
 *    in the order 0x4 chat, 0x2 appearance, 0x100 exact move, 0x20 face
 *    entity, 0x80 face coord, 0x10 anim, 0x200 spotanim, 0x400 hit2, 0x1 say,
 *    0x8 hit, each with its own byte transforms; the appearance arrives
 *    byte-reversed (gdata_alt1) behind a g1_alt3 length;
 *  - the npc mask is one byte: 0x80 hit, 0x4 face entity, 0x2 face coord,
 *    0x1 spotanim, 0x8 anim, 0x40 change type, 0x20 say, 0x10 hit2;
 *  - strings are 0-terminated jstrs and chat is OldSchool's Huffman.
 *
 * Both write the same RsprotInfoList ops as the rs readers, with the same
 * list-position contract for extended blocks (info_rs_internal.h), so the
 * classic entity executor applies them unchanged. The appearance op carries
 * the block in natural order (APPEARANCE_ENC_OS1 reads it).
 */

#include "rsprot_info.h"

#include <stdint.h>

/* Player mask bits, osrs1. */
#define OS1_PLAYER_MASK_SAY 0x1
#define OS1_PLAYER_MASK_APPEARANCE 0x2
#define OS1_PLAYER_MASK_CHAT 0x4
#define OS1_PLAYER_MASK_HIT 0x8
#define OS1_PLAYER_MASK_ANIM 0x10
#define OS1_PLAYER_MASK_FACE_ENTITY 0x20
#define OS1_PLAYER_MASK_BIG 0x40
#define OS1_PLAYER_MASK_FACE_COORD 0x80
#define OS1_PLAYER_MASK_EXACT_MOVE 0x100
#define OS1_PLAYER_MASK_SPOTANIM 0x200
#define OS1_PLAYER_MASK_HIT2 0x400

/* Npc mask bits, osrs1. */
#define OS1_NPC_MASK_SPOTANIM 0x1
#define OS1_NPC_MASK_FACE_COORD 0x2
#define OS1_NPC_MASK_FACE_ENTITY 0x4
#define OS1_NPC_MASK_ANIM 0x8
#define OS1_NPC_MASK_HIT2 0x10
#define OS1_NPC_MASK_SAY 0x20
#define OS1_NPC_MASK_CHANGE_TYPE 0x40
#define OS1_NPC_MASK_HIT 0x80

#define OS1_PLAYER_NEW_TERMINATOR 2047
#define OS1_NPC_NEW_TERMINATOR 32767

int
player_info_osrs1(
    uint8_t const* data,
    int len,
    RsprotInfoList* out);

int
npc_info_osrs1(
    uint8_t const* data,
    int len,
    RsprotInfoList* out);

#endif
