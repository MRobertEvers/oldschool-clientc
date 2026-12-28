/* The map against a plain array, through growth, collisions and removals. */
#include "task/task_idmap.h"

#include "task/test/task_test.h"

#define IDS 4000

static int g_values[IDS];
static int g_there[IDS];

/* Ids that share their low bits, as packed ids do. */
static uint64_t
id_of(int i)
{
    return i % 2 ? (uint64_t)i << 40 : (uint64_t)i * 4096u;
}

int
main(void)
{
    struct TaskIdMap map = { 0 };
    uint32_t random = 1;
    int wrong = 0;
    int seen = 0;
    int there = 0;
    int at = 0;

    CHECK(TaskIdMap_Get(&map, 7) == NULL, "empty");
    for( int step = 0; step < 100000; step++ )
    {
        int const i = (int)((random = random * 1664525u + 1013904223u) >> 8) % IDS;

        if( g_there[i] )
            TaskIdMap_Remove(&map, id_of(i));
        else
            TaskIdMap_Put(&map, id_of(i), &g_values[i]);
        g_there[i] = !g_there[i];
        if( step % 1000 != 0 )
            continue;
        for( int k = 0; k < IDS; k++ )
            wrong += TaskIdMap_Get(&map, id_of(k)) != (g_there[k] ? &g_values[k] : NULL);
    }
    CHECK(wrong == 0, "every lookup is what was put and not removed");
    for( int k = 0; k < IDS; k++ )
        there += g_there[k];
    while( TaskIdMap_Each(&map, &at) )
        seen++;
    CHECK(seen == there && map.count == there, "each value once");
    TaskIdMap_Clear(&map);
    return test_end("task_idmap");
}
