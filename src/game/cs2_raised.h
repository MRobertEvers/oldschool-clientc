#ifndef SRC_GAME_CS2_RAISED_H
#define SRC_GAME_CS2_RAISED_H

/*
 * THE RAISED CLIENT SCRIPTS: a FIFO of records that own what they were raised
 * with -- the arguments, the event, the component -- until each is run.
 *
 * A script is a call (game/cs2_call.h). It is raised, not called, where it may
 * not run at once: from inside another script, which must end first, and from a
 * packet or an input pass, whose own work must. The one who drains the main
 * queue runs them (RS_CS2_RunRaised), between two tasks, in the order they were
 * raised; `after` places each among the tasks.
 *
 * One block of bytes: a record is written at the tail and dropped at the head,
 * and an empty list starts again at the front. A record moves when the block
 * grows, so nobody keeps a pointer into it.
 */

#include <stddef.h>
#include <stdint.h>

struct RS_CS2Raised
{
    uint8_t* bytes;
    size_t cap;
    size_t head;
    size_t tail;
    int count;
};

#endif
