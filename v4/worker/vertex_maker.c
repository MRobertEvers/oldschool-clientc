#include "worker/vertex_maker.h"

#include <assert.h>

/* The platform's table, set once before the thread starts and only read from then on. */
static struct VertexMaker const* g_makers;
static int g_count;

void
VertexMakers_SetTable(
    struct VertexMaker const* makers,
    int count)
{
    assert(makers);
    assert(count > 0);
    g_makers = makers;
    g_count = count;
}

struct VertexMaker const*
VertexMaker_GetByNumber(int number)
{
    assert(g_makers && "the platform has set them");
    assert(number > 0);
    assert(number < g_count);
    return &g_makers[number];
}
