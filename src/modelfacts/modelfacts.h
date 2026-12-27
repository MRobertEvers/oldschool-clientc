#ifndef MODELFACTS_MODELFACTS_H
#define MODELFACTS_MODELFACTS_H

/*
 * ModelFacts: what a world build must know of a model to PLACE a loc, for
 * every model id of a cache, without the model: whether it has a vertex and a
 * face, and how high it stands. A scene's records, its painter entries and
 * the height of its tables are complete from these; the models themselves can
 * come later, zone by zone.
 *
 * Shape: ONE block, no pointers, three bytes an id (a cache of 63,000 models:
 * 189 KB). It fills as models are met -- whoever decodes one tells it -- and
 * is kept between runs as a derived record (asyncio.h TORIRS_IOK_DERIVED_*).
 * An id nobody has told it is UNKNOWN: never "absent", never "flat".
 *
 * Includes and links: ToriMem (the block is ToriMem_Assets'), nothing else.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MODELFACTS_MAGIC 0x3146444Du /* "MDF1" */
#define MODELFACTS_VERSION 1u

enum
{
    MODELFACTS_KNOWN = 1,
    MODELFACTS_VERTICES = 2, /* it has one at least */
    MODELFACTS_FACES = 4,
};

struct ModelFacts
{
    uint32_t magic;
    uint32_t version;
    uint32_t total_bytes; /* this block, the arrays included */
    uint32_t digest;      /* of the arrays, as last sealed (ModelFacts_Seal) */
    int32_t id_count;
    int32_t known_count;
    /* int16_t min_y[id_count]; uint8_t flags[id_count]; */
};

/* One model's: `min_y` is the least of its vertices' y (up is negative), as
 * decoded, before any loc's resize or offset. */
struct ModelFacts_Model
{
    uint8_t flags;
    int16_t min_y;
};

/* `id`'s facts, or flags 0: unknown (an id past the table is). `facts` may be
 * NULL: a table that was never made knows nothing. */
static inline struct ModelFacts_Model
ModelFacts_Get(
    struct ModelFacts const* facts,
    int id)
{
    struct ModelFacts_Model out = { 0, 0 };
    int16_t const* min_y;

    if( !facts || id < 0 || id >= facts->id_count )
        return out;
    min_y = (int16_t const*)(facts + 1);
    out.min_y = min_y[id];
    out.flags = ((uint8_t const*)(min_y + facts->id_count))[id];
    return out;
}

/* Tell the table a model. Makes it, or a larger one, when `id` needs it
 * (`*facts` moves). Telling the same again changes nothing. */
void
ModelFacts_Set(
    struct ModelFacts** facts,
    int id,
    bool has_vertices,
    bool has_faces,
    int min_y);

/* Room for ids [0, id_count) at once (a cache's reference table says how
 * many), so that the table never moves again. */
void
ModelFacts_Reserve(
    struct ModelFacts** facts,
    int id_count);

/* Make the block's digest true: before its bytes are kept. */
void
ModelFacts_Seal(struct ModelFacts* facts);

/* A table from kept bytes: a new block, or NULL when they do not read as a
 * whole sealed one of this version. */
struct ModelFacts*
ModelFacts_FromBytes(
    void const* bytes,
    size_t size);

/* `from`'s facts added to `*facts`, which keeps its own where both know. */
void
ModelFacts_Merge(
    struct ModelFacts** facts,
    struct ModelFacts const* from);

/* NULL accepted. */
void
ModelFacts_Free(struct ModelFacts* facts);

#endif
