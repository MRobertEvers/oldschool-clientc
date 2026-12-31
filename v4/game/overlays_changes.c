/* What is over the actors in this picture: World says who has something to show, their types and
 * Scene how it looks, the camera where that is on the canvas; Overlays puts it together. And the
 * layers that scripts hang there. */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/old_letters.h"
#include "game/paint.h"
#include "game/revision_rules.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_host.h"
#include "game/rs_friends_chat.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/world_changes.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "interface/layers.h"
#include "render/torirs_world_projection.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_model.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_host.h"

#include <assert.h>
#include <string.h>

enum
{
    /* The reference's own, whatever the picture is drawn with. */
    NEAR_PLANE = 50,
    OVER_HEAD = 15,
    UNDER_FEET = 15,
    HEIGHT_OF_NOTHING = 200,  /* an actor whose model is not here */
    PRAYERS = 24,             /* frames of "headicons_prayer" */
    PRAYER_ICONS_GROUP = 440, /* what an npc's type calls that sprite */
    ARROW_LIFT = 28,
    BLINK = 10,
    OLD_BAR_REST = 100, /* of the 400 cycles that a blow counts, the bar is not shown in these */
    OLD_ICONS = 8,
    OLD_ARROW = 2, /* a frame of "headicons" */
    OLD_ARROW_PLAYER = 7
};

/* ---- where ---- */

/* `up`: over `ground`. */
static struct OverlayPoint
point_at(
    struct GameCore const* core,
    struct WorldPictureCamera const* eye,
    int x,
    int z,
    int ground,
    int up)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    struct OverlayPoint at = { 0 };

    /* The outermost tiles have no ground. */
    at.is = x >= 128 && z >= 128 &&
            ToriRS_WorldProjectPoint(
                &eye->camera,
                &eye->pos,
                view->x,
                view->y,
                view->w,
                view->h,
                NEAR_PLANE,
                x,
                ground - up,
                z,
                &at.x,
                &at.y) != 0;
    return at;
}

/* Up is less. A large npc stands on the highest ground of its square: its corners, and those of the
 * tiles in it. */
static int
ground_under(
    struct World const* world,
    int x,
    int z,
    int level,
    int square)
{
    int const half = square / 2;
    int const corners[4][2] = {
        { x - half, z - half },
        { x - half, z + half },
        { x + half, z - half },
        { x + half, z + half }
    };
    int ground = World_HeightAt(world, x, z, level);

    if( square <= 0 )
        return ground;
    for( int tile_x = ((x - half) >> 7) + 1; tile_x <= (x + half) >> 7; tile_x++ )
        for( int tile_z = ((z - half) >> 7) + 1; tile_z <= (z + half) >> 7; tile_z++ )
        {
            int const height = World_HeightAt(world, tile_x << 7, tile_z << 7, level);

            ground = height < ground ? height : ground;
        }
    for( int i = 0; i < 4; i++ )
    {
        int const height = World_HeightAt(world, corners[i][0], corners[i][1], level);

        ground = height < ground ? height : ground;
    }
    return ground;
}

static struct WorldEntity_NPC const*
npc_at(
    struct GameCore const* core,
    int at)
{
    return World_EntityPoolGet(&core->world->root->entities.npc, at);
}

static struct WorldEntity_Player const*
player_at(
    struct GameCore const* core,
    int at)
{
    return World_EntityPoolGet(&core->world->root->entities.player, at);
}

/* As he stands in this picture. */
static int
model_height(
    struct GameCore* core,
    int entity,
    enum LookOf of,
    int at)
{
    struct WorldLook* const look = Looks_Find(&core->world->looks, entity);
    struct ToriDraw_Model const* model = NULL;
    int height = 0;

    if( look )
    {
        /* The Painter may not have met him yet. */
        look->of = of;
        look->at = at;
        look->worn = -1;
        look->view = of == LOOK_OF_NPC ? npc_at(core, at)->view_placement.view_id
                                       : player_at(core, at)->view_placement.view_id;
        model = GameCore_PoseEntity(core, look);
    }
    for( int i = 0; model && i < model->vertex_count; i++ )
        height = -(int)model->vertices_y[i] > height ? -(int)model->vertices_y[i] : height;
    return height > 0 ? height : HEIGHT_OF_NOTHING;
}

