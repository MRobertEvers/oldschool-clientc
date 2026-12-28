/* A block's payload is where the header says, zeroed, copied or left alone. */
#include "coop/coop_wire.h"

#include "coop/test/coop_test.h"

#include <string.h>

int
main(void)
{
    static char const k_text[5] = "abcd";
    static char const k_nothing[64];
    struct CoopWire* wire = CoopWire_New((int)sizeof(k_nothing));

    CHECK(wire->size == (int)sizeof(k_nothing) && wire->what == 0 && wire->channel == 0, "its header");
    CHECK(memcmp(CoopWire_Payload(wire), k_nothing, sizeof(k_nothing)) == 0, "zeroed");
    CHECK((uintptr_t)CoopWire_Payload(wire) % 8u == 0u, "8-aligned");
    CoopWire_Free(wire);
    wire = CoopWire_NewCopy(k_text, (int)sizeof(k_text));
    CHECK(wire->size == 5 && memcmp(CoopWire_Payload(wire), k_text, sizeof(k_text)) == 0, "copied");
    CHECK(CoopWire_TotalSize(wire) == (int)sizeof(*wire) + 5, "all of it");
    CoopWire_Free(wire);
    wire = CoopWire_New(0);
    CHECK(wire->size == 0, "nothing behind it");
    CoopWire_Free(wire);
    wire = CoopWire_NewUninit((int)sizeof(*wire) + 9);
    CHECK(wire->size == 9, "as a script makes it");
    CoopWire_Free(wire);
    CoopWire_Free(NULL);
    return test_end("coop_wire");
}
