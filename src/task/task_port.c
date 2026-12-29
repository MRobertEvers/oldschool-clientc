#include "task/task_port.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

void
TaskPort_Put(
    struct TaskPort* port,
    struct TaskMsg msg)
{
    assert(port);
    assert(msg.type != 0);
    if( port->first + port->count == port->capacity )
    {
        /* Half of it already taken: move down. Otherwise grow. Either way a
         * message is moved a bounded number of times. */
        if( port->first > port->count )
        {
            memmove(port->items, port->items + port->first, (size_t)port->count * sizeof(*port->items));
            port->first = 0;
        }
        else
        {
            port->capacity = port->capacity ? port->capacity * 2 : 16;
            port->items =
                ToriMem_Realloc(ToriMem_Assets(), port->items, (size_t)port->capacity * sizeof(*port->items));
            assert(port->items);
        }
    }
    port->items[port->first + port->count++] = msg;
}

int
TaskPort_Take(
    struct TaskPort* port,
    struct TaskMsg* msg)
{
    assert(port);
    assert(msg);
    if( port->count == 0 )
        return 0;
    *msg = port->items[port->first++];
    if( --port->count == 0 )
        port->first = 0;
    return 1;
}

void
TaskPort_Clear(struct TaskPort* port)
{
    struct TaskMsg msg;

    assert(port);
    while( TaskPort_Take(port, &msg) )
        TaskParcel_Free(msg.parcel);
    ToriMem_Free(ToriMem_Assets(), port->items);
    memset(port, 0, sizeof(*port));
}
