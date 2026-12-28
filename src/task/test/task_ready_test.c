/* The list of the ready (task/task_ready.h) against a plain table, over random puts
 * and takes. */
#include "task/task_ready.h"

#include <stdio.h>

#define TASKS 64
#define TURNS 200000

struct Task
{
    int id;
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

/* The oldest of the ready younger than `age`, by looking at every task. */
static struct Task*
looked_for(uint64_t age)
{
    struct Task* best = NULL;

    for( int i = 0; i < TASKS; i++ )
        if( g_task[i].ready.listed && g_task[i].ready.age > age && (!best || g_task[i].ready.age < best->ready.age) )
            best = &g_task[i];
    return best;
}

static int
walk_is_right(void)
{
    uint64_t age = 0u;
    int n = 0;

    for( ;; )
    {
        struct TaskReady* const place = TaskReadyList_After(&g_list, age);
        struct Task* const want = looked_for(age);

        if( (place ? TASK_READY_OF(place, struct Task, ready) : NULL) != want )
            return 0;
        if( !place )
            break;
        if( place->next && place->next->prev != place )
            return 0;
        age = place->age;
        n++;
    }
    return n == g_list.count && (g_list.count > 0) == (g_list.oldest != NULL) &&
           (g_list.count > 0) == (g_list.youngest != NULL);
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
            TaskReadyList_Put(&g_list, &task->ready);
        }
        if( !walk_is_right() )
        {
            printf("task_ready_test: FAIL at turn %d\n", turn);
            return 1;
        }
    }
    printf("task_ready_test: OK, %d turns, %u given\n", TURNS, (unsigned)given);
    return 0;
}
