#ifndef TASK_READY_H
#define TASK_READY_H

/*
 * THE TASKS THAT CAN GO ON: what a runner chooses from, whatever else waits.
 *
 * A place (struct TaskReady) is a member of the task, of either kind. It has an age
 * from when the task was given to the runner to when it ends, and is in a list while
 * the task is ready: put in when it is given or woken, taken out when it waits or
 * ends. So nothing walks the ones that wait to find one that does not.
 *
 * The ready are kept in rows, one for each kind of unit that a task may go on with, so
 * that a kind there is no room for is passed over at once, however many ask for it. A
 * row is in order of age: tasks are given in order, and what one answer wakes is
 * mostly in order too, so a place is looked for from the young end.
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

/* Row 0 is for those that have not said what they go on with. */
#define TASK_READY_ROWS 33

struct TaskReady
{
    struct TaskReady* prev;
    struct TaskReady* next;
    /* The lower, the older; no two of one runner are equal. 0: given to none. */
    uint64_t age;
    int row;
    int listed;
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
};

/* The task `place` is the member `member` of. */
#define TASK_READY_OF(place, type, member) ((type*)(void*)((char*)(place)-offsetof(type, member)))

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

/*
 * The oldest of those that `may` go on now (NULL: all may), in the rows that are not in
 * `skip` (row r is bit r). NULL when there is none.
 */
static inline struct TaskReady*
TaskReadyList_Oldest(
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
        if( place && (!oldest || place->age < oldest->age) )
            oldest = place;
    }
    return oldest;
}

#endif
