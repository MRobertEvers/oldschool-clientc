/* Players on components of the interface: the player's head and figure, and figures that the server
 * dresses. */
#include "configs/configs.h"
#include "engine/entity_model_build.h"
#include "engine/player_appearance.h"
#include "engine/torirs_types.h"
#include "engine/uitree_anim.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/interface_part.h"
#include "game/recipes.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "ui/uitree_if_models.h"
#include "world/game_world.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* A component's own player. v3 names his model by his place in this list. */
struct ComponentFigure
{
    int component; /* -1: free */
    int slots[12];
    int kits[12]; /* what is under that which he wears */
    int colours[5];
    int gender;
};

/* Every kit and obj that a recipe names has been asked of Configs then. */
static void
know_worn(
    struct GameCore* core,
    int const slots[12])
{
    for( int i = 0; i < 12; i++ )
        if( Appearance_SlotKind(slots[i]) == APPEARANCE_SLOT_KIT )
            (void)Configs_Idk(core->configs, Appearance_SlotKit(slots[i]));
        else if( Appearance_SlotKind(slots[i]) == APPEARANCE_SLOT_OBJ )
            (void)Configs_Obj(core->configs, Appearance_SlotObj(slots[i]));
}

static int
dressed(
    struct GameCore* core,
    int name,
    int const slots[12],
    int const colours[5],
    int gender)
{
    static struct SceneRecipe recipe;

    know_worn(core, slots);
    Recipe_Player(&recipe, slots, colours, gender);
    return GameCore_SetComponentBody(core, name, &recipe);
}

int
GameCore_LockPlayerHead(struct GameCore* core)
{
    static struct SceneRecipe recipe;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);

    if( !player )
        return -1;
    if( player->transmog_npc_id >= 0 )
        return GameCore_LockNpcHead(core, player->transmog_npc_id);
    know_worn(core, player->appearance.slots);
    Recipe_PlayerHead(
        &recipe,
        player->appearance.slots,
        player->appearance.colors,
        player->gender,
        &core->revision->features);
    return GameCore_SetComponentBody(core, UITREE_SCENE_PLAYER_HEAD_ID, &recipe);
}

/* ---- the player's figure ---- */

/* The first kit of each part of the body that a player may choose. */
static int
somebody(struct GameCore* core)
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
    return dressed(core, UITREE_SCENE_PLAYER_MODEL_ID, slots, look.colors, look.gender);
}

static bool
is_own_figure(
    struct UITree const* tree,
    int32_t node)
{
    int const code = UITree_CompClientCode(tree, node);

    return UITree_CompType(tree, node) == UIELEM_RS_MODEL &&
           (code == UITREE_CLIENT_CODE_DESIGN_PREVIEW ||
            code == UITREE_CLIENT_CODE_LOCAL_PLAYER_MODEL);
}

static void
stand(
    struct GameCore* core,
    int32_t node,
    int sequence)
{
    GameCore_LockComponentAnimation(core, sequence);
    (void)UITree_SetModelAnimationAt(Interface_Tree(core->interface), node, sequence, 0, 0, 1);
}

static int
standing(struct GameCore const* core)
{
    return RevConfigRefs_Get(&core->revision->refs, "seq", "human_readyanim");
}

void
GameCore_InitPlayerFigures(
    struct GameCore* core,
    int group)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct UITreeNodeSet const* const nodes = UITree_GroupNodes(tree, group);

    for( int i = 0; nodes && i < nodes->count; i++ )
    {
        int32_t const node = nodes->slots[i];

        if( !is_own_figure(tree, node) || UITree_CompRsModel(tree, node)->gamecache_model_id >= 0 )
            continue;
        (void)UITree_SetModelAt(tree, node, somebody(core));
        stand(
            core,
            node,
            UITree_CompRsModel(tree, node)->anim_seq_id < 0
                ? standing(core)
                : UITree_CompRsModel(tree, node)->anim_seq_id);
    }
}

void
GameCore_ResetFigureAnimations(struct GameCore* core)
{
    struct UITree* const tree = Interface_Tree(core->interface);

    for( int i = 0; i < tree->models.count; i++ )
    {
        int32_t const node = tree->models.slots[i];

        if( is_own_figure(tree, node) &&
            UITree_CompRsModel(tree, node)->gamecache_model_id == UITREE_SCENE_PLAYER_MODEL_ID )
            stand(core, node, standing(core));
    }
}

/* It wears what he wears, and moves as he does. Seen from a little above, and it swings to and
 * fro. */
