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

/* Frames of `pending` from `*now` for `us`; 1 once any frame said stuck. */
static int
run(
    struct AppWorldStuck* s,
    uint64_t* now,
    uint64_t us,
    int pending,
    int locked)
{
    int stuck = 0;
    uint64_t const end = *now + us;

    while( *now < end )
    {
        if( AppWorldStuck_Frame(s, *now, pending, locked) )
            stuck = 1;
        *now += FRAME_US;
    }
    return stuck;
}

int
main(void)
{
    struct AppWorldStuck s;
    uint64_t now = 1000000u;

    printf("TEST: a replace path that ends in time is never stuck\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 9u * 1000000u, 1, 0) == 0, "9 s pending said something");
    CHECK(run(&s, &now, 1000000u, 0, 0) == 0, "drawn said something");
    CHECK(run(&s, &now, 9u * 1000000u, 1, 0) == 0, "a new 9 s episode said something");

    printf("TEST: ten seconds pending is stuck\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 10u * 1000000u + 2u * FRAME_US, 1, 0) == 1, "10 s pending was not stuck");
    CHECK(s.pending_for_us >= 10u * 1000000u, "pending_for_us under 10 s");

    printf("TEST: time with no frame (a hidden tab) does not count\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 5u * 1000000u, 1, 0) == 0, "5 s said something");
    now += 60u * 1000000u; /* hidden a minute */
    CHECK(run(&s, &now, 4u * 1000000u, 1, 0) == 0, "the hidden minute counted");
    CHECK(run(&s, &now, 2u * 1000000u, 1, 0) == 1, "5 + 6 s visible was not stuck");

    printf("TEST: a frame-locked run is never stuck\n");
    memset(&s, 0, sizeof(s));
    CHECK(run(&s, &now, 30u * 1000000u, 1, 1) == 0, "frame-locked said something");

    printf("app_world_stuck_test: %s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
