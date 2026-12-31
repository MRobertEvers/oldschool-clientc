/* Players on components of the interface: the player's head and figure, and figures that the server
 * dresses. */
#include "configs/configs.h"
#include "engine/entity_model_build.h"
#include "engine/player_appearance.h"
#include "engine/torirs_types.h"
#include "engine/uitree_anim.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/entity_model_changes.h"
#include "game/interface_changes.h"
#include "interface/component_values.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "recipes/recipes.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "ui/uitree_if_models.h"
#include "world/game_world.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* A component's own player. v3 names his model by his place in this list. */
struct ComponentPlayer
{
    int component; /* -1: free */
    int slots[12];
    int kits[12]; /* what is under that which he wears */
    int colours[5];
    int gender;
};

static int
lock_player_model(
    struct GameCore* core,
    int name,
    int const slots[12],
    int const colours[5],
    int gender)
{
    static struct SceneRecipe recipe;
    int counts[5];

    GameCore_GetDesignColourCounts(core, counts);
    Recipe_Player(&recipe, core->configs, counts, slots, colours, gender);
    return GameCore_LockComponentRecipe(core, name, &recipe);
}

int
GameCore_LockPlayerHeadModel(struct GameCore* core)
{
    static struct SceneRecipe recipe;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    int counts[5];

    if( !player )
        return -1;
    if( player->transmog_npc_id >= 0 )
        return GameCore_LockNpcHeadModel(core, player->transmog_npc_id);
    GameCore_GetDesignColourCounts(core, counts);
    Recipe_PlayerHead(
        &recipe,
        core->configs,
        counts,
        player->appearance.slots,
        player->appearance.colors,
        player->gender,
        &core->rules.features);
    return GameCore_LockComponentRecipe(core, UITREE_SCENE_PLAYER_HEAD_ID, &recipe);
}

/* ---- the player's figure ---- */

/* The first kit of each part of the body that a player may choose. */
static int
lock_default_player_model(struct GameCore* core)
{
    struct PlayerAppearance look;
    int slots[12] = { 0 };

    for( int id = 0; id < PLAYER_IDK_SCAN_MAX; id++ )
        (void)Configs_Idk(core->configs, id);
    if( PlayerAppearance_ResolveDefaultMale(Configs_Provider(core->configs), &look) <= 0 )
        return -1;
    for( int part = 0; part < PLAYER_APPEARANCE_PARTS; part++ )
        if( look.kits[part] >= 0 )
            slots[PlayerModel_DesignPartWearpos(part)] = Appearance_PackKit(look.kits[part]);
    return lock_player_model(core, UITREE_SCENE_PLAYER_MODEL_ID, slots, look.colors, look.gender);
}

/* The one that he designs. */
static int
lock_designed_player_model(struct GameCore* core)
{
    struct RS_IdkDesign* const design = &core->character_design;
    int slots[12] = { 0 };

    for( int id = 0; id < PLAYER_IDK_SCAN_MAX; id++ )
        (void)Configs_Idk(core->configs, id);
    if( !RS_IdkDesign_EnsureResolved(design, Configs_Provider(core->configs)) )
        return -1;
    for( int part = 0; part < RS_IDK_DESIGN_PARTS; part++ )
        if( design->parts[part] >= 0 )
            slots[PlayerModel_DesignPartWearpos(part)] = Appearance_PackKit(design->parts[part]);
    return lock_player_model(
        core, UITREE_SCENE_PLAYER_MODEL_ID, slots, design->colours, design->gender);
}

static void
show_standing(
    struct GameCore* core,
    int32_t node,
    int sequence)
{
    GameCore_LockComponentAnimation(core, sequence);
    Interface_SetAnimationFrame(core->interface, node, sequence, 0);
}

static int
get_standing_sequence(struct GameCore const* core)
{
    return RevConfigRefs_Get(&core->revision->refs, "seq", "human_readyanim");
}

void
GameCore_InitPlayerModels(
    struct GameCore* core,
    int group)
{
    struct InterfacePlayerModel figure;

    for( int at = 0; Interface_NextPlayerModel(core->interface, &at, &figure); )
    {
        /* In 2004 it is the player, whatever the cache has there (Client.java, clientCode 327). */
        if( figure.group != group ||
            (figure.model >= 0 && !Interface_HasGameframe(core->interface)) )
            continue;
        Interface_SetModel(
            core->interface,
            figure.node,
            Interface_HasGameframe(core->interface) ? lock_designed_player_model(core)
                                                    : lock_default_player_model(core));
        show_standing(
            core,
            figure.node,
            figure.animation < 0 ? get_standing_sequence(core) : figure.animation);
    }
}

