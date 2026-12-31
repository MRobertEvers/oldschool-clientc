/* What is over the actors in this picture: World says who has something to show, their types and
 * Scene how it looks, the camera where that is on the canvas; Overlays puts it together. And the
 * layers that scripts hang there. */
#include "chat/chat_rules_2004.h"
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/combat_area_2004.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/private_messages_2004.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_host.h"
#include "game/rs_friends_chat.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_overhead_speech.h"
#include "game/rs_social.h"
#include "game/world_changes.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "interface/layers.h"
#include "painter/world_painter.h"
#include "playerdata/friends.h"
#include "playerdata/settings_2004.h"
#include "playerdata/variables.h"
#include "render/torirs_world_projection.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_model.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_host.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/ground.h"

#include <assert.h>
#include <string.h>

enum
{
    /* The reference's own, whatever the picture is drawn with. */
    NEAR_PLANE = 50,
    ABOVE_HEAD = 15,
    BELOW_FEET = 15,
    DEFAULT_ACTOR_HEIGHT = 200, /* an actor whose model is not here */
    PRAYERS = 24,               /* frames of "headicons_prayer" */
    PRAYER_ICONS_GROUP = 440,   /* what an npc's type calls that sprite */
    ARROW_LIFT = 28,
    BLINK = 10,
    BAR_HIDDEN_CYCLES_2004 =
        100, /* of the 400 cycles that a blow counts, the bar is not shown in these */
    ICON_COUNT_2004 = 8,
    ARROW_FRAME_2004 = 2, /* a frame of "headicons" */
    ARROW_FRAME_PLAYER_2004 = 7
};

/* ---- where ---- */

/* `up`: over `ground`. */
static struct OverlayPoint
project_point(
    struct GameCore const* core,
    struct WorldPictureCamera const* eye,
    int x,
    int z,
    int ground,
    int up)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct OverlayPoint at = { 0 };

    /* The outermost tiles have no ground. */
    at.is_visible = x >= 128 && z >= 128 &&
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

static struct WorldEntity_NPC const*
get_npc(
    struct GameCore const* core,
    int at)
{
    return GameWorld_GetNpc(core->world, at);
}

static struct WorldEntity_Player const*
get_player(
    struct GameCore const* core,
    int at)
{
    return GameWorld_GetPlayer(core->world, at);
}

/* As he stands in this picture. */
static int
get_model_height(
    struct GameCore* core,
    int entity,
    enum EntityModelKind of,
    int at)
{
    struct EntityModel* const look = EntityModels_FindModel(&core->world->entity_models, entity);
    struct ToriDraw_Model const* model = NULL;
    int height = 0;

    /* The Painter may not have met him yet. */
    struct PaintedEntity const where = { of,
                                         at,
                                         -1,
                                         of == ENTITY_MODEL_NPC
                                             ? get_npc(core, at)->view_placement.view_id
                                             : get_player(core, at)->view_placement.view_id };

    if( look )
        model = GameCore_PoseEntity(core, look, &where);
    for( int i = 0; model && i < model->vertex_count; i++ )
        height = -(int)model->vertices_y[i] > height ? -(int)model->vertices_y[i] : height;
    return height > 0 ? height : DEFAULT_ACTOR_HEIGHT;
}

/* ---- what one shows ---- */

static struct OverlaySprite
get_overlay_sprite(
    struct GameCore* core,
    SceneId id,
    int frame)
{
    union SceneData const* const data = id ? Scene_GetAsset(core->scene, id) : NULL;

    return (struct OverlaySprite){
        id, frame, data && frame < data->sprite.count ? data->sprite.frames[frame] : NULL
    };
}

static bool
is_sprite_loading(struct OverlaySprite const* sprite)
{
    return sprite->id && !sprite->art;
}

static struct OverlayFont
get_overlay_font(
    struct GameCore* core,
    char const* name)
{
    int const font = Revision_FindFont(core->revision, name);
    int const id = font >= 0 ? GameCore_LoadFont(core, font) : 0;
    union SceneData const* const data = id ? Scene_GetAsset(core->scene, id) : NULL;

    return (struct OverlayFont){ id, data ? data->font : NULL };
}

