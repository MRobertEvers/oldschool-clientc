#ifndef COOP_CLOCK_H
#define COOP_CLOCK_H

/*
 * CLOCK: microseconds that only go up, on whatever thread asks: what a loop's
 * slice is measured by. No sealed task sees it. Uses: nothing.
 */

#include <stdint.h>

uint64_t
CoopClock_NowUs(void);

#endif