void
GameCore_ResetPlayerModelAnimations(struct GameCore* core)
{
    struct InterfacePlayerModel figure;

    for( int at = 0; Interface_NextPlayerModel(core->interface, &at, &figure); )
        if( figure.model == UITREE_SCENE_PLAYER_MODEL_ID )
            show_standing(core, figure.node, get_standing_sequence(core));
}

/* ---- the screen on which a player of 2004 is designed ---- */

void
GameCore_HandleDesignButton(
    struct GameCore* core,
    int button)
{
    struct InterfacePlayerModel figure;

    (void)RS_IdkDesign_Button(&core->character_design, Configs_Provider(core->configs), button);
    for( int at = 0; Interface_NextPlayerModel(core->interface, &at, &figure); )
        if( figure.model == UITREE_SCENE_PLAYER_MODEL_ID )
            Interface_SetModel(core->interface, figure.node, lock_designed_player_model(core));
    core->client_components_dirty = true;
}

void
GameCore_SendDesign(struct GameCore* core)
{
    struct RS_IdkDesign const* const design = &core->character_design;

    SESSION_SEND(
        core->session,
        net_out_idk_savedesign(
            net->rev,
            net->opcode_cipher,
            buf,
            sizeof(buf),
            design->gender,
            design->parts,
            design->colours));
}

/* Seen from a little above, it swings to and fro. */
static void
swing_model(
    struct GameCore* core,
    int32_t node)
{
    int const yaw = (int)(sin((double)(core->step_count + 1) / 40.0) * 256.0) &
                    0x7ff; /* v3's clock is one ahead */

    Interface_SetModelAngle(core->interface, node, 150, yaw);
}

/* ---- */

/* It wears what he wears, and moves as he does. */
static void
show_current_player(
    struct GameCore* core,
    int32_t node,
    struct WorldEntity_Player const* player)
{
    struct WorldEntityFacet_AnimationStep const* const moves = &player->animation.secondary;
    bool const plays = moves->anim_id > 0;
    int const sequence = plays ? moves->anim_id : player->idle_animations.readyanim;

    GameCore_LockComponentAnimation(core, sequence);
    Interface_SetModel(
        core->interface,
        node,
        lock_player_model(
            core,
            UITREE_SCENE_LOCAL_PLAYER_MODEL_ID,
            player->appearance.slots,
            player->appearance.colors,
            player->gender));
    swing_model(core, node);
    Interface_SetAnimationFrame(core->interface, node, sequence, plays ? moves->frame : 0);
}

void
GameCore_StepInterface(struct GameCore* core)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct InterfacePlayerModel figure;

    assert(core);
    if( !core->interface )
        return;
    for( int at = 0; player && Interface_NextPlayerModel(core->interface, &at, &figure); )
        if( figure.follows_player )
            show_current_player(core, figure.node, player);
        else if(
            Interface_HasGameframe(core->interface) &&
            figure.model == UITREE_SCENE_PLAYER_MODEL_ID )
            swing_model(core, figure.node);
    /* v3's animation takes the tree and Scene's models together. */
    (void)UITreeAnim_Advance(
        Interface_GetTree(core->interface), Scene_GetToriDrawScene(core->scene), 1);
}

/* ---- figures that the server dresses ---- */

static struct ComponentPlayer*
get_component_player(
    struct GameCore* core,
    int component,
    struct WorldEntity_Player const* player)
{
    struct ComponentPlayers* const figures = &core->component_players;
    struct ComponentPlayer* free = NULL;

    for( int i = 0; i < figures->count; i++ )
        if( figures->items[i].component == component )
            return &figures->items[i];
        else if( figures->items[i].component < 0 && !free )
            free = &figures->items[i];
    if( !free )
    {
        if( figures->count == figures->cap )
        {
            figures->cap = figures->cap ? figures->cap * 2 : 8;
            figures->items = ToriMem_Realloc(
                ToriMem_Ui(), figures->items, (size_t)figures->cap * sizeof(*figures->items));
            assert(figures->items);
        }
        free = &figures->items[figures->count++];
    }
    free->component = component;
    memcpy(free->slots, player->appearance.slots, sizeof(free->slots));
    memcpy(free->kits, player->appearance.identkit, sizeof(free->kits));
    memcpy(free->colours, player->appearance.colors, sizeof(free->colours));
    free->gender = player->gender;
    return free;
}