static bool
has_any_overlay(struct OverlayActor const* a)
{
    bool any = a->bar.type || a->health_max > 0 || a->speech || a->name || a->icon_count > 0;

    for( int i = 0; i < OVERLAY_HITS; i++ )
        any |= a->hits[i].is_set;
    return any;
}

/* The same for a player and an npc. */
static void
fill_combat(
    struct GameCore* core,
    struct WorldEntityFacet_Combat const* combat,
    struct OverlayActor* a)
{
    int const cycle = GameWorld_GetRootMap(core->world)->cycle;
    struct RS_Hitsplats const* const types = Configs_Hitsplats(core->configs);

    _Static_assert(WORLD_ENTITY_DAMAGE_SLOTS == OVERLAY_HITS, "as many places");
    if( combat->healthbar_type >= 0 && combat->healthbar_end_cycle > cycle )
    {
        struct RS_HealthbarType const* const type =
            RS_Healthbars_TypeFor(Configs_Healthbars(core->configs), combat->healthbar_type);

        a->bar = (struct OverlayBar){
            .type = type,
            .front = get_overlay_sprite(core, GameCore_LoadSprite(core, type->front_sprite), 0),
            .back = get_overlay_sprite(core, GameCore_LoadSprite(core, type->back_sprite), 0),
            .cycles_since_hit = cycle - combat->healthbar_start_cycle,
            .previous_fill = combat->healthbar_held_fill,
            .start_fill = combat->healthbar_start_fill,
            .end_fill = combat->healthbar_end_fill,
            .cycles = combat->healthbar_duration,
        };
        /* Its first time: it comes a picture later, and is no green and red box until then. */
        if( is_sprite_loading(&a->bar.front) || is_sprite_loading(&a->bar.back) )
            a->bar.type = NULL;
    }
    for( int i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        int type;

        if( combat->damage_start_cycles[i] > cycle || combat->damage_cycles[i] <= cycle )
            continue;
        /* What it looks like varps choose, also while it is shown. */
        type = RS_Hitsplats_ResolveType(
            types, PlayerData_GetVarps(core->player_data), combat->damage_types[i]);
        if( type < 0 )
            continue;
        a->hits[i].sprite = get_overlay_sprite(
            core, GameCore_LoadSprite(core, RS_Hitsplats_SpriteFor(types, type)), 0);
        a->hits[i].is_set = !is_sprite_loading(&a->hits[i].sprite);
        a->hits[i].text_offset_y = RS_Hitsplats_TextOffsetYFor(types, type);
        a->hits[i].damage = combat->damage_values[i];
    }
}

/* All the art of 2004 is in one sprite for each sort, and what the server names is a frame of it.
 * A cache of today has types, that name sprites. */
static bool
has_overlays_2004(struct GameCore* core)
{
    return GameCore_GetClientSprite(core, STATIC_SPRITE_HITMARKS) != 0;
}

static void
fill_combat_2004(
    struct GameCore* core,
    struct WorldEntityFacet_Combat const* combat,
    struct OverlayActor* a)
{
    int const cycle = GameWorld_GetRootMap(core->world)->cycle;
    SceneId const marks = GameCore_GetClientSprite(core, STATIC_SPRITE_HITMARKS);

    if( combat->combat_cycle > cycle + BAR_HIDDEN_CYCLES_2004 )
    {
        a->health = combat->health;
        a->health_max = combat->total_health;
    }
    for( int i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        if( combat->damage_cycles[i] <= cycle )
            continue;
        a->hits[i].is_set = true;
        a->hits[i].sprite = get_overlay_sprite(core, marks, combat->damage_types[i]);
        a->hits[i].damage = combat->damage_values[i];
    }
}

