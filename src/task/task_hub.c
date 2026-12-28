#include "task/task_hub.h"

#include <assert.h>
#include <string.h>

void
CoopHub_Init(
    struct CoopHub* hub,
    struct CoopSealedKind const* kinds,
    int kind_count,
    size_t room_here,
    size_t archive_here,
    struct CoopCarrier* carrier)
{
    assert(hub);
    assert(!carrier || carrier->workers < COOP_LOOPS_MAX);
    memset(hub, 0, sizeof(*hub));
    CoopLoop_Init(&hub->here, kinds, kind_count, archive_here);
    CoopDispatch_Init(&hub->dispatch, kinds, kind_count, room_here);
    CoopStore_Init(&hub->store);
    hub->carrier = carrier;
}

void
CoopHub_AddDesk(
    struct CoopHub* hub,
    struct CoopDesk* desk)
{
    assert(hub);
    assert(desk);
    assert(desk->owner >= 0);
    assert(desk->owner < COOP_OWNERS_MAX);
    assert(!hub->desks[desk->owner]);
    hub->desks[desk->owner] = desk;
}

static void
to_loop(
    struct CoopHub* hub,
    struct CoopMsg msg)
{
    if( msg.loop == 0 )
    {
        CoopLoop_Take(&hub->here, msg);
        return;
    }
    assert(hub->carrier);
    if( hub->lost[msg.loop] )
    {
        CoopParcel_Free(msg.parcel);
        return;
    }
    /* What somebody here still holds is copied; the rest is handed over. */
    if( msg.parcel && msg.parcel->holders > 1u )
    {
        struct CoopParcel* const mine = CoopParcel_Copy(msg.parcel);

        CoopParcel_Free(msg.parcel);
        msg.parcel = mine;
    }
    hub->used[msg.loop] = 1;
    hub->carrier->send(hub->carrier, msg);
}

static void
from_loop(
    struct CoopHub* hub,
    int loop,
    struct CoopMsg msg)
{
    if( msg.type == COOP_MSG_ASK )
        CoopStore_Ask(&hub->store, loop, msg);
    else if( msg.type == COOP_MSG_NEED || msg.type == COOP_MSG_LET_GO )
    {
        msg.loop = loop;
        CoopPort_Put(&hub->to_library, msg);
    }
    else
        CoopDispatch_FromLoop(&hub->dispatch, loop, msg);
}

/* What came from the workers; then, of one that died, its tasks again. In that
 * order: what it had finished is not done twice. */
int
CoopHub_Listen(struct CoopHub* hub)
{
    struct CoopMsg msg;
    int moved = 0;
    int dead[COOP_LOOPS_MAX];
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
        if( hub->lost[loop] || (dead[loop] && msg.type == COOP_MSG_ASK) )
            CoopParcel_Free(msg.parcel);
        else
            from_loop(hub, loop, msg);
        moved++;
    }
    for( int i = 1; i <= hub->carrier->workers; i++ )
    {
        if( !dead[i] )
            continue;
        hub->lost[i] = 1;
        CoopStore_LoopLost(&hub->store, i);
        CoopDispatch_Lost(&hub->dispatch, i);
        moved++;
    }
    return moved;
}

int
CoopHub_Turn(struct CoopHub* hub)
{
    struct CoopMsg msg;
    int moved = 0;
    int before;

    assert(hub);
    do
    {
        before = moved;
        for( int i = 0; i < COOP_OWNERS_MAX; i++ )
            while( hub->desks[i] && CoopPort_Take(&hub->desks[i]->out, &msg) )
            {
                CoopDispatch_FromOwner(&hub->dispatch, msg);
                moved++;
            }
        while( CoopPort_Take(&hub->here.out, &msg) )
        {
            from_loop(hub, 0, msg);
            moved++;
        }
        CoopDispatch_Assign(&hub->dispatch);
        while( CoopPort_Take(&hub->dispatch.to_loop, &msg) || CoopPort_Take(&hub->store.to_loop, &msg) )
        {
            to_loop(hub, msg);
            moved++;
        }
        while( CoopPort_Take(&hub->dispatch.to_owner, &msg) )
        {
            assert(hub->desks[msg.owner]);
            CoopDesk_Take(hub->desks[msg.owner], msg);
            moved++;
        }
    } while( moved != before );
    return moved;
}

void
CoopHub_Step(
    struct CoopHub* hub,
    struct CoopRun* run)
{
    assert(hub);
    CoopLoop_Step(&hub->here, run);
    (void)CoopHub_Turn(hub);
}

void
CoopHub_Have(
    struct CoopHub* hub,
    struct CoopMsg have)
{
    assert(hub);
    assert(have.type == COOP_MSG_HAVE);
    to_loop(hub, have);
}

void
CoopHub_Unshelve(
    struct CoopHub* hub,
    uint64_t key)
{
    assert(hub);
    CoopStore_Unshelve(&hub->store, key);
    for( int i = 0; i < COOP_LOOPS_MAX; i++ )
        if( i == 0 || hub->used[i] )
            to_loop(hub, (struct CoopMsg){ .type = COOP_MSG_FORGET, .loop = i, .key = key });
}

void
CoopHub_Forget(struct CoopHub* hub)
{
    assert(hub);
    for( int i = 0; i < COOP_LOOPS_MAX; i++ )
        if( i == 0 || hub->used[i] )
            to_loop(hub, (struct CoopMsg){ .type = COOP_MSG_FORGET, .loop = i });
}

void
CoopHub_Clear(struct CoopHub* hub)
{
    assert(hub);
    CoopLoop_Clear(&hub->here);
    CoopDispatch_Clear(&hub->dispatch);
    CoopStore_Clear(&hub->store);
    CoopPort_Clear(&hub->to_library);
    memset(hub, 0, sizeof(*hub));
}
