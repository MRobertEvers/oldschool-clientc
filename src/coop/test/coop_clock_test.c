/* It goes up, by microseconds. */
#include "coop/coop_clock.h"

#include "coop/test/coop_test.h"

#include <time.h>

int
main(void)
{
    struct timespec const nap = { 0, 2000000 };
    uint64_t const start = CoopClock_NowUs();
    uint64_t end;

    nanosleep(&nap, NULL);
    end = CoopClock_NowUs();
    CHECK(end >= start + 2000u, "2 ms are 2,000 at least");
    CHECK(end < start + 60000000u, "and not a minute");
    return test_end("coop_clock");
}
