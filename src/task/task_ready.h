#ifndef TASK_READY_H
#define TASK_READY_H

/*
 * THE TASKS THAT CAN GO ON, oldest first: what a runner chooses from, whatever
 * else waits.
 *
 * A place (struct TaskReady) is a member of the task, of either kind. It has an age
 * from when the task was given to the runner to when it ends, and is in the list
 * while the task is ready: put in when it is given or woken, taken out when it waits
 * or ends. So nothing walks the ones that wait to find one that does not.
 *
 * The list is kept by age as places are put in, from its young end: tasks are given
 * in order, and what one answer wakes is mostly in order too.
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

struct TaskReady
{
    struct TaskReady* prev;
    struct TaskReady* next;
    /* The lower, the older; no two of one runner are equal. 0: given to none. */
    uint64_t age;
    int listed;
};

struct TaskReadyList
{
    struct TaskReady* oldest;
    struct TaskReady* youngest;
    int count;
};

/* The task `place` is the member `member` of. */
#define TASK_READY_OF(place, type, member) ((type*)(void*)((char*)(place)-offsetof(type, member)))

static inline void
TaskReadyList_Put(
    struct TaskReadyList* list,
    struct TaskReady* place)
{
    struct TaskReady* before;

    assert(list);
    assert(place);
    assert(!place->listed);
    assert(place->age != 0u);
    before = list->youngest;
    while( before && before->age > place->age )
        before = before->prev;
    assert(!before || before->age != place->age);
    place->prev = before;
    place->next = before ? before->next : list->oldest;
    if( place->next )
        place->next->prev = place;
    else
        list->youngest = place;
    if( before )
        before->next = place;
    else
        list->oldest = place;
    place->listed = 1;
    list->count++;
}

static inline void
TaskReadyList_Take(
    struct TaskReadyList* list,
    struct TaskReady* place)
{
    assert(list);
    assert(place);
    assert(place->listed);
    if( place->prev )
        place->prev->next = place->next;
    else
        list->oldest = place->next;
    if( place->next )
        place->next->prev = place->prev;
    else
        list->youngest = place->prev;
    place->prev = NULL;
    place->next = NULL;
    place->listed = 0;
    list->count--;
}

/* The oldest that is younger than `age`; NULL when there is none. */
static inline struct TaskReady*
TaskReadyList_After(
    struct TaskReadyList const* list,
    uint64_t age)
{
    struct TaskReady* place;

    assert(list);
    place = list->oldest;
    while( place && place->age <= age )
        place = place->next;
    return place;
}

#endif