/* ---- what one shows ---- */

static struct OverlaySprite
sprite_of(
    struct GameCore* core,
    SceneId id,
    int frame)
{
    union SceneData const* const data = id ? Scene_Get(core->scene, id) : NULL;

    return (struct OverlaySprite){
        id, frame, data && frame < data->sprite.count ? data->sprite.frames[frame] : NULL
    };
}

static bool
is_late(struct OverlaySprite const* sprite)
{
    return sprite->id && !sprite->art;
}

static struct OverlayFont
font_of(
    struct GameCore* core,
    char const* name)
{
    int const font = Revision_FindFont(core->revision, name);
    int const id = font >= 0 ? GameCore_LoadFont(core, font) : 0;
    union SceneData const* const data = id ? Scene_Get(core->scene, id) : NULL;

    return (struct OverlayFont){ id, data ? data->font : NULL };
}

static bool
shows_anything(struct OverlayActor const* a)
{
    bool any = a->bar.type || a->health_most > 0 || a->said || a->name || a->icon_count > 0;

    for( int i = 0; i < OVERLAY_HITS; i++ )
        any |= a->hits[i].is;
    return any;
}

/* The same for a player and an npc. */
static void
look_at_combat(
    struct GameCore* core,
    struct WorldEntityFacet_Combat const* combat,
    struct OverlayActor* a)
{
    int const cycle = core->world->root->cycle;
    struct RS_Hitsplats const* const types = Configs_Hitsplats(core->configs);

    _Static_assert(WORLD_ENTITY_DAMAGE_SLOTS == OVERLAY_HITS, "as many places");
    if( combat->healthbar_type >= 0 && combat->healthbar_end_cycle > cycle )
    {
        struct RS_HealthbarType const* const type =
            RS_Healthbars_TypeFor(Configs_Healthbars(core->configs), combat->healthbar_type);

        a->bar = (struct OverlayBar){
            .type = type,
            .front = sprite_of(core, GameCore_LoadGraphic(core, type->front_sprite), 0),
            .back = sprite_of(core, GameCore_LoadGraphic(core, type->back_sprite), 0),
            .elapsed = cycle - combat->healthbar_start_cycle,
            .before = combat->healthbar_held_fill,
            .from = combat->healthbar_start_fill,
            .to = combat->healthbar_end_fill,
            .cycles = combat->healthbar_duration,
        };
        /* Its first time: it comes a picture later, and is no green and red box until then. */
        if( is_late(&a->bar.front) || is_late(&a->bar.back) )
            a->bar.type = NULL;
    }
    for( int i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        int type;

        if( combat->damage_start_cycles[i] > cycle || combat->damage_cycles[i] <= cycle )
            continue;
        /* What it looks like varps choose, also while it is shown. */
        type = RS_Hitsplats_ResolveType(types, &core->varps, combat->damage_types[i]);
        if( type < 0 )
            continue;
        a->hits[i].sprite =
            sprite_of(core, GameCore_LoadGraphic(core, RS_Hitsplats_SpriteFor(types, type)), 0);
        a->hits[i].is = !is_late(&a->hits[i].sprite);
        a->hits[i].text_down = RS_Hitsplats_TextOffsetYFor(types, type);
        a->hits[i].damage = combat->damage_values[i];
    }
}

/* All the art of 2004 is in one sprite for each sort, and what the server names is a frame of it.
 * A cache of today has types, that name sprites. */
static bool
is_of_2004(struct GameCore* core)
{
    return GameCore_ClientSprite(core, STATIC_SPRITE_HITMARKS) != 0;
}

