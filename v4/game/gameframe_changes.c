/* The frame of a client of 2004 in the game: the packets that open something in it, and its
 * steps. */
#include "game/gameframe_changes.h"

#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "game/client_sprites.h"
#include "game/component_buttons_2004.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "gameframe/gameframe_build.h"
#include "interface/gameframe.h"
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
    RECOVERY_UNKNOWN = 201
};

bool
GameCore_Is2004Interface(struct GameCore const* core)
{
    assert(core);
    return core->revision->gameframe.op_count > 0;
}

void
GameCore_CreateGameframe(struct GameCore* core)
{
    struct UIBuilderManifest const* const says = &core->revision->gameframe;
    int chrome_sprites[TORIRS_CHROME_SKIN_SLOT_COUNT] = { 0 };
    int* pictures;
    int* fonts;

    if( !GameCore_Is2004Interface(core) || Interface_HasGameframe(core->interface) )
        return;
    pictures = ToriMem_Calloc(ToriMem_Ui(), (size_t)says->sprite_count + 1, sizeof(*pictures));
    fonts = ToriMem_Calloc(ToriMem_Ui(), (size_t)says->font_count + 1, sizeof(*fonts));
    assert(pictures);
    assert(fonts);
    for( int i = 0; i < says->sprite_count; i++ )
    {
        pictures[i] = GameCore_LoadSprite(
            core,
            CacheProvider_SpriteIdByName(Configs_Provider(core->configs), says->sprites[i].name));
        if( pictures[i] > 0 )
            GameCore_SetSpriteBorrowed(core, pictures[i], true);
    }
    for( int i = 0; i < says->op_count; i++ )
    {
        int const slot = Gameframe_FindChromeSlot(says->ops[i].sprite_ref);

        if( slot < 0 )
            continue;
        chrome_sprites[slot] = GameCore_LoadChromeSprite(core, slot);
        GameCore_SetSpriteBorrowed(core, chrome_sprites[slot], true);
    }
    for( int i = 0; i < says->font_count; i++ )
    {
        fonts[i] = Revision_FindFont(core->revision, says->fonts[i].name);
        (void)GameCore_LockComponentFont(core, fonts[i]); /* it is wanted from now on */
    }
    Gameframe_BuildTree(
        Interface_GetTree(core->interface),
        Interface_GetTopLayer(core->interface),
        &(struct GameframeBuildInput){ .manifest = says,
                                       .role_names = &core->revision->component_roles,
                                       .sprites = pictures,
                                       .chrome_sprites = chrome_sprites,
                                       .fonts = fonts });
    ToriMem_Free(ToriMem_Ui(), fonts);
    ToriMem_Free(ToriMem_Ui(), pictures);
    GameCore_ResetClientVarps(core);
    Interface_InitGameframe(core->interface);
    Interface_UpdateLayout(core->interface);
}

/* He is where he wanted to go. The server says nothing of it, for the client found the way. */
static void
clear_reached_map_flag(
    struct GameCore* core,
    struct WorldEntity_Player const* me)
{
    struct MinimapView const* const map = &core->minimap.view;

    if( MinimapView_HasFlag(map) && map->flag_tile_x == (int)me->draw_position.x >> 7 &&
        map->flag_tile_z == (int)me->draw_position.z >> 7 )
        GameCore_SetMapFlag(core, WORLDVIEW_ROOT, -1, -1);
}

void
GameCore_StepGameframe(struct GameCore* core)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( !core->interface || !Interface_HasGameframe(core->interface) )
        return;
    if( me )
        clear_reached_map_flag(core, me);
    if( me && Conditions_DependOn(&core->conditions, CONDITION_PLACE) )
    {
        int const x =
            ((int)me->draw_position.x >> 7) + GameWorld_GetRootMap(core->world)->_base_tile_x;
        int const z =
            ((int)me->draw_position.z >> 7) + GameWorld_GetRootMap(core->world)->_base_tile_z;

        if( x != core->stats.coord_x || z != core->stats.coord_z )
            Conditions_MarkChanged(&core->conditions, CONDITION_PLACE);
        core->stats.coord_x = x;
        core->stats.coord_z = z;
    }
    GameCore_StepClientComponents(core);
    core->picture_dirty |= Conditions_Update(&core->conditions);
    core->picture_dirty |= Interface_StepFlashingTab(core->interface, core->step_count);
}

/* ---- packets ---- */

void
GameCore_TranslatePacketComponents(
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
        *component = Configs_TranslateComponentId(core->configs, *component);
}

/* `interface` less than 1: it is emptied. */
static void
set_slot_interface(
    struct GameCore* core,
    int slot,
    int interface)
{
    enum
    {
        MODAL,
        OVERLAY /* what lies below it can still be pressed: "Manage Plugins" in the logout tab */
    };
    bool const is_tab = slot >= FRAME_SLOT_TAB && slot < FRAME_SLOT_TAB + FRAME_TABS;

    if( interface > 0 )
        GameCore_OpenInterface(
            core, Interface_GetGameframeSlotId(slot), interface, is_tab ? OVERLAY : MODAL);
    else
        GameCore_CloseInterface(core, Interface_GetGameframeSlotId(slot));
    GameCore_InvalidateChatBox(core); /* it may be in its place */
}

