/* It goes up, by microseconds. */
#include "task/task_clock.h"

#include "task/test/task_test.h"

#include <time.h>

int
main(void)
{
    struct timespec const nap = { 0, 2000000 };
    uint64_t const start = TaskClock_NowUs();
    uint64_t end;

    nanosleep(&nap, NULL);
    end = TaskClock_NowUs();
    CHECK(end >= start + 2000u, "2 ms are 2,000 at least");
    CHECK(end < start + 60000000u, "and not a minute");
    return test_end("task_clock");
}
