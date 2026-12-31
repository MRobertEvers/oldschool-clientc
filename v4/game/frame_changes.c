/* The frame of a client of 2004 in the game: the packets that open something in it, and its
 * steps. */
#include "game/frame_changes.h"

#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "frame/frame_build.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/old_buttons.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/revpacket.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "session/session.h"
#include "world/entities.h"

#include <assert.h>

enum
{
    /* LAST_LOGIN_INFO: the server does not say when the recovery questions were changed. */
    RECOVERY_NOT_SAID = 201
};

bool
GameCore_HasOldInterfaces(struct GameCore const* core)
{
    assert(core);
    return core->revision->frame.op_count > 0;
}

void
GameCore_OpenFrame(struct GameCore* core)
{
    struct UIBuilderManifest const* const says = &core->revision->frame;
    int* pictures;
    int* fonts;

    if( !GameCore_HasOldInterfaces(core) || Interface_HasFrame(core->interface) )
        return;
    pictures = ToriMem_Calloc(ToriMem_Ui(), (size_t)says->sprite_count + 1, sizeof(*pictures));
    fonts = ToriMem_Calloc(ToriMem_Ui(), (size_t)says->font_count + 1, sizeof(*fonts));
    assert(pictures);
    assert(fonts);
    for( int i = 0; i < says->sprite_count; i++ )
    {
        pictures[i] = GameCore_LoadGraphic(
            core,
            CacheProvider_SpriteIdByName(Configs_Provider(core->configs), says->sprites[i].name));
        if( pictures[i] > 0 )
            GameCore_LendPicture(core, pictures[i], true);
    }
    for( int i = 0; i < says->font_count; i++ )
    {
        fonts[i] = Revision_FindFont(core->revision, says->fonts[i].name);
        (void)GameCore_FontForComponent(core, fonts[i]); /* it is wanted from now on */
    }
    Frame_Build(
        Interface_Tree(core->interface),
        Interface_PlaceOfTop(core->interface),
        &(struct FrameBuildFrom){
            .says = says, .names = &core->revision->roles, .pictures = pictures, .fonts = fonts });
    ToriMem_Free(ToriMem_Ui(), fonts);
    ToriMem_Free(ToriMem_Ui(), pictures);
    GameCore_BeginClientVarps(core);
    Interface_OpenFrame(core->interface);
    Interface_Layout(core->interface);
}

/* He is where he wanted to go. The server says nothing of it, for the client found the way. */
static void
take_flag_down(
    struct GameCore* core,
    struct WorldEntity_Player const* me)
{
    struct MinimapView const* const map = &core->minimap.view;

    if( MinimapView_HasFlag(map) && map->flag_tile_x == (int)me->draw_position.x >> 7 &&
        map->flag_tile_z == (int)me->draw_position.z >> 7 )
        GameCore_SetMapFlag(core, WORLDVIEW_ROOT, -1, -1);
}

void
GameCore_StepFrame(struct GameCore* core)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( !core->interface || !Interface_HasFrame(core->interface) )
        return;
    if( me )
        take_flag_down(core, me);
    if( me && Conditions_Read(&core->conditions, CONDITION_PLACE) )
    {
        int const x =
            ((int)me->draw_position.x >> 7) + GameWorld_GetRootMap(core->world)->_base_tile_x;
        int const z =
            ((int)me->draw_position.z >> 7) + GameWorld_GetRootMap(core->world)->_base_tile_z;

        if( x != core->stats.coord_x || z != core->stats.coord_z )
            Conditions_Tell(&core->conditions, CONDITION_PLACE);
        core->stats.coord_x = x;
        core->stats.coord_z = z;
    }
    GameCore_StepClientRows(core);
    core->seen_changed |= Conditions_Update(&core->conditions);
    core->seen_changed |= Interface_StepFrame(core->interface, core->steps);
}

/* ---- packets ---- */

void
GameCore_NumberComponents(
    struct GameCore* core,
    struct RevPacket* packet)
{
    int* component = NULL;

    /* Whoever opens something names an interface, which has the same number here. */
    switch( packet->packet_type )
    {
    case PKT_NAME_IF_SETTEXT:
        component = &packet->_if_settext.component_id;
        break;
    case PKT_NAME_IF_SETHIDE:
        component = &packet->_if_sethide.component_id;
        break;
    case PKT_NAME_IF_SETCOLOUR:
        component = &packet->_if_setcolour.component_id;
        break;
    case PKT_NAME_IF_SETPOSITION:
        component = &packet->_if_setposition.component_id;
        break;
    case PKT_NAME_IF_SETSCROLLPOS:
        component = &packet->_if_setscrollpos.component_id;
        break;
    case PKT_NAME_IF_SETMODEL:
        component = &packet->_if_setmodel.component_id;
        break;
    case PKT_NAME_IF_SETOBJECT:
        component = &packet->_if_setobject.component_id;
        break;
    case PKT_NAME_IF_SETNPCHEAD:
        component = &packet->_if_setnpchead.component_id;
        break;
    case PKT_NAME_IF_SETPLAYERHEAD:
        component = &packet->_if_setplayerhead.component_id;
        break;
    case PKT_NAME_IF_SETANIM:
        component = &packet->_if_setanim.component_id;
        break;
    case PKT_NAME_UPDATE_INV_FULL:
        component = &packet->_update_inv_full.component_id;
        break;
    case PKT_NAME_UPDATE_INV_PARTIAL:
        component = &packet->_update_inv_partial.component_id;
        break;
    case PKT_NAME_UPDATE_INV_STOP_TRANSMIT:
        component = &packet->_update_inv_stop_transmit.component_id;
        break;
    default:
        return;
    }
    if( *component >= 0 )
        *component = Configs_ComponentNumber(core->configs, *component);
}

