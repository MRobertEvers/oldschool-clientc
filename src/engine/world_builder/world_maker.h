#ifndef WORLD_MAKER_H
#define WORLD_MAKER_H

/*
 * A WorldBuilder with a World and a scene of its own, for a window that
 * somebody else will draw: it is told the window and what the library says of
 * the textures and the sequences, reads the records of the library it is
 * handed, and touches nothing else. Its region and its zones are taken from it
 * as bytes (world_wire_parts.h).
 */

#include "coop/kinds/coop_world.h"

struct CacheProvider;
struct ToriDraw_WireOut;
struct WorldBuilder;

/* The most ids of one kind a region or a zone names. */
#define WORLD_MAKER_IDS 16384
/* What most zones take, as bytes. */
#define WORLD_MAKER_OUT_BYTES ((size_t)256 * 1024)

struct WorldMaker;

struct WorldMaker*
WorldMaker_New(
    struct CoopParcel const* window,
    struct CoopParcel const* have);

/* Accepts NULL. */
void
WorldMaker_Free(void* maker);

/* The records are `provider`'s from here on. Before each use. */
struct WorldBuilder*
WorldMaker_Builder(
    struct WorldMaker* maker,
    struct CacheProvider* provider);

/* It, for what reads no record. */
struct WorldBuilder*
WorldMaker_BuilderOnly(struct WorldMaker* maker);

/* Scratch, for the task that is stepping: ids, and an empty stream. */
int*
WorldMaker_Ids(struct WorldMaker* maker);

struct ToriDraw_WireOut*
WorldMaker_Out(struct WorldMaker* maker);

/* What the library said of the window's locs (struct CacheLibraryHave). */
struct CoopParcel const*
WorldMaker_Have(struct WorldMaker const* maker);

#endif
