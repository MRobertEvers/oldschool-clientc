/*
 * The script debugger's "Debug-" menu rows. See app/app_script_debug.h and
 * docs/SCRIPT_DEBUGGER.md §6.
 */

#include "app/app_internal.h"
#include "app/app_script_debug.h"
#include "engine/world_builder/scenery_element.h"
#include "log/torirs_log.h"
#include "net/torirs_control.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Rows for at most this many entities: a right click on a crowd offers the
 * debugger for the first few, not a second menu's worth of rows. */
#define SCRIPT_DEBUG_ENTITIES_MAX 3

void
App_ScriptDebugReset(struct App* app)
{
    assert(app);
    app->script_debug.flags = 0;
    app->script_debug.zone_count = 0;
}

void
App_ScriptDebugState(
    struct App* app,
    struct TorirsControlFrame const* frame)
{
    struct AppScriptDebug* sd;
    int n;

    assert(app);
    assert(frame);
    sd = &app->script_debug;
    if( frame->length < 8 )
    {
        TORIRS_ERR("control: DEBUG_STATE of %d bytes -- dropped\n", frame->length);
        return;
    }
    n = (int)torirs_control_get_u32(frame->payload + 4);
    if( n < 0 || n > TORIRS_CONTROL_DEBUG_ZONES_MAX || frame->length != 8 + 4 * n )
    {
        TORIRS_ERR("control: DEBUG_STATE says %d zones in %d bytes -- dropped\n", n, frame->length);
        return;
    }
    if( !sd->flags && torirs_control_get_u32(frame->payload) )
        TORIRS_LOG("script debugger: this server offers it; right-click for the Debug- rows\n");
    sd->flags = torirs_control_get_u32(frame->payload);
    sd->zone_count = n;
    for( int i = 0; i < n; i++ )
        sd->zones[i] = torirs_control_get_u32(frame->payload + 8 + 4 * i);
}

int
App_ScriptDebugHalted(
    struct App const* app,
    int x,
    int z,
    int level)
{
    uint32_t const want = torirs_control_debug_zone_pack(x, z, level);

    assert(app);
    if( app->script_debug.flags & TORIRS_CONTROL_DEBUG_WORLD_HALTED )
        return 1;
    for( int i = 0; i < app->script_debug.zone_count; i++ )
        if( app->script_debug.zones[i] == want )
            return 1;
    return 0;
}

static void
add_row(
    struct UIMinimenu* menu,
    char const* label,
    char const* subject,
    int action,
    struct UIMinimenuPick pick)
{
    char text[UITREE_MINIMENU_OPTION_LEN];

    if( subject && subject[0] )
        snprintf(text, sizeof(text), "%s @whi@%s", label, subject);
    else
        snprintf(text, sizeof(text), "%s", label);
    UIMinimenu_AddOption(menu, text, RS_MINIMENU_ACTION_SCRIPT_DEBUG, action, pick);
}

/* The absolute tile and level of a pick; 0 when it names none the server
 * can find (a deck view's tile, an entity that is gone). */
static int
pick_tile(
    struct App* app,
    struct UIMinimenuPick const* pick,
    int* x,
    int* z,
    int* level)
{
    struct World* world = app->world;
    struct WorldEntity_Player* self = World_PlayerGetByServerPid(world, world->local_pid);

    if( pick->view_id != 0 )
        return 0;
    *level = self ? self->grid_position.level : 0;
    if( pick->kind == UI_MINIMENU_PICK_TERRAIN )
    {
        if( pick->secondary_id < 0 )
            return 0;
        *x = world->_base_tile_x + pick->secondary_id;
        *z = world->_base_tile_z + pick->tertiary_id;
        return 1;
    }
    if( pick->kind == UI_MINIMENU_PICK_SCENERY )
    {
        *x = world->_base_tile_x + pick->tertiary_id;
        *z = world->_base_tile_z + pick->quaternary_id;
        return 1;
    }
    if( pick->kind == UI_MINIMENU_PICK_NPC )
    {
        struct WorldEntity_NPC* npc = World_NpcGetByElementId(world, pick->id, NULL);

        if( !npc || npc->server_slot < 0 )
            return 0;
        *x = world->_base_tile_x + npc->grid_position.x;
        *z = world->_base_tile_z + npc->grid_position.z;
        *level = npc->grid_position.level;
        return 1;
    }
    if( pick->kind == UI_MINIMENU_PICK_PLAYER )
    {
        struct WorldEntity_Player* p = World_PlayerGetByElementId(world, pick->id);

        if( !p || p->server_pid < 0 )
            return 0;
        *x = world->_base_tile_x + p->grid_position.x;
        *z = world->_base_tile_z + p->grid_position.z;
        *level = p->grid_position.level;
        return 1;
    }
    return 0;
}

void
App_ScriptDebugMenuBuild(
    struct App* app,
    struct UIMinimenu* menu)
{
    int const count = menu->option_count;
    int entities = 0;
    int tile_done = 0;
    int seen_ids[SCRIPT_DEBUG_ENTITIES_MAX];

    assert(app);
    assert(menu);
    if( !(app->script_debug.flags & TORIRS_CONTROL_DEBUG_AVAILABLE) || !app->world ||
        !App_ControlOnline(app) )
        return;