/* A bit for each. */
static void
fill_icons_2004(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct OverlayActor* a)
{
    SceneId const icons = GameCore_GetClientSprite(core, STATIC_SPRITE_HEADICONS);

    for( int i = 0; i < ICON_COUNT_2004; i++ )
        if( player->headicon >> i & 1 )
            a->icons[a->icon_count++] = get_overlay_sprite(core, icons, i);
}

static void
fill_speech(
    struct GameCore* core,
    struct WorldEntityFacet_Chat const* chat,
    struct OverlayActor* a)
{
    static enum OverlayEffect const k_effects[] = {
        [CHAT_EFFECT_NONE] = OVERLAY_EFFECT_NONE,     [CHAT_EFFECT_WAVE] = OVERLAY_EFFECT_WAVE,
        [CHAT_EFFECT_WAVE2] = OVERLAY_EFFECT_WAVE2,   [CHAT_EFFECT_SHAKE] = OVERLAY_EFFECT_SHAKE,
        [CHAT_EFFECT_SCROLL] = OVERLAY_EFFECT_SCROLL, [CHAT_EFFECT_SLIDE] = OVERLAY_EFFECT_SLIDE,
    };

    if( chat->timer <= 0 || chat->text == MOVER_TEXT_NONE )
        return;
    a->speech = GameWorld_GetOverheadText(core->world, chat);
    a->speech_colour = RS_Chat_EffectColourArgb(
        chat->colour, chat->timer, GameWorld_GetRootMap(core->world)->cycle);
    a->speech_cycles_left = chat->timer;
    if( Interface_HasGameframe(core->interface) )
    {
        a->speech_effect = k_effects[ChatRules2004_FindEffect(
            ChatRules2004_FindByRevision(core->protocol->number), chat->effect)];
        return;
    }
    /* Today's client numbers them in v3's order (game/rs_overhead_speech.h), which is this one. */
    if( chat->effect <= OVERLAY_EFFECT_SLIDE )
        a->speech_effect = (enum OverlayEffect)chat->effect;
    a->speech_letter_colours.colour = chat->colour;
    if( chat->pattern_length > 0 &&
        RS_OverheadSpeech_IsPattern(chat->pattern, chat->pattern_length) )
    {
        a->speech_letter_colours.pattern_length = chat->pattern_length;
        memcpy(a->speech_letter_colours.pattern, chat->pattern, chat->pattern_length);
    }
}

/* The player's setting: what is said is shown in yellow and stands still. */
static bool
is_speech_plain(struct GameCore* core)
{
    if( Interface_HasGameframe(core->interface) )
        return PlayerData_GetSettings2004(core->player_data)->plain_speech;
    return core->plain_speech_varp >= 0 &&
           PlayerData_GetVarp(core->player_data, core->plain_speech_varp) != 0;
}

/* `level`: his own, of a deck. */
static void
set_overlay_points(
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
    int const ground =
        on->view_id != WORLDVIEW_ROOT
            ? GameWorld_GroundHeightAt(w, on->view_id, x, z, level, true)
            : Ground_GetHeightUnderSquare(
                  GameWorld_GetRootMap(w), x, z, GameWorld_GetPlayerLevel(w), square);

    GameWorld_DeckToRootPosition(w, on->view_id, &x, &z);

    a->above_head = project_point(core, eye, x, z, ground, height + ABOVE_HEAD);
    a->head = project_point(core, eye, x, z, ground, height);
    a->middle = project_point(core, eye, x, z, ground, height / 2);
}

/* ---- npcs ---- */

/* The server's, or those of its type. An old cache states the frame alone. */
static void
fill_npc_icons(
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
        a->icons[i] = get_overlay_sprite(
            core,
            group == PRAYER_ICONS_GROUP
                ? GameCore_GetClientSprite(core, STATIC_SPRITE_HEADICONS_PRAYER)
                : GameCore_LoadSprite(core, group),
            frame);
        a->icon_count = i + 1;
    }
}

static int
get_npc_height(
    struct GameCore* core,
    int at,
    struct ToriRS_Npctype const* type)
{
    struct WorldEntity_NPC const* const npc = get_npc(core, at);

