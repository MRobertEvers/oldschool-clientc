/* The stuck-world watchdog's decision (app/app_world_stuck.h). */
#include "app/app_world_stuck.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, msg)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);                                 \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#define FRAME_US 16667u

/* Frames of `pending` from `*now` for `us`; the first act that is not NONE. */
static enum AppWorldStuckAct
run(
    struct AppWorldStuck* s,
    uint64_t* now,
    uint64_t us,
    int pending,
    int locked)
{
    enum AppWorldStuckAct first = APP_WORLD_STUCK_NONE;
    uint64_t const end = *now + us;

    while( *now < end )
    {
        enum AppWorldStuckAct act = AppWorldStuck_Frame(s, *now, pending, locked);
        if( act != APP_WORLD_STUCK_NONE && first == APP_WORLD_STUCK_NONE )
            first = act;
        *now += FRAME_US;
    }
    return first;
}

int
main(void)
{
    struct AppWorldStuck s;
    uint64_t now = 1000000u;

    printf("TEST: a replace path that ends in time is never stuck\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 9u * 1000000u, 1, 0) == APP_WORLD_STUCK_NONE, "9 s pending said something");
    CHECK(run(&s, &now, 1000000u, 0, 0) == APP_WORLD_STUCK_NONE, "drawn said something");
    CHECK(run(&s, &now, 9u * 1000000u, 1, 0) == APP_WORLD_STUCK_NONE, "a new 9 s episode said something");

    printf("TEST: ten seconds pending recovers, twice a session, then reports\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 10u * 1000000u + 2u * FRAME_US, 1, 0) == APP_WORLD_STUCK_RECOVER, "no recovery at 10 s");
    CHECK(s.recoveries == 1, "one recovery");
    CHECK(run(&s, &now, 9u * 1000000u, 1, 0) == APP_WORLD_STUCK_NONE, "said again inside 10 s");
    CHECK(run(&s, &now, 2u * 1000000u, 1, 0) == APP_WORLD_STUCK_RECOVER, "no second recovery");
    CHECK(run(&s, &now, 11u * 1000000u, 1, 0) == APP_WORLD_STUCK_REPORT, "a third episode recovered");
    CHECK(s.recoveries == APP_WORLD_STUCK_RECOVERIES && s.reports == 1, "recoveries/reports counted");

    printf("TEST: time with no frame (a hidden tab) does not count\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 5u * 1000000u, 1, 0) == APP_WORLD_STUCK_NONE, "5 s said something");
    now += 60u * 1000000u; /* hidden a minute */
    CHECK(run(&s, &now, 4u * 1000000u, 1, 0) == APP_WORLD_STUCK_NONE, "the hidden minute counted");
    CHECK(run(&s, &now, 2u * 1000000u, 1, 0) == APP_WORLD_STUCK_RECOVER, "5 + 6 s visible did not recover");

    printf("TEST: a frame-locked run is never stuck\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 30u * 1000000u, 1, 1) == APP_WORLD_STUCK_NONE, "frame-locked said something");

    printf("app_world_stuck_test: %s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