static void
look_at_old_combat(
    struct GameCore* core,
    struct WorldEntityFacet_Combat const* combat,
    struct OverlayActor* a)
{
    int const cycle = core->world->root->cycle;
    SceneId const marks = GameCore_ClientSprite(core, STATIC_SPRITE_HITMARKS);

    if( combat->combat_cycle > cycle + OLD_BAR_REST )
    {
        a->health = combat->health;
        a->health_most = combat->total_health;
    }
    for( int i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        if( combat->damage_cycles[i] <= cycle )
            continue;
        a->hits[i].is = true;
        a->hits[i].sprite = sprite_of(core, marks, combat->damage_types[i]);
        a->hits[i].damage = combat->damage_values[i];
    }
}

/* A bit for each. */
static void
look_at_old_icons(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct OverlayActor* a)
{
    SceneId const icons = GameCore_ClientSprite(core, STATIC_SPRITE_HEADICONS);

    for( int i = 0; i < OLD_ICONS; i++ )
        if( player->headicon >> i & 1 )
            a->icons[a->icon_count++] = sprite_of(core, icons, i);
}

/* He has turned off what others say, or has it of his friends alone. */
static bool
hears(
    struct GameCore const* core,
    char const* name)
{
    int const mode = core->chat_filters[RS_UI_CHAT_FILTER_PUBLIC];

    return mode == 0 || mode == 3 || (mode == 1 && RS_Social_IsFriend(&core->friends, name));
}

static void
look_at_speech(
    struct GameCore* core,
    struct WorldEntityFacet_Chat const* chat,
    struct OverlayActor* a)
{
    struct OldChatRules const* effects;

    if( chat->timer <= 0 || chat->text == MOVER_TEXT_NONE )
        return;
    a->said = World_ChatText(core->world->root, chat);
    a->said_colour = RS_Chat_EffectColourArgb(chat->colour, chat->timer, core->world->root->cycle);
    if( !Interface_HasFrame(core->interface) )
        return;
    effects = RevisionRules_OldChat(core->revision->protocol->number);
    a->said_left = chat->timer;
    if( chat->effect > 0 && chat->effect <= effects->count )
        a->said_effect = effects->shown[chat->effect - 1];
}

/* `level`: his own, of a deck. */
static void
place(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct OverlayActor* a,
    struct WorldEntityFacet_ViewPlacement const* on,
    struct WorldEntityFacet_DrawPosition const* at,
    int level,
    int height,
    int square)
{
    struct GameWorld* const w = core->world;
    int x = (int)at->x;
    int z = (int)at->z;
    int const ground = on->view_id != WORLDVIEW_ROOT
                           ? GameWorld_GroundAt(w, on->view_id, x, z, level, true)
                           : ground_under(w->root, x, z, GameWorld_PlayerFloor(w), square);

    GameWorld_DeckToMap(w, on->view_id, &x, &z);

    a->over = point_at(core, eye, x, z, ground, height + OVER_HEAD);
    a->head = point_at(core, eye, x, z, ground, height);
    a->middle = point_at(core, eye, x, z, ground, height / 2);
}

/* ---- npcs ---- */

/* The server's, or those of its type. An old cache states the frame alone. */
static void
look_at_npc_icons(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc,
    struct ToriRS_Npctype const* type,
    struct OverlayActor* a)
{
    _Static_assert(TORIRS_NPCTYPE_HEADICON_SLOTS == WORLD_NPC_HEADICON_SLOTS, "as many places");
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        int group = npc->headicon_custom ? npc->headicon_group[i] : type->head_icon_group[i];
        int const frame = npc->headicon_custom ? npc->headicon_index[i] : type->head_icon_index[i];

        if( frame < 0 || (npc->headicon_custom && group < 0) )
            continue;
        group = group < 0 ? PRAYER_ICONS_GROUP : group;
        a->icons[i] = sprite_of(
            core,
            group == PRAYER_ICONS_GROUP
                ? GameCore_ClientSprite(core, STATIC_SPRITE_HEADICONS_PRAYER)
                : GameCore_LoadGraphic(core, group),
            frame);
        a->icon_count = i + 1;
    }
}