    return (type->height >= 0 ? type->height
                              : get_model_height(core, npc->element_id, ENTITY_MODEL_NPC, at)) +
           GameCore_GetSequenceHeight(core, &npc->animation);
}

static int
get_player_height(
    struct GameCore* core,
    int at)
{
    struct WorldEntity_Player const* const player = get_player(core, at);

    return get_model_height(core, player->element_id, ENTITY_MODEL_PLAYER, at) +
           GameCore_GetSequenceHeight(core, &player->animation);
}

/* Whoever is on a boat that lies flat, or is not drawn, is not seen. */
static bool
is_actor_visible(
    struct GameCore const* core,
    struct WorldEntityFacet_ViewPlacement const* where)
{
    struct Wev const* const boat = GameWorld_GetBoat(core->world, where->view_id);

    return !where->parked && (!boat || (boat->render_visible && !boat->flattened));
}

static void
set_npc_overlay_points(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct OverlayActor* a,
    int at,
    struct ToriRS_Npctype const* type)
{
    struct WorldEntity_NPC const* const npc = get_npc(core, at);
    int const view = npc->view_placement.view_id;

    set_overlay_points(
        core,
        eye,
        a,
        &npc->view_placement,
        &npc->draw_position,
        view != WORLDVIEW_ROOT ? GameWorld_GetDeckLevel(core->world, view) : 0,
        get_npc_height(core, at, type),
        type->footprint_size);
}

static void
set_player_overlay_points(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct OverlayActor* a,
    int at)
{
    struct WorldEntity_Player const* const player = get_player(core, at);

    set_overlay_points(
        core,
        eye,
        a,
        &player->view_placement,
        &player->draw_position,
        player->grid_position.level,
        get_player_height(core, at),
        0);
}

static void
add_npc_overlays(
    struct GameCore* core,
    struct WorldPictureCamera const* eye)
{
    bool const old = has_overlays_2004(core);
    struct WorldEntity_NPC const* npc;

    for( int i = -1; (npc = GameWorld_NextNpc(core->world, &i)); )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(core->configs, npc->npc_id);
        struct OverlayActor a = { 0 };

        if( npc->multinpc_hidden || !is_actor_visible(core, &npc->view_placement) )
            continue;
        fill_speech(core, &npc->chat, &a);
        if( old )
            fill_combat_2004(core, &npc->combat, &a);
        else
        {
            fill_combat(core, &npc->combat, &a);
            fill_npc_icons(core, npc, type, &a);
        }
        if( !has_any_overlay(&a) )
            continue;
        set_npc_overlay_points(core, eye, &a, i, type);
        (void)(old ? Overlays_AddActor2004 : Overlays_AddActor)(&core->overlays, &a);
    }
}

/* ---- players ---- */

/* The setting "player names", as a script handed it over. The cache's own scripts draw none. */
static bool
is_name_visible(
    struct GameCore* core,
    int at,
    struct WorldEntity_Player const* player,
    char const* name)
{
    struct RS_CS2Host* const host = core->cs2;
    struct RS_FriendsChat const* const chat = &host->tables->friends_chat;
    int const names = host->client.draw_player_names;

    /* Of a pile only one stands there. */
    if( !names || player->hidden ||
        !WorldPainter_IsPlayerPainted(core->painter, at, player->element_id) )
        return false;
    if( player->server_pid == GameWorld_LocalPid(core->world) )
        return (names & RS_CS2_DRAW_NAMES_SELF) != 0;
    if( names & RS_CS2_DRAW_NAMES_OTHERS )
        return true;
    if( (names & RS_CS2_DRAW_NAMES_FRIENDS) &&
        PlayerData_FindOnlineFriend(core->player_data, name) )
        return true;
    for( int i = 0; (names & RS_CS2_DRAW_NAMES_CLAN) && chat->in_channel && i < chat->member_count;
         i++ )
        if( RS_FriendsChat_NamesEqual(chat->members[i].name, name) )
            return true;
    return false;
}

