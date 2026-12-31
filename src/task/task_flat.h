#ifndef TASK_FLAT_H
#define TASK_FLAT_H

/*
 * FLAT: a structure with pointers in it, as one parcel. A sealed task makes the
 * structure its own way and flattens it; the owner opens it in one block of its
 * own memory, which one free releases. Every piece is 16-aligned in it.
 *
 *   static void
 *   put_model(struct TaskFlat* flat, void* to, void const* from)
 *   {
 *       struct Model* model = to;
 *       struct Model const* made = from;
 *       TaskFlat_Put(flat, &model->x, made->x, count * sizeof(*made->x));
 *   }
 *   parcel = TaskFlat_New(put_model, made, sizeof(*made));
 *   memory = malloc(TaskFlat_Bytes(parcel));
 *   model = TaskFlat_Open(parcel, memory);
 *
 * Uses: parcel.
 */

#include "task/task_parcel.h"

struct TaskFlat
{
    /* NULL: the first of the two passes, which only measures. */
    char* body;
    uint32_t bytes;
    /* Where the pointers are, from the body's start. */
    TaskOffset* pointers;
    int pointer_count;
};

/* `*place`, a pointer in what is being flattened, points to a copy of the
 * `bytes` at `from`; NULL stays NULL. Returns that copy, whose own pointers are
 * put the same way, or, while measuring, something of its shape. */
void*
TaskFlat_Put(
    struct TaskFlat* flat,
    void* place,
    void const* from,
    size_t bytes);

/* The same for a piece that is not copied but written in place: room for `bytes`,
 * not zeroed, or NULL while measuring. `place` NULL: what points into it is said
 * by TaskFlat_Point. */
void*
TaskFlat_Room(
    struct TaskFlat* flat,
    void* place,
    size_t bytes);

/* `*place` points into a piece already put, at `target`; both are ignored while
 * measuring. */
void
TaskFlat_Point(
    struct TaskFlat* flat,
    void* place,
    void* target);

/* `root` of `bytes`, and what `put` hangs on it. `put` runs twice, on the same
 * `from`, which is `root` and may be the head of something longer: `to` is the
 * copy whose pointers it is to put. */
struct TaskParcel*
TaskFlat_New(
    void (*put)(
        struct TaskFlat* flat,
        void* to,
        void const* from),
    void const* root,
    size_t bytes);

/* The memory it opens into, which its owner allocates. */
size_t
TaskFlat_Bytes(struct TaskParcel const* parcel);

/* The structure, at the start of `memory`, with everything it points to behind
 * it. Returns `memory`. */
void*
TaskFlat_Open(
    struct TaskParcel const* parcel,
    void* memory);

#endif
