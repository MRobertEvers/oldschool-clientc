/*
 * Which scripts are due, without running one: `make -C v4 test-duelisteners_alone`. The interface
 * is empty here, so only what needs no component is looked at; scripts_test has the listeners of a
 * real one.
 */
#include "duelisteners/due_listeners.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    SCRIPT_TILE = 100,
    SCRIPT_NPC = 101
};

static struct Interface* g_interface;
static struct RS_CS2Host* g_host;

static void
gives_scripts_in_order_and_once(void)
{
    struct DueListeners* const d = DueListeners_New(g_interface, g_host);
    struct RS_ClientOpContext tile = { .kind = RS_CLIENTOP_TILE, .coord = 3222 << 14 | 3218 };
    struct RS_ClientOpContext const npc = { .kind = RS_CLIENTOP_NPC };
    struct RS_CS2Call call;

    CHECK(!DueListeners_AddChanged(d));
    DueListeners_AddScript(d, SCRIPT_TILE, &tile);
    DueListeners_AddScript(d, SCRIPT_NPC, &npc);
    DueListeners_AddScript(d, SCRIPT_TILE, &tile); /* about the same tile: once */
    DueListeners_AddScript(d, SCRIPT_NPC, &npc);   /* about an npc: as often as it is added */
    tile.coord++;
    DueListeners_AddScript(d, SCRIPT_TILE, &tile);
    CHECK(DueListeners_AddChanged(d));

    CHECK(DueListeners_TakeCall(d, &call));
    CHECK(call.script_id == SCRIPT_TILE && call.component_id == -1 && call.count == 0);
    CHECK(call.subject->kind == RS_CLIENTOP_TILE && call.subject->coord == tile.coord - 1);
    CHECK(DueListeners_TakeCall(d, &call) && call.script_id == SCRIPT_NPC);
    CHECK(DueListeners_TakeCall(d, &call) && call.script_id == SCRIPT_NPC);
    CHECK(DueListeners_TakeCall(d, &call) && call.subject->coord == tile.coord);
    CHECK(!DueListeners_TakeCall(d, &call));
    CHECK(!DueListeners_AddChanged(d));

    DueListeners_AddScript(d, SCRIPT_NPC, &npc);
    DueListeners_Clear(d);
    CHECK(!DueListeners_TakeCall(d, &call));
    DueListeners_Free(d);
}

static void
takes_the_marks_of_what_changed(void)
{
    struct DueListeners* const d = DueListeners_New(g_interface, g_host);
    struct RS_CS2Call call;

    g_host->var_transmit_dirty = 1;
    g_host->chat_transmit_dirty = 1;
    CHECK(DueListeners_AddChanged(d)); /* the varps' listeners are to be looked at */
    CHECK(!g_host->var_transmit_dirty && !g_host->chat_transmit_dirty);
    CHECK(!DueListeners_TakeCall(d, &call)); /* there are none */
    CHECK(!DueListeners_AddChanged(d));
    DueListeners_Free(d);
}

static void
has_no_operation_that_nobody_chose(void)
{
    struct DueListeners* const d = DueListeners_New(g_interface, g_host);
    struct DueOperation operation;

    CHECK(!DueListeners_TakeOperation(d, &operation));
    DueListeners_Free(d);
}

int
main(void)
{
    g_interface = Interface_New(765, 503);
    g_host = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*g_host));
    CHECK(g_host);
    gives_scripts_in_order_and_once();
    takes_the_marks_of_what_changed();
    has_no_operation_that_nobody_chose();
    ToriMem_Free(ToriMem_Script(), g_host);
    Interface_Free(g_interface);
    printf("duelisteners_alone: PASS\n");
    return 0;
}