/* The skull, then a prayer for each bit, from below. */
static void
fill_player_icons(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct OverlayActor* a)
{
    if( player->skull_icon >= 0 )
        a->icons[a->icon_count++] = get_overlay_sprite(
            core, GameCore_GetClientSprite(core, STATIC_SPRITE_HEADICONS_PK), player->skull_icon);
    for( int i = 0; i < PRAYERS; i++ )
        if( player->headicon >> i & 1 )
            a->icons[a->icon_count++] = get_overlay_sprite(
                core, GameCore_GetClientSprite(core, STATIC_SPRITE_HEADICONS_PRAYER), i);
}

/* Returns the lift of the one whom the arrow points at. */
static int
add_player_overlays(
    struct GameCore* core,
    struct WorldPictureCamera const* eye)
{
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    bool const old = has_overlays_2004(core);
    struct WorldEntity_Player const* player;
    int lift = 0;

    for( int i = -1; (player = GameWorld_NextPlayer(core->world, &i)); )
    {
        char const* const name = GameWorld_GetPlayerName(core->world, player);
        bool const hinted =
            hint->type == RS_HINT_ARROW_PLAYER && player->server_pid == hint->target;
        struct OverlayActor a = { .is_player = true, .is_hidden_staff = player->hidden };
        int over;

        if( !is_actor_visible(core, &player->view_placement) )
            continue;
        if( !old || PlayerData_IsSpeechShown(core->player_data, name) )
            fill_speech(core, &player->chat, &a);
        (old ? fill_combat_2004 : fill_combat)(core, &player->combat, &a);
        (old ? fill_icons_2004 : fill_player_icons)(core, player, &a);
        if( is_name_visible(core, i, player, name) )
            a.name = name;
        if( !has_any_overlay(&a) && !hinted )
            continue;
        set_player_overlay_points(core, eye, &a, i);
        over = (old ? Overlays_AddActor2004 : Overlays_AddActor)(&core->overlays, &a);
        lift = hinted ? over : lift;
    }
    return lift;
}

/* ---- the hint arrow ---- */

static void
add_hint_arrow(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    int player_lift)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    bool const old = has_overlays_2004(core);
    bool const at_player = hint->type == RS_HINT_ARROW_PLAYER;
    SceneId const arrows =
        !hint->type ? 0
                    : GameCore_GetClientSprite(
                          core, old ? STATIC_SPRITE_HEADICONS : STATIC_SPRITE_HEADICONS_HINT);
    int const frame = !old ? at_player : at_player ? ARROW_FRAME_PLAYER_2004 : ARROW_FRAME_2004;
    struct OverlaySprite const arrow = get_overlay_sprite(core, arrows, frame);
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;
    struct OverlayActor a = { 0 };
    int at;

    if( !arrow.art )
        return;
    if( hint->type == RS_HINT_ARROW_PLAYER )
    {
        at = GameWorld_FindPlayerIndex(core->world, hint->target);
        if( at < 0 )
            return;
        player = get_player(core, at);
        if( player->hidden || !is_actor_visible(core, &player->view_placement) )
            return;
        set_player_overlay_points(core, eye, &a, at);
        Overlays_AddArrow(
            &core->overlays,
            &a.above_head,
            &arrow,
            (old ? 0 : arrow.art->trim_height) + player_lift);
        return;
    }
    if( core->step_count % (2 * BLINK) >= BLINK )
        return;
    if( hint->type == RS_HINT_ARROW_NPC )
    {
        struct ToriRS_Npctype const* type;

        at = GameWorld_FindNpcIndex(core->world, hint->target);
        if( at < 0 )
            return;
        npc = get_npc(core, at);
        if( npc->multinpc_hidden || !is_actor_visible(core, &npc->view_placement) )
            return;
        type = Configs_Npc(core->configs, npc->npc_id);
        set_npc_overlay_points(core, eye, &a, at, type);
    }
    else if( hint->type == RS_HINT_ARROW_COORD )
    {
        int const x = RS_HintArrow_CoordFineX(hint, world->_base_tile_x);
        int const z = RS_HintArrow_CoordFineZ(hint, world->_base_tile_z);

        if( x >= 128 && z >= 128 && x < world->_scene_size * 128 && z < world->_scene_size * 128 )
            a.above_head = project_point(
                core,
                eye,
                x,
                z,
                Ground_GetHeight(world, x, z, GameWorld_GetPlayerLevel(core->world)),
                hint->height * 2);
    }
    Overlays_AddArrow(&core->overlays, &a.above_head, &arrow, ARROW_LIFT);
}

