#ifndef COOP_FLAT_H
#define COOP_FLAT_H

/*
 * FLAT: a structure with pointers in it, as one parcel. A sealed task makes the
 * structure its own way and flattens it; the owner opens it in one block of its
 * own memory, which one free releases. Every piece is 16-aligned in it.
 *
 *   static void
 *   put_model(struct CoopFlat* flat, void* to, void const* from)
 *   {
 *       struct Model* model = to;
 *       struct Model const* made = from;
 *       CoopFlat_Put(flat, &model->x, made->x, count * sizeof(*made->x));
 *   }
 *   parcel = CoopFlat_New(put_model, made, sizeof(*made));
 *   memory = malloc(CoopFlat_Bytes(parcel));
 *   model = CoopFlat_Open(parcel, memory);
 *
 * Uses: parcel.
 */

#include "coop/coop_parcel.h"

struct CoopFlat
{
    /* NULL: the first of the two passes, which only measures. */
    char* body;
    uint32_t bytes;
    /* Where the pointers are, from the body's start. */
    CoopOffset* pointers;
    int pointer_count;
};

/* `*place`, a pointer in what is being flattened, points to a copy of the
 * `bytes` at `from`; NULL stays NULL. Returns that copy, whose own pointers are
 * put the same way, or, while measuring, something of its shape. */
void*
CoopFlat_Put(
    struct CoopFlat* flat,
    void* place,
    void const* from,
    size_t bytes);

/* `root` of `bytes`, and what `put` hangs on it. `put` runs twice, on the same
 * `from`: `to` is the copy whose pointers it is to put. */
struct CoopParcel*
CoopFlat_New(
    void (*put)(
        struct CoopFlat* flat,
        void* to,
        void const* from),
    void const* root,
    size_t bytes);

/* The memory it opens into, which its owner allocates. */
size_t
CoopFlat_Bytes(struct CoopParcel const* parcel);

/* The structure, at the start of `memory`, with everything it points to behind
 * it. Returns `memory`. */
void*
CoopFlat_Open(
    struct CoopParcel const* parcel,
    void* memory);

#endif