static int
npc_height(
    struct GameCore* core,
    int at,
    struct ToriRS_Npctype const* type)
{
    struct WorldEntity_NPC const* const npc = npc_at(core, at);

    return (type->height >= 0 ? type->height
                              : model_height(core, npc->element_id, LOOK_OF_NPC, at)) +
           GameCore_SequenceHeight(core, &npc->animation);
}

static int
player_height(
    struct GameCore* core,
    int at)
{
    struct WorldEntity_Player const* const player = player_at(core, at);

    return model_height(core, player->element_id, LOOK_OF_PLAYER, at) +
           GameCore_SequenceHeight(core, &player->animation);
}

/* Whoever is on a boat that lies flat, or is not drawn, is not seen. */
static bool
is_seen(
    struct GameCore const* core,
    struct WorldEntityFacet_ViewPlacement const* where)
{
    struct Wev const* const boat =
        where->view_id != WORLDVIEW_ROOT ? &core->world->boats.wevs[where->view_id] : NULL;

    return !where->parked && (!boat || (boat->render_visible && !boat->flattened));
}

static void
place_npc(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct OverlayActor* a,
    int at,
    struct ToriRS_Npctype const* type)
{
    struct WorldEntity_NPC const* const npc = npc_at(core, at);
    int const view = npc->view_placement.view_id;

    place(
        core,
        eye,
        a,
        &npc->view_placement,
        &npc->draw_position,
        view != WORLDVIEW_ROOT ? GameWorld_DeckLevel(core->world, view) : 0,
        npc_height(core, at, type),
        type->footprint_size);
}

static void
place_player(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct OverlayActor* a,
    int at)
{
    struct WorldEntity_Player const* const player = player_at(core, at);

    place(
        core,
        eye,
        a,
        &player->view_placement,
        &player->draw_position,
        player->grid_position.level,
        player_height(core, at),
        0);
}

static void
put_npcs(
    struct GameCore* core,
    struct WorldPictureCamera const* eye)
{
    struct World_EntityPool const* const pool = &core->world->root->entities.npc;
    bool const old = is_of_2004(core);

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* const npc = npc_at(core, i);
        struct ToriRS_Npctype const* const type = Configs_Npc(core->configs, npc->npc_id);
        struct OverlayActor a = { 0 };

        if( npc->multinpc_hidden || !is_seen(core, &npc->view_placement) )
            continue;
        look_at_speech(core, &npc->chat, &a);
        if( old )
            look_at_old_combat(core, &npc->combat, &a);
        else
        {
            look_at_combat(core, &npc->combat, &a);
            look_at_npc_icons(core, npc, type, &a);
        }
        if( !shows_anything(&a) )
            continue;
        place_npc(core, eye, &a, i, type);
        (void)(old ? Overlays_AddOldActor : Overlays_AddActor)(&core->overlays, &a);
    }
}

/* ---- players ---- */

/* The setting "player names", as a script handed it over. The cache's own scripts draw none. */
static bool
name_is_shown(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    char const* name)
{
    struct RS_CS2Host* const host = core->cs2;
    struct RS_FriendsChat const* const chat = &host->tables->friends_chat;
    int const names = host->client.draw_player_names;
    int friend;

    /* Of a pile only one stands there. */
    if( !names || player->hidden || player->drawn_scene_cycle != core->world->root->scene_cycle )
        return false;
    if( player->server_pid == GameWorld_LocalPid(core->world) )
        return (names & RS_CS2_DRAW_NAMES_SELF) != 0;
    if( names & RS_CS2_DRAW_NAMES_OTHERS )
        return true;
    friend = names & RS_CS2_DRAW_NAMES_FRIENDS ? RS_Social_FriendIndex(&core->friends, name) : -1;
    if( friend >= 0 && RS_Social_FriendWorld(&core->friends, friend) > 0 )
        return true;
    for( int i = 0; (names & RS_CS2_DRAW_NAMES_CLAN) && chat->in_channel && i < chat->member_count;
         i++ )
        if( RS_FriendsChat_NamesEqual(chat->members[i].name, name) )
            return true;
    return false;
}