static void
show_player(
    struct GameCore* core,
    int32_t node,
    struct WorldEntity_Player const* player)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct UITreeArmRsModel const* const shown = UITree_CompRsModel(tree, node);
    struct WorldEntityFacet_AnimationStep const* const moves = &player->animation.secondary;
    bool const plays = moves->anim_id > 0;
    int const sequence = plays ? moves->anim_id : player->idle_animations.readyanim;
    int const yaw =
        (int)(sin((double)(core->steps + 1) / 40.0) * 256.0) & 0x7ff; /* v3's clock is one ahead */

    GameCore_LockComponentAnimation(core, sequence);
    (void)UITree_SetModelAt(
        tree,
        node,
        dressed(
            core,
            UITREE_SCENE_LOCAL_PLAYER_MODEL_ID,
            player->appearance.slots,
            player->appearance.colors,
            player->gender));
    (void)UITree_SetModelPoseAt(tree, node, shown->x_offset, shown->y_offset, 150, yaw, 0, 0);
    (void)UITree_SetModelAnimationAt(tree, node, sequence, plays ? moves->frame : 0, 0, 1);
}

void
GameCore_StepInterface(struct GameCore* core)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct UITree* tree;

    assert(core);
    if( !core->interface )
        return;
    tree = Interface_Tree(core->interface);
    for( int i = 0; player && i < tree->client_code.count; i++ )
    {
        int32_t const node = tree->client_code.slots[i];

        if( UITree_CompType(tree, node) == UIELEM_RS_MODEL &&
            UITree_CompClientCode(tree, node) == UITREE_CLIENT_CODE_LOCAL_PLAYER_MODEL )
            show_player(core, node, player);
    }
    (void)UITreeAnim_Advance(tree, Scene_ToriDraw(core->scene), 1);
}

/* ---- figures that the server dresses ---- */

static struct ComponentFigure*
figure_of(
    struct GameCore* core,
    int component,
    struct WorldEntity_Player const* player)
{
    struct InterfaceShows* const shows = &core->shows;
    struct ComponentFigure* free = NULL;

    for( int i = 0; i < shows->figure_count; i++ )
        if( shows->figures[i].component == component )
            return &shows->figures[i];
        else if( shows->figures[i].component < 0 && !free )
            free = &shows->figures[i];
    if( !free )
    {
        if( shows->figure_count == shows->figure_cap )
        {
            shows->figure_cap = shows->figure_cap ? shows->figure_cap * 2 : 8;
            shows->figures = ToriMem_Realloc(
                ToriMem_Ui(), shows->figures, (size_t)shows->figure_cap * sizeof(*shows->figures));
            assert(shows->figures);
        }
        free = &shows->figures[shows->figure_count++];
    }
    free->component = component;
    memcpy(free->slots, player->appearance.slots, sizeof(free->slots));
    memcpy(free->kits, player->appearance.identkit, sizeof(free->kits));
    memcpy(free->colours, player->appearance.colors, sizeof(free->colours));
    free->gender = player->gender;
    return free;
}

void
GameCore_FreePlayerFigures(
    struct GameCore* core,
    int group)
{
    for( int i = 0; i < core->shows.figure_count; i++ )
        if( core->shows.figures[i].component >> 16 == group )
            core->shows.figures[i].component = -1;
}

static int
first_kit(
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
    struct ComponentFigure* figure,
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
        else if( (kit = first_kit(core, part, body_type)) >= 0 )
            figure->slots[slot] = Appearance_PackKit(kit);
    }
}

static void
wear(
    struct GameCore* core,
    struct ComponentFigure* figure,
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
    struct ComponentFigure* figure;
    int32_t node;

    if( name != PKT_NAME_IF_SETPLAYERMODEL_SELF && name != PKT_NAME_IF_SETPLAYERMODEL_BASECOLOUR &&
        name != PKT_NAME_IF_SETPLAYERMODEL_BODYTYPE && name != PKT_NAME_IF_SETPLAYERMODEL_OBJ )
        return false;
    node = GameCore_FindComponent(core, p->component_id);
    if( node < 0 || !player || (name == PKT_NAME_IF_SETPLAYERMODEL_OBJ && p->value < 0) )
        return true;
    figure = figure_of(core, p->component_id, player);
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
        wear(core, figure, p->value);
    (void)UITree_SetModelAt(
        Interface_Tree(core->interface),
        node,
        dressed(
            core,
            UITREE_SCENE_IF_PLAYER_MODEL_BASE + (int)(figure - core->shows.figures),
            figure->slots,
            figure->colours,
            figure->gender));
    return true;
}
