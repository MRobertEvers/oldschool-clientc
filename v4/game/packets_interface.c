/* The if_* packets: each calls the one function for what it changes (interface_changes.h). Those of
 * the client of 2004 (IF_OPENMAIN, IF_SETTAB ...) come with its caches. */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/plugin_part.h"
#include "game/recipes.h"
#include "game/rs_server_state.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "net/rev/revpacket.h"
#include "ui/uitree.h"
#include "world/game_world.h"

#include <assert.h>

/* No widget under it holds an obj now. */
static void
clear_objs(
    struct UITree* tree,
    int32_t node)
{
    (void)UITree_SetObjectAt(
        tree, node, 0, 0, -1, 0, UITree_CompItemNumMode(tree, node)); /* v3's: obj 0 */
    for( int32_t child = UITree_CompFirstChild(tree, node); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
        clear_objs(tree, child);
}

/* The third number is a zoom on an old interface, a count on a new one. */
static void
set_object(
    struct GameCore* core,
    int32_t node,
    struct PktIfSetObject const* p)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct ToriRS_Objtype const* type;
    int const num_mode = UITree_CompItemNumMode(tree, node);

    if( UITree_CompIf3(tree, node) )
    {
        GameCore_SetComponentObj(core, node, p->obj_id, p->zoom, num_mode);
        GameCore_PoseComponentAsItem(
            core,
            node,
            Recipe_CountedObj(Configs_Obj(core->configs, p->obj_id), p->zoom)); /* v3's */
        return;
    }
    type = Configs_Obj(core->configs, p->obj_id);
    GameCore_SetComponentObj(core, node, p->obj_id, 1, num_mode);
    if( p->zoom > 0 )
        (void)UITree_ApplyModelAngle(
            tree,
            p->component_id,
            type->xan2d,
            type->yan2d,
            (type->zoom2d > 0 ? type->zoom2d : 2000) * 100 / p->zoom);
}

/* step 8: v3 has his head follow him: another type, a varp or the server's changes of his head turn
 * it. */
static void
show_active_npc(
    struct GameCore* core,
    int32_t node,
    int slot)
{
    int at;

    if( RS_EntitySync_FindNpc(&core->world->sync, slot, &at, NULL) )
        GameCore_ShowModelOnComponent(
            core,
            node,
            COMPONENT_SHOWS_NPC_HEAD,
            ((struct WorldEntity_NPC const*)World_EntityPoolGet(
                 &core->world->root->entities.npc, at))
                ->npc_id);
}

/* What is shown on a component. False: it is none of these. */
static bool
show_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    int const name = packet->packet_type;
    int32_t node;

    if( name != PKT_NAME_IF_SETMODEL && name != PKT_NAME_IF_SETOBJECT &&
        name != PKT_NAME_IF_SETNPCHEAD && name != PKT_NAME_IF_SETNPCHEAD_ACTIVE &&
        name != PKT_NAME_IF_SETPLAYERHEAD && name != PKT_NAME_IF_SETANIM )
        return false;
    node = GameCore_FindComponent(
        core, packet->_if_setplayerhead.component_id); /* first in each of them */
    if( node < 0 )
        return true;
    if( name == PKT_NAME_IF_SETMODEL && packet->_if_setmodel.model_id >= 0 )
        GameCore_ShowModelOnComponent(
            core, node, COMPONENT_SHOWS_MODEL, packet->_if_setmodel.model_id);
    else if( name == PKT_NAME_IF_SETOBJECT && packet->_if_setobject.obj_id >= 0 )
        set_object(core, node, &packet->_if_setobject);
    else if( name == PKT_NAME_IF_SETNPCHEAD && packet->_if_setnpchead.npc_id >= 0 )
        GameCore_ShowModelOnComponent(
            core, node, COMPONENT_SHOWS_NPC_HEAD, packet->_if_setnpchead.npc_id);
    else if( name == PKT_NAME_IF_SETNPCHEAD_ACTIVE )
        show_active_npc(core, node, packet->_if_setnpchead_active.index);
    else if( name == PKT_NAME_IF_SETPLAYERHEAD )
        GameCore_ShowModelOnComponent(core, node, COMPONENT_SHOWS_OWN_HEAD, 0);
    else if( name == PKT_NAME_IF_SETANIM )
        GameCore_SetComponentAnim(core, node, packet->_if_setanim.anim_id);
    return true;
}