/* The skull, then a prayer for each bit, from below. */
static void
look_at_player_icons(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct OverlayActor* a)
{
    if( player->skull_icon >= 0 )
        a->icons[a->icon_count++] = sprite_of(
            core, GameCore_ClientSprite(core, STATIC_SPRITE_HEADICONS_PK), player->skull_icon);
    for( int i = 0; i < PRAYERS; i++ )
        if( player->headicon >> i & 1 )
            a->icons[a->icon_count++] =
                sprite_of(core, GameCore_ClientSprite(core, STATIC_SPRITE_HEADICONS_PRAYER), i);
}

/* Returns the lift of the one whom the arrow points at. */
static int
put_players(
    struct GameCore* core,
    struct WorldPictureCamera const* eye)
{
    struct World* const world = core->world->root;
    struct World_EntityPool const* const pool = &world->entities.player;
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    bool const old = is_of_2004(core);
    int lift = 0;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* const player = player_at(core, i);
        char const* const name = World_PlayerName(world, player);
        bool const hinted =
            hint->type == RS_HINT_ARROW_PLAYER && player->server_pid == hint->target;
        struct OverlayActor a = { .player = true, .hidden = player->hidden };
        int over;

        if( !is_seen(core, &player->view_placement) )
            continue;
        if( !old || hears(core, name) )
            look_at_speech(core, &player->chat, &a);
        (old ? look_at_old_combat : look_at_combat)(core, &player->combat, &a);
        (old ? look_at_old_icons : look_at_player_icons)(core, player, &a);
        if( name_is_shown(core, player, name) )
            a.name = name;
        if( !shows_anything(&a) && !hinted )
            continue;
        place_player(core, eye, &a, i);
        over = (old ? Overlays_AddOldActor : Overlays_AddActor)(&core->overlays, &a);
        lift = hinted ? over : lift;
    }
    return lift;
}

/* ---- the hint arrow ---- */

static void
put_arrow(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    int player_lift)
{
    struct World* const world = core->world->root;
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    bool const old = is_of_2004(core);
    bool const at_player = hint->type == RS_HINT_ARROW_PLAYER;
    SceneId const arrows =
        !hint->type ? 0
                    : GameCore_ClientSprite(
                          core, old ? STATIC_SPRITE_HEADICONS : STATIC_SPRITE_HEADICONS_HINT);
    int const frame = !old ? at_player : at_player ? OLD_ARROW_PLAYER : OLD_ARROW;
    struct OverlaySprite const arrow = sprite_of(core, arrows, frame);
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;
    struct RS_EntitySync* const who = &core->world->sync;
    struct OverlayActor a = { 0 };
    int at;

    if( !arrow.art )
        return;
    if( hint->type == RS_HINT_ARROW_PLAYER )
    {
        if( !RS_EntitySync_FindPlayer(who, hint->target, &at, NULL) )
            return;
        player = player_at(core, at);
        if( player->hidden || !is_seen(core, &player->view_placement) )
            return;
        place_player(core, eye, &a, at);
        Overlays_AddArrow(
            &core->overlays, &a.over, &arrow, (old ? 0 : arrow.art->trim_height) + player_lift);
        return;
    }
    if( core->steps % (2 * BLINK) >= BLINK )
        return;
    if( hint->type == RS_HINT_ARROW_NPC )
    {
        struct ToriRS_Npctype const* type;

        if( !RS_EntitySync_FindNpc(who, hint->target, &at, NULL) )
            return;
        npc = npc_at(core, at);
        if( npc->multinpc_hidden || !is_seen(core, &npc->view_placement) )
            return;
        type = Configs_Npc(core->configs, npc->npc_id);
        place_npc(core, eye, &a, at, type);
    }
    else if( hint->type == RS_HINT_ARROW_COORD )
    {
        int const x = RS_HintArrow_CoordFineX(hint, world->_base_tile_x);
        int const z = RS_HintArrow_CoordFineZ(hint, world->_base_tile_z);

        if( x >= 128 && z >= 128 && x < world->_scene_size * 128 && z < world->_scene_size * 128 )
            a.over = point_at(
                core,
                eye,
                x,
                z,
                World_HeightAt(world, x, z, GameWorld_PlayerFloor(core->world)),
                hint->height * 2);
    }
    Overlays_AddArrow(&core->overlays, &a.over, &arrow, ARROW_LIFT);
}