void
GameCore_FreePlayerModels(
    struct GameCore* core,
    int group)
{
    for( int i = 0; i < core->component_players.count; i++ )
        if( core->component_players.items[i].component >> 16 == group )
            core->component_players.items[i].component = -1;
}

static int
find_first_kit(
    struct GameCore* core,
    int part,
    int body_type)
{
    int const wanted = part + (body_type == 1 ? PLAYER_APPEARANCE_PARTS : 0);

    for( int id = 0; id < PLAYER_IDK_SCAN_MAX; id++ )
    {
        struct ToriRS_Idk const* const kit = Configs_Idk(core->configs, id);

        if( kit->model_ids_count > 0 && !kit->not_selectable && kit->body_part_id == wanted )
            return id;
    }
    return -1;
}

/* What he wears stays. His own kits come back with his own type of body. */
static void
set_body_type(
    struct GameCore* core,
    struct ComponentPlayer* figure,
    struct WorldEntity_Player const* player,
    int body_type)
{
    if( figure->gender == body_type )
        return;
    figure->gender = body_type;
    for( int part = 0; part < PLAYER_APPEARANCE_PARTS; part++ )
    {
        int const slot = PlayerModel_DesignPartWearpos(part);
        int kit;

        if( Appearance_SlotKind(figure->slots[slot]) != APPEARANCE_SLOT_KIT )
            continue;
        if( body_type == player->gender )
            figure->slots[slot] = figure->kits[slot];
        else if( (kit = find_first_kit(core, part, body_type)) >= 0 )
            figure->slots[slot] = Appearance_PackKit(kit);
    }
}

static void
wear_obj(
    struct GameCore* core,
    struct ComponentPlayer* figure,
    int obj)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, obj);

    if( type->wearpos < 0 || type->wearpos >= 12 )
        return;
    figure->slots[type->wearpos] = Appearance_PackObj(obj);
    if( type->wearpos2 >= 0 && type->wearpos2 < 12 )
        figure->slots[type->wearpos2] = 0;
    if( type->wearpos3 >= 0 && type->wearpos3 < 12 )
        figure->slots[type->wearpos3] = 0;
}

bool
GameCore_HandlePlayerModelPacket(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktIfSetPlayerModel const* const p = &packet->_if_setplayermodel;
    int const name = packet->packet_type;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct ComponentPlayer* figure;
    int32_t node;

    if( name != PKT_NAME_IF_SETPLAYERMODEL_SELF && name != PKT_NAME_IF_SETPLAYERMODEL_BASECOLOUR &&
        name != PKT_NAME_IF_SETPLAYERMODEL_BODYTYPE && name != PKT_NAME_IF_SETPLAYERMODEL_OBJ )
        return false;
    node = GameCore_FindComponent(core, p->component_id);
    if( node < 0 || !player || (name == PKT_NAME_IF_SETPLAYERMODEL_OBJ && p->value < 0) )
        return true;
    figure = get_component_player(core, p->component_id, player);
    if( name == PKT_NAME_IF_SETPLAYERMODEL_SELF )
    {
        memcpy(figure->kits, player->appearance.identkit, sizeof(figure->kits));
        memcpy(figure->colours, player->appearance.colors, sizeof(figure->colours));
        memcpy(
            figure->slots,
            p->value ? player->appearance.slots : player->appearance.identkit,
            sizeof(figure->slots));
        figure->gender = player->gender;
    }
    else if( name == PKT_NAME_IF_SETPLAYERMODEL_BASECOLOUR && p->index >= 0 && p->index < 5 )
        figure->colours[p->index] = p->value;
    else if( name == PKT_NAME_IF_SETPLAYERMODEL_BODYTYPE )
        set_body_type(core, figure, player, p->value);
    else if( name == PKT_NAME_IF_SETPLAYERMODEL_OBJ )
        wear_obj(core, figure, p->value);
    Interface_SetModel(
        core->interface,
        node,
        lock_player_model(
            core,
            UITREE_SCENE_IF_PLAYER_MODEL_BASE + (int)(figure - core->component_players.items),
            figure->slots,
            figure->colours,
            figure->gender));
    return true;
}
