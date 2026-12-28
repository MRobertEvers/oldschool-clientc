#include "task/task_wire.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
/* The scripts on either side make and free blocks (torirs_worker.js,
 * platform_worker_web.js). */
#define FOR_SCRIPTS EMSCRIPTEN_KEEPALIVE
#else
#define FOR_SCRIPTS
#endif

_Static_assert(sizeof(struct CoopWire) % 8u == 0u, "the payload is 8-aligned");

FOR_SCRIPTS struct CoopWire*
CoopWire_NewUninit(int total_size)
{
    struct CoopWire* wire;

    assert(total_size >= (int)sizeof(*wire));
    wire = ToriMem_HandoverAlloc((size_t)total_size);
    assert(wire);
    memset(wire, 0, sizeof(*wire));
    wire->size = total_size - (int)sizeof(*wire);
    return wire;
}

struct CoopWire*
CoopWire_New(int payload_size)
{
    struct CoopWire* const wire = CoopWire_NewUninit((int)sizeof(*wire) + payload_size);

    memset(CoopWire_Payload(wire), 0, (size_t)payload_size);
    return wire;
}

struct CoopWire*
CoopWire_NewCopy(
    void const* bytes,
    int size)
{
    struct CoopWire* const wire = CoopWire_NewUninit((int)sizeof(*wire) + size);

    assert(bytes || size == 0);
    if( size > 0 )
        memcpy(CoopWire_Payload(wire), bytes, (size_t)size);
    return wire;
}

FOR_SCRIPTS void
CoopWire_Free(struct CoopWire* wire)
{
    if( !wire )
        return;
    assert(wire->size >= 0);
    ToriMem_HandoverFree(wire, (size_t)CoopWire_TotalSize(wire));
}