    for( int i = 0; i < count; i++ )
    {
        struct UIMinimenuOption const* opt = &menu->options[i];
        struct UIMinimenuPick const pick = opt->pick;
        char const* subject = NULL;
        int x;
        int z;
        int level;
        int seen = 0;

        if( pick.kind != UI_MINIMENU_PICK_NPC && pick.kind != UI_MINIMENU_PICK_PLAYER &&
            pick.kind != UI_MINIMENU_PICK_SCENERY && pick.kind != UI_MINIMENU_PICK_TERRAIN )
            continue;
        if( !pick_tile(app, &pick, &x, &z, &level) )
            continue;

        if( pick.kind == UI_MINIMENU_PICK_TERRAIN )
        {
            int const halted = App_ScriptDebugHalted(app, x, z, level);

            if( tile_done++ )
                continue;
            if( halted )
                add_row(menu, "Debug-resume here", NULL, TORIRS_CONTROL_DEBUG_RESUME_AT, pick);
            else
            {
                add_row(menu, "Debug-pause zone", NULL, TORIRS_CONTROL_DEBUG_PAUSE_ZONE, pick);
                add_row(menu, "Debug-pause instance", NULL, TORIRS_CONTROL_DEBUG_PAUSE_INSTANCE, pick);
            }
            if( app->script_debug.flags & TORIRS_CONTROL_DEBUG_WORLD_HALTED )
                add_row(menu, "Debug-resume world", NULL, TORIRS_CONTROL_DEBUG_RESUME_WORLD, pick);
            else
                add_row(menu, "Debug-pause world", NULL, TORIRS_CONTROL_DEBUG_PAUSE_WORLD, pick);
            continue;
        }

        /* One set per entity, the same entity's five op rows notwithstanding. */
        for( int k = 0; k < entities; k++ )
            seen |= seen_ids[k] == (int)pick.kind * 1000003 + pick.id;
        if( seen || entities >= SCRIPT_DEBUG_ENTITIES_MAX )
            continue;
        seen_ids[entities++] = (int)pick.kind * 1000003 + pick.id;

        if( pick.kind == UI_MINIMENU_PICK_NPC )
        {
            struct WorldEntity_NPC* npc = World_NpcGetByElementId(app->world, pick.id, NULL);

            subject = npc->labels->name;
            add_row(menu, "Debug-break", subject, TORIRS_CONTROL_DEBUG_BREAK_NPC, pick);
            if( App_ScriptDebugHalted(app, x, z, level) )
                add_row(menu, "Debug-resume", subject, TORIRS_CONTROL_DEBUG_RESUME_AT, pick);
            else
                add_row(menu, "Debug-pause", subject, TORIRS_CONTROL_DEBUG_PAUSE_NPC_ZONE, pick);
        }
        else if( pick.kind == UI_MINIMENU_PICK_PLAYER )
        {
            struct WorldEntity_Player* p = World_PlayerGetByElementId(app->world, pick.id);

            subject = World_PlayerName(app->world, p);
            add_row(menu, "Debug-break", subject, TORIRS_CONTROL_DEBUG_BREAK_PLAYER, pick);
            if( App_ScriptDebugHalted(app, x, z, level) )
                add_row(menu, "Debug-resume", subject, TORIRS_CONTROL_DEBUG_RESUME_AT, pick);
            else
                add_row(menu, "Debug-pause", subject, TORIRS_CONTROL_DEBUG_PAUSE_PLAYER_ZONE, pick);
        }
        else
        {
            struct WorldEntity_Scenery* loc = SceneryElement_Get(app->world, pick.id);

            if( !loc )
                continue;
            subject = loc->info->name;
            add_row(menu, "Debug-break", subject, TORIRS_CONTROL_DEBUG_BREAK_LOC, pick);
        }
    }
}

int
App_ScriptDebugRun(
    struct App* app,
    struct UIMinimenuOption const* opt)
{
    uint8_t payload[TORIRS_CONTROL_DEBUG_REQ_BYTES];
    int action;
    int x = 0;
    int z = 0;
    int level = 0;
    int a;
    int b;
    int c = 0;

    assert(app);
    assert(opt);
    if( !app->world || !App_ControlOnline(app) )
        return 0;
    /* The entity may have gone while the menu was open: then the row is a
     * no-op, like any other row on something that left. */
    if( !pick_tile(app, &opt->pick, &x, &z, &level) )
        return 0;
    action = opt->action_index;
    a = x;
    b = z;
    if( action == TORIRS_CONTROL_DEBUG_BREAK_NPC || action == TORIRS_CONTROL_DEBUG_PAUSE_NPC_ZONE )
        a = World_NpcGetByElementId(app->world, opt->pick.id, NULL)->server_slot;
    else if( action == TORIRS_CONTROL_DEBUG_BREAK_PLAYER ||
             action == TORIRS_CONTROL_DEBUG_PAUSE_PLAYER_ZONE )
        a = World_PlayerGetByElementId(app->world, opt->pick.id)->server_pid;
    else if( action == TORIRS_CONTROL_DEBUG_BREAK_LOC )
        c = opt->pick.secondary_id;
    torirs_control_put_u32(payload, (uint32_t)action);
    torirs_control_put_u32(payload + 4, (uint32_t)a);
    torirs_control_put_u32(payload + 8, (uint32_t)b);
    torirs_control_put_u32(payload + 12, (uint32_t)c);
    App_SendControl(app, TORIRS_CONTROL_DEBUG_REQ, payload, (int)sizeof(payload));
    return 0;
}
