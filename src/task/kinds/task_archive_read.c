#include "task/kinds/task_archive_read.h"

#include "task/kinds/task_archive_bytes.h"

#include <assert.h>
#include <string.h>

struct TaskParcel*
TaskArchiveRead_In(
    uint64_t const* keys,
    int count)
{
    struct TaskArchiveReadIn head = { .count = count };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const in = TaskParcel_New(&layout);

    assert(keys);
    assert(count > 0);
    assert(count <= TASK_ASKS_MAX);
    memcpy(head.keys, keys, (size_t)count * sizeof(keys[0]));
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

enum ToriRS_TaskStep
TaskArchiveRead_Begin(struct TaskSealed* self)
{
    struct TaskArchiveReadIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskArchiveReadIn);

    for( int i = 0; i < in->count; i++ )
        TaskSealed_Ask(self, in->keys[i]);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskArchiveRead_Step(struct TaskSealed* self)
{
    struct TaskArchiveReadIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskArchiveReadIn);
    struct TaskArchiveReadState* const state = self->state;
    struct TaskAnswer const* answer;

    answer = &self->answers[state->at++];
    self->emit = answer->parcel ? TaskParcel_Hold((struct TaskParcel*)answer->parcel)
                                : TaskArchiveBytes_NewNothing(answer->status);
    return state->at < in->count ? TORIRS_STEP_MORE : TORIRS_STEP_DONE;
}