/* ---- the picture ---- */

int
GameCore_AnswerTreeOverlays(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    assert(request->kind == UITREE_HOST_GET_ENTITY_OVERLAYS);
    *request->u.get_entity_overlays.out_items = core->overlays.items;
    *request->u.get_entity_overlays.out_clip_x = 0;
    *request->u.get_entity_overlays.out_clip_y = 0;
    *request->u.get_entity_overlays.out_clip_w = core->config.canvas_width;
    *request->u.get_entity_overlays.out_clip_h = core->config.canvas_height;
    return 1; /* v3 has no entry for none; how many there are is known when the picture is
                 painted */
}

void
GameCore_BindOverlaysEntry(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    core->entries.overlays = NULL;
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_ENTITY_OVERLAY &&
            list->cmds[i].entity_overlay_source == UITREE_EMIT_OVERLAY_ENTITY )
            core->entries.overlays = &list->cmds[i];
}

void
GameCore_PaintOverlays(struct GameCore* core)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    struct UITreeEmitDesc* const entry = core->picture.interface ? core->entries.overlays : NULL;
    struct WorldPictureCamera eye;
    struct OverlaysLook look;

    if( !entry )
        return;
    entry->entity_overlay_count = 0;
    if( view->kind != UITREE_EMIT_WORLD || !core->picture.world )
        return;
    eye = GameCore_PictureCamera(core);
    look = (struct OverlaysLook){ .view_x = view->x,
                                  .view_y = view->y,
                                  .view_width = view->w,
                                  .view_height = view->h,
                                  .cycle = core->world->root->cycle,
                                  .plain_speech = core->client_varps.plain_speech,
                                  .small = font_of(core, "p11"),
                                  .bold = font_of(core, "b12") };
    if( core->cs2->client.draw_player_names )
        look.names = font_of(core, "p12");
    Overlays_Begin(&core->overlays, &look);
    put_npcs(core, &eye);
    put_arrow(core, &eye, put_players(core, &eye));
    Overlays_End(&core->overlays);
    GameCore_PaintLetters(core);
    GameCore_PluginsPaintWorld(core);
    GameCore_DrawTapText(core);
    entry->entity_overlays = core->overlays.items;
    entry->entity_overlay_count = core->overlays.count;
    entry->clip = (struct UITreeEmitClip){ view->x, view->y, view->w, view->h };
}

/* ---- the layers of scripts ---- */

void
GameCore_OpenOverlays(struct GameCore* core)
{
    Interface_MakeWorldLayers(core->interface);
}

/* Fine units of the big map, and the ground there. */
struct Anchor
{
    int x;
    int z;
    int ground;
    int height; /* of whom it hangs over */
    bool seen;
};

static void
anchor_actor(
    struct GameCore* core,
    struct WorldEntityFacet_ViewPlacement const* on,
    struct WorldEntityFacet_DrawPosition const* at,
    int level,
    struct Anchor* out)
{
    struct GameWorld* const w = core->world;

    out->x = (int)at->x;
    out->z = (int)at->z;
    out->seen &= is_seen(core, on);
    if( !out->seen )
        return;
    out->ground = GameWorld_GroundAt(
        w,
        on->view_id,
        out->x,
        out->z,
        on->view_id != WORLDVIEW_ROOT ? level : GameWorld_PlayerFloor(w),
        true);
    GameWorld_DeckToMap(w, on->view_id, &out->x, &out->z);
}