/* ---- the picture ---- */

int
GameCore_AnswerTreeOverlaysRequest(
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
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct UITreeEmitDesc* const entry =
        core->picture.interface_list ? core->entries.overlays : NULL;
    struct WorldPictureCamera eye;
    struct OverlaysSettings look;

    if( !entry )
        return;
    entry->entity_overlay_count = 0;
    if( view->kind != UITREE_EMIT_WORLD || !core->picture.world_order )
        return;
    eye = GameCore_GetPictureCamera(core);
    look = (struct OverlaysSettings){ .view_x = view->x,
                                      .view_y = view->y,
                                      .view_width = view->w,
                                      .view_height = view->h,
                                      .cycle = GameWorld_GetRootMap(core->world)->cycle,
                                      .plain_speech = is_speech_plain(core),
                                      .small = get_overlay_font(core, "p11"),
                                      .bold = get_overlay_font(core, "b12") };
    if( core->cs2->client.draw_player_names )
        look.names = get_overlay_font(core, "p12");
    Overlays_BeginFrame(&core->overlays, &look);
    add_npc_overlays(core, &eye);
    add_hint_arrow(core, &eye, add_player_overlays(core, &eye));
    Overlays_EndFrame(&core->overlays);
    GameCore_DrawCombatAreaSign(core);
    GameCore_PaintPrivateMessages(core);
    GameCore_PaintPluginsOverWorld(core);
    GameCore_DrawTapText(core);
    entry->entity_overlays = core->overlays.items;
    entry->entity_overlay_count = core->overlays.count;
    entry->clip = (struct UITreeEmitClip){ view->x, view->y, view->w, view->h };
}

/* ---- the layers of scripts ---- */

void
GameCore_AddWorldLayer(struct GameCore* core)
{
    Interface_AddWorldLayer(core->interface);
}

/* Fine units of the big map, and the ground there. */
struct LayerAnchor
{
    int x;
    int z;
    int ground;
    int height; /* of whom it hangs over */
    bool seen;
};

static void
set_actor_anchor(
    struct GameCore* core,
    struct WorldEntityFacet_ViewPlacement const* on,
    struct WorldEntityFacet_DrawPosition const* at,
    int level,
    struct LayerAnchor* out)
{
    struct GameWorld* const w = core->world;

    out->x = (int)at->x;
    out->z = (int)at->z;
    out->seen &= is_actor_visible(core, on);
    if( !out->seen )
        return;
    out->ground = GameWorld_GroundHeightAt(
        w,
        on->view_id,
        out->x,
        out->z,
        on->view_id != WORLDVIEW_ROOT ? level : GameWorld_GetPlayerLevel(w),
        true);
    GameWorld_DeckToRootPosition(w, on->view_id, &out->x, &out->z);
}

