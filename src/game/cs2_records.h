#ifndef SRC_GAME_CS2_RECORDS_H
#define SRC_GAME_CS2_RECORDS_H

/*
 * A FIFO OF RECORDS, each of its own size, in one block of bytes.
 *
 * What the client scripts leave behind is kept in these: the scripts they raise
 * (game/cs2_call.h) and the effects that leave the interface
 * (game/cs2_outbox.h). A record owns everything it says, so the block can be
 * handed over whole, to another owner or another thread.
 *
 * A record is written at the tail and dropped at the head; an empty list starts
 * again at the front, so a list that is drained every frame stops growing. A
 * record MOVES when the block grows: a pointer to one is good until the next
 * push.
 */

#include <stddef.h>
#include <stdint.h>

struct RS_CS2Records
{
    uint8_t* bytes;
    size_t cap;
    size_t head;
    size_t tail;
    int count;
};

/** A zeroed record of `size` bytes at the tail, 8-byte aligned. */
void*
RS_CS2Records_Push(
    struct RS_CS2Records* records,
    size_t size);

/** The oldest one. There must be one. */
void*
RS_CS2Records_Head(struct RS_CS2Records const* records);

/** Forget the oldest one. There must be one. */
void
RS_CS2Records_Drop(struct RS_CS2Records* records);

/** The `index`th from the oldest. */
void*
RS_CS2Records_At(
    struct RS_CS2Records const* records,
    int index);

/** The one after `record`, NULL after the last: a walk that costs one step each. */
void*
RS_CS2Records_Next(
    struct RS_CS2Records const* records,
    void const* record);

/** Forget them all and keep the block. */
void
RS_CS2Records_Clear(struct RS_CS2Records* records);

void
RS_CS2Records_Free(struct RS_CS2Records* records);

/** A copy with a block of its own, no larger than what is in it. */
struct RS_CS2Records
RS_CS2Records_Copy(struct RS_CS2Records const* records);

/** Do they hold the same bytes, record for record? */
int
RS_CS2Records_Equal(
    struct RS_CS2Records const* a,
    struct RS_CS2Records const* b);

#endif