/* Where it hangs. False: that is nowhere any more, and the script is not told. */
static bool
anchor_of(
    struct GameCore* core,
    struct RS_Overlay const* over,
    bool shows,
    struct Anchor* out)
{
    struct World* const world = core->world->root;
    int const floor = GameWorld_PlayerFloor(core->world);
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;
    int level;
    int at;

    *out = (struct Anchor){ .seen = shows };
    if( over->anchor == RS_OVERLAY_ANCHOR_STATIC )
    {
        if( !World_CoordToSceneTile(world, over->coord, &out->x, &out->z, &level) )
            return false;
        out->x = out->x * 128 + over->footprint_x * 64;
        out->z = out->z * 128 + over->footprint_z * 64;
        out->ground = World_HeightAt(world, out->x, out->z, floor);
        out->seen &= level == floor;
        return true;
    }
    if( over->anchor == RS_OVERLAY_ANCHOR_NPC )
    {
        if( !RS_EntitySync_FindNpc(&core->world->sync, over->uid, &at, NULL) )
            return false;
        npc = npc_at(core, at);
        level = npc->view_placement.view_id != WORLDVIEW_ROOT
                    ? GameWorld_DeckLevel(core->world, npc->view_placement.view_id)
                    : 0;
        anchor_actor(core, &npc->view_placement, &npc->draw_position, level, out);
        if( out->seen )
            out->height = model_height(core, npc->element_id, LOOK_OF_NPC, at);
        return true;
    }
    if( !RS_EntitySync_FindPlayer(&core->world->sync, over->uid, &at, NULL) )
        return false;
    player = player_at(core, at);
    anchor_actor(
        core, &player->view_placement, &player->draw_position, player->grid_position.level, out);
    if( out->seen )
        out->height = model_height(core, player->element_id, LOOK_OF_PLAYER, at);
    return true;
}

static void
place_layer(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct RS_Overlay const* over,
    struct InterfaceLayer const* layer,
    struct Anchor const* on)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    int const width = layer->width;
    int const height = layer->height;
    struct OverlayPoint const top =
        point_at(core, eye, on->x, on->z, on->ground, on->height + layer->lift);
    struct OverlayPoint const middle =
        point_at(core, eye, on->x, on->z, on->ground, on->height / 2 + layer->lift);
    struct OverlayPoint const foot =
        point_at(core, eye, on->x, on->z, on->ground, layer->lift - UNDER_FEET);
    int left = middle.x - width / 2;
    int up = middle.y - height / 2;
    bool on_canvas;

    if( over->band == RS_OVERLAY_BAND_ABOVE )
    {
        left = top.x - width / 2;
        up = top.y - height;
    }
    else if( over->band == RS_OVERLAY_BAND_BELOW )
    {
        left = foot.x - width / 2;
        up = foot.y;
    }
    on_canvas = top.is && middle.is && foot.is &&
                (width <= 0 || height <= 0 ||
                 (left + width > 0 && up + height > 0 && left < core->config.canvas_width &&
                  up < core->config.canvas_height));
    if( on_canvas )
        Interface_PlaceLayer(core->interface, layer->node, left - view->x, up - view->y);
    else
        Interface_HideLayer(core->interface, layer->node);
}

void
GameCore_PlaceScriptLayers(struct GameCore* core)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    struct RS_CS2Host* const host = core->cs2;
    struct WorldPictureCamera eye;

    if( !core->interface || !host || view->w <= 0 ||
        !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    if( !Interface_PlaceWorldLayers(core->interface, view->x, view->y, view->w, view->h) )
        return;
    eye = GameCore_PictureCamera(core);
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);
        struct InterfaceLayer layer;
        struct Anchor on;

        if( !over )
            continue;
        layer = Interface_FindLayer(core->interface, over->component_id);
        if( !anchor_of(core, over, layer.is_filled, &on) )
            RS_CS2Host_OverlayReap(host, i);
        else if( on.seen )
            place_layer(core, &eye, over, &layer, &on);
        else if( layer.is_filled )
            Interface_HideLayer(core->interface, layer.node);
    }
}
