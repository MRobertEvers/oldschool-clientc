#ifndef SRC_GAME_TEST_CS2_OUTBOX_TAKE_H
#define SRC_GAME_TEST_CS2_OUTBOX_TAKE_H

/* What a script left in the outbox, one at a time, for a test that has no App
 * to deliver it. */

#include "game/cs2_outbox.h"

#include <stdbool.h>
#include <string.h>

/** The oldest record, when it is of `kind`: its payload of `size` bytes is
 *  copied to `out` and it is dropped. False on an empty box or another kind. */
static inline bool
Cs2Outbox_TestTake(
    struct RS_CS2Records* outbox,
    enum RS_CS2OutKind kind,
    void* out,
    size_t size)
{
    struct RS_CS2Out const* record;

    if( outbox->count == 0 )
        return false;
    record = (struct RS_CS2Out const*)RS_CS2Records_Head(outbox);
    if( record->kind != (int)kind )
        return false;
    memcpy(out, RS_CS2_OutPayload(record, kind), size);
    RS_CS2Records_Drop(outbox);
    return true;
}

static inline bool
Cs2Outbox_TestTakeSend(
    struct RS_CS2Records* outbox,
    struct RS_CS2SocialSend* out)
{
    return Cs2Outbox_TestTake(outbox, RS_CS2_OUT_SEND, out, sizeof(*out));
}

#endif
