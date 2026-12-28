#include "coop/kinds/coop_archive_read.h"

#include "coop/kinds/coop_archive_bytes.h"

#include <assert.h>
#include <string.h>

struct CoopParcel*
CoopArchiveRead_In(
    uint64_t const* keys,
    int count)
{
    struct CoopArchiveReadIn head = { .count = count };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* const in = CoopParcel_New(&layout);

    assert(keys);
    assert(count > 0);
    assert(count <= COOP_ASKS_MAX);
    memcpy(head.keys, keys, (size_t)count * sizeof(keys[0]));
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

enum ToriRS_TaskStep
CoopArchiveRead_Begin(struct CoopSealed* self)
{
    struct CoopArchiveReadIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopArchiveReadIn);

    for( int i = 0; i < in->count; i++ )
        CoopSealed_Ask(self, in->keys[i]);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopArchiveRead_Step(struct CoopSealed* self)
{
    struct CoopArchiveReadIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopArchiveReadIn);
    struct CoopArchiveReadState* const state = self->state;
    struct CoopAnswer const* answer;

    answer = &self->answers[state->at++];
    self->emit = answer->parcel ? CoopParcel_Hold((struct CoopParcel*)answer->parcel)
                                : CoopArchiveBytes_NewNothing(answer->status);
    return state->at < in->count ? TORIRS_STEP_MORE : TORIRS_STEP_DONE;
}