static bool
set_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    int32_t node;

    switch( packet->packet_type )
    {
    case PKT_NAME_IF_SETTEXT:
        GameCore_SetComponentText(core, packet->_if_settext.component_id, packet->_if_settext.text);
        GameCore_TellPluginsTextChanged(core, packet->_if_settext.text);
        return true;
    case PKT_NAME_IF_SETHIDE:
        GameCore_SetComponentHide(
            core, packet->_if_sethide.component_id, packet->_if_sethide.hide != 0);
        return true;
    case PKT_NAME_IF_SETCOLOUR:
        GameCore_SetComponentColour(
            core,
            packet->_if_setcolour.component_id,
            RS_ServerState_Rs15ToRgb(packet->_if_setcolour.colour));
        return true;
    case PKT_NAME_IF_SETEVENTS:
        GameCore_SetComponentEvents(
            core,
            packet->_if_setevents.component_id,
            packet->_if_setevents.from,
            packet->_if_setevents.to,
            packet->_if_setevents.events);
        return true;
    case PKT_NAME_IF_SETPOSITION:
        GameCore_SetComponentPosition(
            core,
            packet->_if_setposition.component_id,
            packet->_if_setposition.x,
            packet->_if_setposition.z);
        return true;
    case PKT_NAME_IF_SETSCROLLPOS:
        GameCore_SetComponentScroll(
            core, packet->_if_setscrollpos.component_id, packet->_if_setscrollpos.pos);
        return true;
    case PKT_NAME_IF_SETANGLE:
        GameCore_SetComponentAngle(
            core,
            packet->_if_setangle.component_id,
            packet->_if_setangle.angle_x,
            packet->_if_setangle.angle_y,
            packet->_if_setangle.zoom);
        return true;
    case PKT_NAME_IF_SETROTATESPEED:
        if( GameCore_FindComponent(core, packet->_if_setrotatespeed.component_id) >= 0 )
            (void)UITree_ApplyModelRotateSpeed(
                Interface_Tree(core->interface),
                packet->_if_setrotatespeed.component_id,
                packet->_if_setrotatespeed.x_speed,
                packet->_if_setrotatespeed.y_speed);
        return true;
    case PKT_NAME_IF_CLEARINV:
        node = GameCore_FindComponent(core, packet->_if_clearinv.component_id);
        if( node >= 0 )
            clear_objs(Interface_Tree(core->interface), node);
        return true;
    default:
        return false;
    }
}

static bool
is_said(
    struct PktIfResync const* p,
    struct UITreeInterfaceParent const* open)
{
    for( int i = 0; i < p->mount_count; i++ )
        if( p->mounts[i].target_uid == open->container_uid &&
            p->mounts[i].interface_id == open->group_id )
            return true;
    return false;
}

/* All that is open, as the server has it. What is open already stays as its scripts made it. */
static void
resync(
    struct GameCore* core,
    struct PktIfResync const* p)
{
    struct UITree* const tree = Interface_Tree(core->interface);

    if( p->root_interface_id > 0 )
        GameCore_OpenInterface(core, -1, p->root_interface_id, 0);
    for( int i = 0; i < p->mount_count; i++ )
        if( p->mounts[i].interface_id > 0 &&
            Interface_GroupInSlot(core->interface, p->mounts[i].target_uid) !=
                p->mounts[i].interface_id )
            GameCore_OpenInterface(
                core, p->mounts[i].target_uid, p->mounts[i].interface_id, p->mounts[i].type);
    for( int i = 0; i < tree->interface_parent_count; )
        if( is_said(p, &tree->interface_parents[i]) )
            i++;
        else
        {
            GameCore_CloseInterface(core, tree->interface_parents[i].container_uid);
            i = 0; /* others may have gone with it */
        }
    Interface_ForgetEvents(core->interface);
    for( int i = 0; i < p->event_count; i++ )
        GameCore_SetComponentEvents(
            core,
            p->events[i].component_id,
            p->events[i].from,
            p->events[i].to,
            (int)(p->events[i].events1 | (p->events[i].events2 & 0x3ffu) << 1));
}

bool
GameCore_HandleInterfacePacket(
    struct GameCore* core,
    struct RevPacket* packet)
{
    assert(core);
    assert(packet);
    if( set_packet(core, packet) || show_packet(core, packet) ||
        GameCore_HandlePlayerModelPacket(core, packet) )
        return true;
    switch( packet->packet_type )
    {
    case PKT_NAME_IF_OPENTOP:
        if( packet->_if_opentop.interface_id > 0 ) /* a live server has sent 0 */
            GameCore_OpenInterface(core, -1, packet->_if_opentop.interface_id, 0);
        return true;
    case PKT_NAME_IF_OPENSUB:
        if( packet->_if_opensub.interface_id > 0 && packet->_if_opensub.target_uid >= 0 )
            GameCore_OpenInterface(
                core,
                packet->_if_opensub.target_uid,
                packet->_if_opensub.interface_id,
                packet->_if_opensub.type);
        return true;
    case PKT_NAME_IF_CLOSESUB:
        GameCore_CloseInterface(core, packet->_if_closesub.target_uid);
        return true;
    case PKT_NAME_IF_MOVESUB:
        if( packet->_if_movesub.source_uid >= 0 && packet->_if_movesub.dest_uid >= 0 )
            GameCore_MoveInterface(
                core, packet->_if_movesub.source_uid, packet->_if_movesub.dest_uid);
        else
            TORIRS_ERR("packet: IF_MOVESUB names no component\n");
        return true;
    case PKT_NAME_IF_RESYNC_V2:
        resync(core, &packet->_if_resync);
        return true;
    default:
        return false;
    }
}
