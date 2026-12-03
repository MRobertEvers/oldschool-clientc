#include "app/app_world_stuck.h"

#include <assert.h>
#include <stddef.h>

enum AppWorldStuckAct
AppWorldStuck_Frame(
    struct AppWorldStuck* stuck,
    uint64_t now_us,
    int world_pending,
    int frame_locked)
{
    uint64_t const gap = stuck && stuck->last_us && now_us > stuck->last_us ? now_us - stuck->last_us : 0u;

    assert(stuck);
    stuck->last_us = now_us;
    if( frame_locked || !world_pending )
    {
        stuck->pending = 0;
        return APP_WORLD_STUCK_NONE;
    }
    if( !stuck->pending )
    {
        stuck->pending = 1;
        stuck->since_us = now_us;
        return APP_WORLD_STUCK_NONE;
    }
    /* Time no frame ran is not the player's time on a black view. */
    if( gap > APP_WORLD_STUCK_GAP_US )
        stuck->since_us += gap;
    if( now_us - stuck->since_us < APP_WORLD_STUCK_AFTER_US )
        return APP_WORLD_STUCK_NONE;
    /* Said, and counted from here again. */
    stuck->acted_after_us = now_us - stuck->since_us;
    stuck->since_us = now_us;
    if( stuck->recoveries < APP_WORLD_STUCK_RECOVERIES )
    {
        stuck->recoveries++;
        return APP_WORLD_STUCK_RECOVER;
    }
    stuck->reports++;
    return APP_WORLD_STUCK_REPORT;
}