/* Where it hangs. False: that is nowhere any more, and the script is not told. */
static bool
find_layer_anchor(
    struct GameCore* core,
    struct RS_Overlay const* over,
    bool shows,
    struct LayerAnchor* out)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);
    int const floor = GameWorld_GetPlayerLevel(core->world);
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;
    int level;
    int at;

    *out = (struct LayerAnchor){ .seen = shows };
    if( over->anchor == RS_OVERLAY_ANCHOR_STATIC )
    {
        if( !Ground_FindTile(world, over->coord, &out->x, &out->z, &level) )
            return false;
        out->x = out->x * 128 + over->footprint_x * 64;
        out->z = out->z * 128 + over->footprint_z * 64;
        out->ground = Ground_GetHeight(world, out->x, out->z, floor);
        out->seen &= level == floor;
        return true;
    }
    if( over->anchor == RS_OVERLAY_ANCHOR_NPC )
    {
        at = GameWorld_FindNpcIndex(core->world, over->uid);
        if( at < 0 )
            return false;
        npc = get_npc(core, at);
        level = npc->view_placement.view_id != WORLDVIEW_ROOT
                    ? GameWorld_GetDeckLevel(core->world, npc->view_placement.view_id)
                    : 0;
        set_actor_anchor(core, &npc->view_placement, &npc->draw_position, level, out);
        if( out->seen )
            out->height = get_model_height(core, npc->element_id, ENTITY_MODEL_NPC, at);
        return true;
    }
    at = GameWorld_FindPlayerIndex(core->world, over->uid);
    if( at < 0 )
        return false;
    player = get_player(core, at);
    set_actor_anchor(
        core, &player->view_placement, &player->draw_position, player->grid_position.level, out);
    if( out->seen )
        out->height = get_model_height(core, player->element_id, ENTITY_MODEL_PLAYER, at);
    return true;
}

static void
place_script_layer(
    struct GameCore* core,
    struct WorldPictureCamera const* eye,
    struct RS_Overlay const* over,
    struct EntityLayer const* layer,
    struct LayerAnchor const* on)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    int const width = layer->width;
    int const height = layer->height;
    struct OverlayPoint const top =
        project_point(core, eye, on->x, on->z, on->ground, on->height + layer->extra_height);
    struct OverlayPoint const middle =
        project_point(core, eye, on->x, on->z, on->ground, on->height / 2 + layer->extra_height);
    struct OverlayPoint const foot =
        project_point(core, eye, on->x, on->z, on->ground, layer->extra_height - BELOW_FEET);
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
    on_canvas = top.is_visible && middle.is_visible && foot.is_visible &&
                (width <= 0 || height <= 0 ||
                 (left + width > 0 && up + height > 0 && left < core->config.canvas_width &&
                  up < core->config.canvas_height));
    if( on_canvas )
        Interface_MoveEntityLayer(core->interface, layer->node, left - view->x, up - view->y);
    else
        Interface_HideEntityLayer(core->interface, layer->node);
}

static void
hide_script_layers(struct GameCore* core)
{
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&core->cs2->tables->overlay, i);
        struct EntityLayer layer;

        if( !over )
            continue;
        layer = Interface_GetEntityLayer(core->interface, over->component_id);
        if( layer.is_filled )
            Interface_HideEntityLayer(core->interface, layer.node);
    }
}

void
GameCore_PlaceScriptLayers(struct GameCore* core)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct RS_CS2Host* const host = core->cs2;
    struct WorldPictureCamera eye;

    if( !core->interface || !host || !host->tables ) /* a revision before CS2 has no such layers */
        return;
    /* No world is shown, as on the welcome screen. To take the box's size would not do: v3 cuts
     * nothing at a box without one. */
    if( view->kind != UITREE_EMIT_WORLD )
    {
        hide_script_layers(core);
        return;
    }
    if( !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    if( !Interface_SetWorldLayerBox(core->interface, view->x, view->y, view->w, view->h) )
        return;
    eye = GameCore_GetPictureCamera(core);
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);
        struct EntityLayer layer;
        struct LayerAnchor on;

        if( !over )
            continue;
        layer = Interface_GetEntityLayer(core->interface, over->component_id);
        if( !find_layer_anchor(core, over, layer.is_filled, &on) )
            RS_CS2Host_OverlayReap(host, i);
        else if( on.seen )
            place_script_layer(core, &eye, over, &layer, &on);
        else if( layer.is_filled )
            Interface_HideEntityLayer(core->interface, layer.node);
    }
}
