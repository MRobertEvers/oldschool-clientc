#include "app/app_world_stuck.h"

#include <assert.h>
#include <stddef.h>

int
AppWorldStuck_Frame(
    struct AppWorldStuck* stuck,
    uint64_t now_us,
    int world_pending,
    int frame_locked)
{
    uint64_t gap;

    assert(stuck);
    gap = stuck->last_us && now_us > stuck->last_us ? now_us - stuck->last_us : 0u;
    stuck->last_us = now_us;
    if( frame_locked || !world_pending )
    {
        stuck->pending = 0;
        return 0;
    }
    if( !stuck->pending )
    {
        stuck->pending = 1;
        stuck->since_us = now_us;
        return 0;
    }
    /* Time no frame ran is not the player's time on a black view. */
    if( gap > APP_WORLD_STUCK_GAP_US )
        stuck->since_us += gap;
    if( now_us - stuck->since_us < APP_WORLD_STUCK_AFTER_US )
        return 0;
    stuck->pending_for_us = now_us - stuck->since_us;
    return 1;
}
