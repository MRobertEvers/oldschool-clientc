/* The list of the ready (task/task_ready.h) against a plain table, over random puts
 * and takes. */
#include "task/task_ready.h"

#include <stdio.h>

#define TASKS 64
#define TURNS 200000

struct Task
{
    int id;
    int barred;
    struct TaskReady ready;
};

static struct Task g_task[TASKS];
static struct TaskReadyList g_list;
static uint32_t g_seed = 1u;

static uint32_t
draw(uint32_t below)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 8) % below;
}

static int
may(
    void* user,
    struct TaskReady const* place)
{
    (void)user;
    return !TASK_READY_OF(place, struct Task, ready)->barred;
}

/* The oldest that may, by looking at every task. */
static struct Task*
looked_for(
    uint64_t skip,
    int any)
{
    struct Task* best = NULL;

    for( int i = 0; i < TASKS; i++ )
    {
        struct Task* const task = &g_task[i];

        if( task->ready.listed && !(skip >> task->ready.row & 1u) && (any || !task->barred) &&
            (!best || task->ready.age < best->ready.age) )
            best = task;
    }
    return best;
}

static int
is(
    struct TaskReady* place,
    struct Task* task)
{
    return (place ? TASK_READY_OF(place, struct Task, ready) : NULL) == task;
}

static int
list_is_right(void)
{
    uint64_t const skip = (uint64_t)draw(1u << 20) << draw(13);
    struct TaskReady const* place = NULL;
    int n = 0;

    while( (place = TaskReadyList_Each(&g_list, place)) )
    {
        if( !place->listed || (place->next && (place->next->prev != place || place->next->age <= place->age)) )
            return 0;
        n++;
    }
    return n == g_list.count && is(TaskReadyList_Oldest(&g_list, 0u, NULL, NULL), looked_for(0u, 1)) &&
           is(TaskReadyList_Oldest(&g_list, skip, NULL, NULL), looked_for(skip, 1)) &&
           is(TaskReadyList_Oldest(&g_list, skip, may, NULL), looked_for(skip, 0));
}

int
main(void)
{
    uint64_t given = 0u;

    for( int i = 0; i < TASKS; i++ )
        g_task[i].id = i;
    for( int turn = 0; turn < TURNS; turn++ )
    {
        struct Task* const task = &g_task[draw(TASKS)];

        task->barred = draw(3) == 0u;
        if( task->ready.listed )
        {
            TaskReadyList_Take(&g_list, &task->ready);
            /* Now and then it has ended, and another is given in its place. */
            if( draw(4) == 0u )
                task->ready.age = 0u;
        }
        else
        {
            if( task->ready.age == 0u )
                task->ready.age = ++given;
            TaskReadyList_Put(&g_list, &task->ready, (int)draw(TASK_READY_ROWS));
        }
        if( !list_is_right() )
        {
            printf("task_ready_test: FAIL at turn %d\n", turn);
            return 1;
        }
    }
    printf("task_ready_test: OK, %d turns, %u given\n", TURNS, (unsigned)given);
    return 0;
}
