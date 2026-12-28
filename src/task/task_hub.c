#include "task/task_hub.h"

#include <assert.h>
#include <string.h>

void
TaskHub_Init(
    struct TaskHub* hub,
    struct TaskSealedKind const* kinds,
    int kind_count,
    size_t room_here,
    size_t archive_here,
    struct TaskCarrier* carrier)
{
    assert(hub);
    assert(!carrier || carrier->workers < TASK_LOOPS_MAX);
    memset(hub, 0, sizeof(*hub));
    TaskLoop_Init(&hub->here, kinds, kind_count, archive_here);
    TaskDispatch_Init(&hub->dispatch, kinds, kind_count, room_here);
    TaskStore_Init(&hub->store);
    hub->carrier = carrier;
}

void
TaskHub_AddDesk(
    struct TaskHub* hub,
    struct TaskDesk* desk)
{
    assert(hub);
    assert(desk);
    assert(desk->owner >= 0);
    assert(desk->owner < TASK_OWNERS_MAX);
    assert(!hub->desks[desk->owner]);
    hub->desks[desk->owner] = desk;
}

static void
to_loop(
    struct TaskHub* hub,
    struct TaskMsg msg)
{
    if( msg.loop == 0 )
    {
        TaskLoop_Take(&hub->here, msg);
        return;
    }
    assert(hub->carrier);
    if( hub->lost[msg.loop] )
    {
        TaskParcel_Free(msg.parcel);
        return;
    }
    /* What somebody here still holds is copied; the rest is handed over. */
    if( msg.parcel && msg.parcel->holders > 1u )
    {
        struct TaskParcel* const mine = TaskParcel_Copy(msg.parcel);

        TaskParcel_Free(msg.parcel);
        msg.parcel = mine;
    }
    hub->used[msg.loop] = 1;
    hub->carrier->send(hub->carrier, msg);
}

static void
from_loop(
    struct TaskHub* hub,
    int loop,
    struct TaskMsg msg)
{
    if( msg.type == TASK_MSG_ASK )
        TaskStore_Ask(&hub->store, loop, msg);
    else if( msg.type == TASK_MSG_NEED || msg.type == TASK_MSG_LET_GO )
    {
        msg.loop = loop;
        TaskPort_Put(&hub->to_library, msg);
    }
    else
        TaskDispatch_FromLoop(&hub->dispatch, loop, msg);
}

/* What came from the workers; then, of one that died, its tasks again. In that
 * order: what it had finished is not done twice. */
int
TaskHub_Listen(struct TaskHub* hub)
{
    struct TaskMsg msg;
    int moved = 0;
    int dead[TASK_LOOPS_MAX];
    int loop;

    assert(hub);
    if( !hub->carrier )
        return 0;
    for( int i = 1; i <= hub->carrier->workers; i++ )
        dead[i] = !hub->lost[i] && !hub->carrier->alive(hub->carrier, i);
    while( hub->carrier->take(hub->carrier, &loop, &msg) )
    {
        assert(loop >= 1);
        assert(loop <= hub->carrier->workers);
        /* The keys a dead one asked for are for nobody. */
        if( hub->lost[loop] || (dead[loop] && msg.type == TASK_MSG_ASK) )
            TaskParcel_Free(msg.parcel);
        else
            from_loop(hub, loop, msg);
        moved++;
    }
    for( int i = 1; i <= hub->carrier->workers; i++ )
    {
        if( !dead[i] )
            continue;
        hub->lost[i] = 1;
        TaskStore_LoopLost(&hub->store, i);
        TaskDispatch_Lost(&hub->dispatch, i);
        moved++;
    }
    return moved;
}

int
TaskHub_Turn(struct TaskHub* hub)
{
    struct TaskMsg msg;
    int moved = 0;
    int before;

    assert(hub);
    do
    {
        before = moved;
        for( int i = 0; i < TASK_OWNERS_MAX; i++ )
            while( hub->desks[i] && TaskPort_Take(&hub->desks[i]->out, &msg) )
            {
                TaskDispatch_FromOwner(&hub->dispatch, msg);
                moved++;
            }
        while( TaskPort_Take(&hub->here.out, &msg) )
        {
            from_loop(hub, 0, msg);
            moved++;
        }
        TaskDispatch_Assign(&hub->dispatch);
        while( TaskPort_Take(&hub->dispatch.to_loop, &msg) || TaskPort_Take(&hub->store.to_loop, &msg) )
        {
            to_loop(hub, msg);
            moved++;
        }
        while( TaskPort_Take(&hub->dispatch.to_owner, &msg) )
        {
            assert(hub->desks[msg.owner]);
            TaskDesk_Take(hub->desks[msg.owner], msg);
            moved++;
        }
    } while( moved != before );
    return moved;
}

void
TaskHub_Step(
    struct TaskHub* hub,
    struct TaskRun* run)
{
    assert(hub);
    TaskLoop_Step(&hub->here, run);
    (void)TaskHub_Turn(hub);
}

void
TaskHub_Have(
    struct TaskHub* hub,
    struct TaskMsg have)
{
    assert(hub);
    assert(have.type == TASK_MSG_HAVE);
    to_loop(hub, have);
}

void
TaskHub_Unshelve(
    struct TaskHub* hub,
    uint64_t key)
{
    assert(hub);
    TaskStore_Unshelve(&hub->store, key);
    for( int i = 0; i < TASK_LOOPS_MAX; i++ )
        if( i == 0 || hub->used[i] )
            to_loop(hub, (struct TaskMsg){ .type = TASK_MSG_FORGET, .loop = i, .key = key });
}

void
TaskHub_Forget(struct TaskHub* hub)
{
    assert(hub);
    for( int i = 0; i < TASK_LOOPS_MAX; i++ )
        if( i == 0 || hub->used[i] )
            to_loop(hub, (struct TaskMsg){ .type = TASK_MSG_FORGET, .loop = i });
}

void
TaskHub_Clear(struct TaskHub* hub)
{
    assert(hub);
    TaskLoop_Clear(&hub->here);
    TaskDispatch_Clear(&hub->dispatch);
    TaskStore_Clear(&hub->store);
    TaskPort_Clear(&hub->to_library);
    memset(hub, 0, sizeof(*hub));
}