/* What was asked for in the chat box is not wanted any more. */
static void
close_amount_prompt(struct GameCore* core)
{
    ChatBox_CloseAmountPrompt(&core->chat_box, &core->chat);
}

/* The server's 16 bits, of which 65535 is none. */
static int
decode_optional_u16(int number)
{
    return number == 0xffff ? -1 : number;
}

/* The screen after a login, by the revision's names for its two sorts. */
static void
open_welcome(
    struct GameCore* core,
    struct PktLastLoginInfo const* p)
{
    struct RS_SessionWelcome* const said = &Session_GetServerInfo(core->session)->info.welcome;
    bool const notice = p->days_since_recovery != RECOVERY_UNKNOWN || p->member_warning == 1;

    *said = (struct RS_SessionWelcome){
        .last_ip = p->last_ip,
        .days_since_login = p->days_since_login,
        .days_since_recovery = p->days_since_recovery,
        .unread_messages = p->unread_messages,
        .member_warning = p->member_warning,
    };
    core->client_components_dirty = true;
    if( p->last_ip == 0 || GameCore_IsWorldCovered(core) )
        return;
    GameCore_CloseGameframeModals(core);
    set_slot_interface(
        core,
        FRAME_SLOT_MAIN,
        RevConfigRefs_Get(
            &core->revision->refs, "iface", notice ? "welcome_screen_notice" : "welcome_screen"));
}

bool
GameCore_HandleGameframePacket(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    int tab;

    switch( packet->packet_type )
    {
    case PKT_NAME_IF_OPENMAIN:
        set_slot_interface(core, FRAME_SLOT_SIDE, -1);
        set_slot_interface(core, FRAME_SLOT_CHAT, -1);
        close_amount_prompt(core);
        set_slot_interface(core, FRAME_SLOT_MAIN, packet->_if_openmain.component_id);
        return true;
    case PKT_NAME_IF_OPENMAIN_SIDE:
        set_slot_interface(core, FRAME_SLOT_CHAT, -1);
        close_amount_prompt(core);
        set_slot_interface(core, FRAME_SLOT_MAIN, packet->_if_openmain_side.main_component_id);
        set_slot_interface(core, FRAME_SLOT_SIDE, packet->_if_openmain_side.side_component_id);
        return true;
    case PKT_NAME_IF_OPENSIDE:
        set_slot_interface(core, FRAME_SLOT_CHAT, -1);
        set_slot_interface(core, FRAME_SLOT_MAIN, -1);
        close_amount_prompt(core);
        set_slot_interface(core, FRAME_SLOT_SIDE, packet->_if_openside.component_id);
        return true;
    case PKT_NAME_IF_OPENCHAT:
        set_slot_interface(core, FRAME_SLOT_SIDE, -1);
        set_slot_interface(core, FRAME_SLOT_MAIN, -1);
        set_slot_interface(core, FRAME_SLOT_CHAT, packet->_if_openchat.component_id);
        return true;
    case PKT_NAME_IF_OPENOVERLAY:
        set_slot_interface(
            core, FRAME_SLOT_OVERLAY, decode_optional_u16(packet->_if_openoverlay.component_id));
        return true;
    case PKT_NAME_IF_CLOSE:
        set_slot_interface(core, FRAME_SLOT_SIDE, -1);
        set_slot_interface(core, FRAME_SLOT_CHAT, -1);
        set_slot_interface(core, FRAME_SLOT_MAIN, -1);
        close_amount_prompt(core);
        return true;
    case PKT_NAME_IF_SETTAB:
        tab = packet->_if_settab.tab_id;
        if( tab >= 0 && tab < FRAME_TABS )
            set_slot_interface(
                core, FRAME_SLOT_TAB + tab, decode_optional_u16(packet->_if_settab.component_id));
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
        set_slot_interface(
            core, FRAME_SLOT_TUTORIAL, decode_optional_u16(packet->_tut_open.component_id));
        return true;
    case PKT_NAME_P_COUNTDIALOG:
        GameCore_OpenAmountPrompt(core);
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
            core->session,
            net_out_tut_clickside(net->rev, net->opcode_cipher, buf, sizeof(buf), tab));
}

void
GameCore_CloseGameframeModals(struct GameCore* core)
{
    assert(core);
    SESSION_SEND(
        core->session, net_out_close_modal(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    set_slot_interface(core, FRAME_SLOT_SIDE, -1);
    set_slot_interface(core, FRAME_SLOT_CHAT, -1);
    set_slot_interface(core, FRAME_SLOT_MAIN, -1);
}

bool
GameCore_IsWorldCovered(struct GameCore const* core)
{
    assert(core);
    return Interface_HasGameframe(core->interface) &&
           Interface_GroupInSlot(core->interface, Interface_GetGameframeSlotId(FRAME_SLOT_MAIN)) >=
               0;
}