/* `interface` less than 1: it is emptied. */
static void
fill(
    struct GameCore* core,
    int slot,
    int interface)
{
    if( interface > 0 )
        GameCore_OpenInterface(core, Interface_FrameSlot(slot), interface, 0);
    else
        GameCore_CloseInterface(core, Interface_FrameSlot(slot));
    GameCore_TellChatBox(core); /* it may be in its place */
}

/* What was asked for in the chat box is not wanted any more. */
static void
close_input(struct GameCore* core)
{
    ChatBox_StopAsking(&core->chat_box, &core->chat);
}

/* The server's 16 bits, of which 65535 is none. */
static int
signed_number(int number)
{
    return number == 0xffff ? -1 : number;
}

/* The screen after a login, by the revision's names for its two sorts. */
static void
open_welcome(
    struct GameCore* core,
    struct PktLastLoginInfo const* p)
{
    struct RS_SessionWelcome* const said = &Session_Records(core->session)->info.welcome;
    bool const notice = p->days_since_recovery != RECOVERY_NOT_SAID || p->member_warning == 1;

    *said = (struct RS_SessionWelcome){
        .last_ip = p->last_ip,
        .days_since_login = p->days_since_login,
        .days_since_recovery = p->days_since_recovery,
        .unread_messages = p->unread_messages,
        .member_warning = p->member_warning,
    };
    core->client_rows_told = true;
    if( p->last_ip == 0 || GameCore_IsWorldCovered(core) )
        return;
    GameCore_CloseFrameModals(core);
    fill(
        core,
        FRAME_SLOT_MAIN,
        RevConfigRefs_Get(
            &core->revision->refs, "iface", notice ? "welcome_screen_notice" : "welcome_screen"));
}

bool
GameCore_HandleFramePacket(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    int tab;

    switch( packet->packet_type )
    {
    case PKT_NAME_IF_OPENMAIN:
        fill(core, FRAME_SLOT_SIDE, -1);
        fill(core, FRAME_SLOT_CHAT, -1);
        close_input(core);
        fill(core, FRAME_SLOT_MAIN, packet->_if_openmain.component_id);
        return true;
    case PKT_NAME_IF_OPENMAIN_SIDE:
        fill(core, FRAME_SLOT_CHAT, -1);
        close_input(core);
        fill(core, FRAME_SLOT_MAIN, packet->_if_openmain_side.main_component_id);
        fill(core, FRAME_SLOT_SIDE, packet->_if_openmain_side.side_component_id);
        return true;
    case PKT_NAME_IF_OPENSIDE:
        fill(core, FRAME_SLOT_CHAT, -1);
        fill(core, FRAME_SLOT_MAIN, -1);
        close_input(core);
        fill(core, FRAME_SLOT_SIDE, packet->_if_openside.component_id);
        return true;
    case PKT_NAME_IF_OPENCHAT:
        fill(core, FRAME_SLOT_SIDE, -1);
        fill(core, FRAME_SLOT_MAIN, -1);
        fill(core, FRAME_SLOT_CHAT, packet->_if_openchat.component_id);
        return true;
    case PKT_NAME_IF_OPENOVERLAY:
        fill(core, FRAME_SLOT_OVERLAY, signed_number(packet->_if_openoverlay.component_id));
        return true;
    case PKT_NAME_IF_CLOSE:
        fill(core, FRAME_SLOT_SIDE, -1);
        fill(core, FRAME_SLOT_CHAT, -1);
        fill(core, FRAME_SLOT_MAIN, -1);
        close_input(core);
        return true;
    case PKT_NAME_IF_SETTAB:
        tab = packet->_if_settab.tab_id;
        if( tab >= 0 && tab < FRAME_TABS )
            fill(core, FRAME_SLOT_TAB + tab, signed_number(packet->_if_settab.component_id));
        return true;
    case PKT_NAME_IF_SETTAB_ACTIVE:
        tab = packet->_if_settab_active.tab_id;
        if( tab >= 0 && tab < FRAME_TABS )
            GameCore_SelectTab(core, tab);
        return true;
    case PKT_NAME_TUT_FLASH:
        Interface_FlashTab(core->interface, packet->_tut_flash.tab);
        return true;
    case PKT_NAME_TUT_OPEN:
        fill(core, FRAME_SLOT_TUTORIAL, signed_number(packet->_tut_open.component_id));
        return true;
    case PKT_NAME_P_COUNTDIALOG:
        GameCore_AskAmount(core);
        return true;
    case PKT_NAME_LAST_LOGIN_INFO:
        open_welcome(core, &packet->_last_login_info);
        return true;
    default:
        return false;
    }
}

/* ---- */

void
GameCore_SelectTab(
    struct GameCore* core,
    int tab)
{
    bool const was_pointed_at = Interface_SelectTab(core->interface, tab);

    if( was_pointed_at )
        SESSION_SEND(
            core->session, net_out_tut_clickside(net->rev, net->random_out, buf, sizeof(buf), tab));
}

void
GameCore_CloseFrameModals(struct GameCore* core)
{
    assert(core);
    SESSION_SEND(core->session, net_out_close_modal(net->rev, net->random_out, buf, sizeof(buf)));
    fill(core, FRAME_SLOT_SIDE, -1);
    fill(core, FRAME_SLOT_CHAT, -1);
    fill(core, FRAME_SLOT_MAIN, -1);
}

bool
GameCore_IsWorldCovered(struct GameCore const* core)
{
    assert(core);
    return Interface_HasFrame(core->interface) &&
           Interface_GroupInSlot(core->interface, Interface_FrameSlot(FRAME_SLOT_MAIN)) >= 0;
}
