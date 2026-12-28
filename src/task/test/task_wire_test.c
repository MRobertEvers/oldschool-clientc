/* A block's payload is where the header says, zeroed, copied or left alone. */
#include "task/task_wire.h"

#include "task/test/task_test.h"

#include <string.h>

int
main(void)
{
    static char const k_text[5] = "abcd";
    static char const k_nothing[64];
    struct TaskWire* wire = TaskWire_New((int)sizeof(k_nothing));

    CHECK(wire->size == (int)sizeof(k_nothing) && wire->what == 0 && wire->channel == 0, "its header");
    CHECK(memcmp(TaskWire_Payload(wire), k_nothing, sizeof(k_nothing)) == 0, "zeroed");
    CHECK((uintptr_t)TaskWire_Payload(wire) % 8u == 0u, "8-aligned");
    TaskWire_Free(wire);
    wire = TaskWire_NewCopy(k_text, (int)sizeof(k_text));
    CHECK(wire->size == 5 && memcmp(TaskWire_Payload(wire), k_text, sizeof(k_text)) == 0, "copied");
    CHECK(TaskWire_TotalSize(wire) == (int)sizeof(*wire) + 5, "all of it");
    TaskWire_Free(wire);
    wire = TaskWire_New(0);
    CHECK(wire->size == 0, "nothing behind it");
    TaskWire_Free(wire);
    wire = TaskWire_NewUninit((int)sizeof(*wire) + 9);
    CHECK(wire->size == 9, "as a script makes it");
    TaskWire_Free(wire);
    TaskWire_Free(NULL);
    return test_end("task_wire");
}
