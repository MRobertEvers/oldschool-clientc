#ifndef TASK_READY_H
#define TASK_READY_H

/*
 * THE TASKS THAT CAN GO ON: what a runner chooses from, whatever else waits.
 *
 * A place (struct TaskReady) is a member of the task, of either kind: a queue's task
 * (asyncio.h) or a sealed one (coop/coop_loop.h). It has an age from when the task was
 * given to the runner to when it ends, and is in a list while the task is ready: put in when it is given or woken, taken out when it waits or
 * ends. So nothing walks the ones that wait to find one that does not.
 *
 * The ready are kept in rows, one for each kind of unit that a task may go on with, so
 * that a kind there is no room for is passed over at once, however many ask for it. A
 * row is in order of age: tasks are given in order, and what one answer wakes is
 * mostly in order too, so a place is looked for from the young end.
 *
 * Of a row that is `small_first` the one with the least left goes first, so that a small
 * one does not wait for a large one; and every other time the oldest, so that small ones,
 * however many come, do not keep a large one from its end.
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

/* Row 0 is for those that have not said what they go on with; the last, for those that
 * go first and are asked for nothing (task_trigger.h, waited for). */
#define TASK_READY_ROWS 33
#define TASK_READY_WAITED (TASK_READY_ROWS - 1)

struct TaskReady
{
    struct TaskReady* prev;
    struct TaskReady* next;
    /* The lower, the older; no two of one runner are equal. 0: given to none. */
    uint64_t age;
    int row;
    int listed;
    /* How much it has left to do, in a row that is `small_first`. */
    uint64_t left;
    /* The runner's own words on it (task_runner.h): the pump in which it last had a turn,
     * 0 for none; the pump in which its next unit was refused, in which it has no
     * other; and the pass in which it gave way of its own accord, likewise. */
    uint32_t turn;
    uint32_t spent_pump;
    long gave_way;
};

struct TaskReadyRow
{
    struct TaskReady* oldest;
    struct TaskReady* youngest;
};

struct TaskReadyList
{
    struct TaskReadyRow rows[TASK_READY_ROWS];
    int count;
    /* How many were ever given to its runner: the age of the last. */
    uint64_t given;
    /* The rows of which small ones go first (row r is bit r), and whose turn it is. */
    uint64_t small_first;
    int oldest_next;
};

/* The task `place` is the member `member` of. */
#define TASK_READY_OF(place, type, member) ((type*)(void*)((char*)(place)-offsetof(type, member)))

/* A task is given to the runner that chooses from `list`. */
static inline void
TaskReadyList_Give(
    struct TaskReadyList* list,
    struct TaskReady* place)
{
    assert(list);
    assert(place);
    assert(!place->listed);
    place->age = ++list->given;
}

static inline void
TaskReadyList_Put(
    struct TaskReadyList* list,
    struct TaskReady* place,
    int row)
{
    struct TaskReadyRow* in;
    struct TaskReady* before;

    assert(list);
    assert(place);
    assert(!place->listed);
    assert(place->age != 0u);
    assert(row >= 0);
    assert(row < TASK_READY_ROWS);
    in = &list->rows[row];
    before = in->youngest;
    while( before && before->age > place->age )
        before = before->prev;
    assert(!before || before->age != place->age);
    place->prev = before;
    place->next = before ? before->next : in->oldest;
    if( place->next )
        place->next->prev = place;
    else
        in->youngest = place;
    if( before )
        before->next = place;
    else
        in->oldest = place;
    place->row = row;
    place->listed = 1;
    list->count++;
}

static inline void
TaskReadyList_Take(
    struct TaskReadyList* list,
    struct TaskReady* place)
{
    struct TaskReadyRow* in;

    assert(list);
    assert(place);
    assert(place->listed);
    in = &list->rows[place->row];
    if( place->prev )
        place->prev->next = place->next;
    else
        in->oldest = place->next;
    if( place->next )
        place->next->prev = place->prev;
    else
        in->youngest = place->prev;
    place->prev = NULL;
    place->next = NULL;
    place->listed = 0;
    list->count--;
}

/* Every ready one, row by row: the one after `place` (NULL: the first), or NULL. */
static inline struct TaskReady*
TaskReadyList_Each(
    struct TaskReadyList const* list,
    struct TaskReady const* place)
{
    int row = 0;

    assert(list);
    if( place )
    {
        if( place->next )
            return place->next;
        row = place->row + 1;
    }
    for( ; row < TASK_READY_ROWS; row++ )
        if( list->rows[row].oldest )
            return list->rows[row].oldest;
    return NULL;
}

/* Of a row whose oldest that may is `place`, the one to go first. */
static inline struct TaskReady*
task_ready_least(
    struct TaskReady* place,
    int (*may)(
        void* user,
        struct TaskReady const* place),
    void* user)
{
    struct TaskReady* least = place;

    for( place = place->next; place; place = place->next )
        if( place->left < least->left && (!may || may(user, place)) )
            least = place;
    return least;
}

/*
 * The one to go next of those that `may` (NULL: all may), in the rows that are not in
 * `skip` (row r is bit r): the oldest of what each row offers. NULL when there is none.
 */
static inline struct TaskReady*
TaskReadyList_Next(
    struct TaskReadyList const* list,
    uint64_t skip,
    int (*may)(
        void* user,
        struct TaskReady const* place),
    void* user)
{
    struct TaskReady* oldest = NULL;

    assert(list);
    if( list->count == 0 )
        return NULL;
    for( int row = 0; row < TASK_READY_ROWS; row++ )
    {
        struct TaskReady* place;

        if( skip >> row & 1u )
            continue;
        place = list->rows[row].oldest;
        while( place && (!oldest || place->age < oldest->age) && may && !may(user, place) )
            place = place->next;
        if( place && (list->small_first >> row & 1u) && !list->oldest_next )
            place = task_ready_least(place, may, user);
        if( place && (!oldest || place->age < oldest->age) )
            oldest = place;
    }
    return oldest;
}

/* `place` is given a turn: whose is next of a row of which small ones go first. */
static inline void
TaskReadyList_Turn(
    struct TaskReadyList* list,
    struct TaskReady const* place)
{
    assert(list);
    assert(place);
    if( list->small_first >> place->row & 1u )
        list->oldest_next = !list->oldest_next;
}

#endif
