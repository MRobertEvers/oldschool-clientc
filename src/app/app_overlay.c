/*
 * The overlay stage: where a primitive goes, and the per-surface windows.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "app/app_world_overlay_verts.h"
#include "editor/loc_editor_selection.h"
#include "engine/world_builder/scenery_element.h"
#include "game/rs_overhead_speech.h"
#include "telemetry/telemetry.h"

/**
 * Directions sampled around a projected mesh when reducing it to a hull.
 *
 * The reduction is what makes a mesh outline affordable. The exact hull of a
 * few thousand screen points costs an angular sort over all of them; the
 * extreme point along a FIXED direction is one multiply-add and one compare
 * per vertex. Every such extreme is a vertex of the true hull, so the polygon
 * built from them is inscribed in it — tighter than the real silhouette by at
 * most the sagitta of a 360/(2*N) degree arc, never looser — and it is capped
 * at 2*N points, which is what keeps a highlight's cost to the overlay budget
 * bounded no matter how detailed the model is.
 *
 * 16 directions is an 11.25 degree gap between samples: under half a percent
 * of the silhouette's radius, which is sub-pixel on anything short of a boss
 * filling the viewport.
 */
#define APP_OUTLINE_HULL_MESH_DIRECTIONS 16

/* Private to this unit, declared up front so definition order is free. */
static uint32_t
app_overlay_chat_colour(
    struct App* app,
    int chat_colour,
    int timer);

/*
 * The entity overlay STAGE -- everything drawn over the world that is not part
 * of the world: overhead chat, hitsplats, health bars, headicons, the outline
 * pass, and the plugin-authored polygons and labels that share the same list.
 *
 * A unity fragment of app.c, not a module. It is textually part of app.c's
 * translation unit and included at exactly the point it was cut from, so every
 * helper here stays static and every App field it reads stays where it was.
 * The split is for the reader: this is one subject, it is a fifth of the file,
 * and nothing above or below it needs to be read to follow it.
 *
 * What is NOT here is the part that has left: the overhead chat effect colours
 * are RS_Chat_EffectColourArgb's and the scripted `_7200` overlay store is
 * rs_entity_overlay.c's. What stays is the staging -- where each item goes,
 * which entity it belongs to, and in what order the list is built -- because
 * that is projection and App state, and neither travels.
 *
 * @see src/app.c
 */

void
app_overlay_push(
    struct App* app,
    struct UITreeEntityOverlay const* item)
{
    if( OverlayStage_OpenSurface(&app->overlays) == OVERLAY_SURFACE_PANEL )
    {
        /* PANEL is a staged, panel-local target. If the application did not
         * prepare an exact custom well, drawing is dropped rather than falling
         * through into the world list. That is the isolation boundary.
         * Only a plugin opens PANEL, so the wells exist whenever it is. */
        assert(app->panel_wells);
        PanelOverlayStage_Push(app->panel_wells, item);
        return;
    }

    /*
     * A tile marker that belongs in the scene leaves by the third door.
     *
     * Opened for the length of ONE draw_tile call and keyed to the tile that
     * call named, so every primitive the polygon helpers push while it is open
     * is a primitive of that marker. Nothing else can be in flight: the
     * helpers are called straight from the verb and do not re-enter.
     * Only a plugin opens it; under plugins=none there is no stage.
     */
    if( app->tile_marks && TileMarkStage_IsOpen(app->tile_marks) )
    {
        TileMarkStage_Push(app->tile_marks, item);
        return;
    }

    /*
     * Which list depends on the draw window that is open, and nothing above
     * this has to know which one that is.
     *
     * Every built-in overlay -- health bars, hitsplats, overhead chat, the
     * editor marks -- is built with no window open at all, so `canvas` is 0
     * for all of them and they land in the world list exactly as before. Only
     * an explicit plugin draw event flips it; PANEL returned above and can
     * never enter one of these game lists.
     */
    OverlayStage_Push(&app->overlays, OverlayStage_OpenSurface(&app->overlays), item);
}

/** How many items the open draw window has pushed, so a draw verb can report
 *  its own cost without knowing which list it landed in. */
int
app_overlay_count(struct App const* app)
{
    assert(app);
    /* The panel's staging is not the stage's, so its count is not either. */
    if( OverlayStage_OpenSurface(&app->overlays) == OVERLAY_SURFACE_PANEL )
    {
        assert(app->panel_wells);
        return PanelOverlayStage_StagedCount(app->panel_wells);
    }
    /* Nor is the tile-mark stage's. A marker drawn into the scene costs the
     * frame exactly what the same marker costs over it, and the budget has to
     * bill it, or "in the scene" would be a way to draw for free. */
    if( app->tile_marks && TileMarkStage_IsOpen(app->tile_marks) )
        return TileMarkStage_Count(app->tile_marks);
    return OverlayStage_Count(&app->overlays, OverlayStage_OpenSurface(&app->overlays));
}

/* The stage's tile key and the world's level count are one number. */
_Static_assert(
    TILE_MARK_STAGE_LEVELS == WORLD_MAP_TERRAIN_LEVELS,
    "a tile-mark key names every terrain level the world has");

/**
 * Empty the in-scene tile-marker list.
 *
 * Called from the same place the world overlay list is emptied, and for the
 * same reason: the two are one frame's worth of the same drawing, split only
 * by when it has to reach the raster. Emptying one and not the other would
 * leave a marker on screen for a tile nothing is marking any more.
 */
void
app_world_tile_marks_reset(struct App* app)
{
    assert(app);
    assert(app->tile_marks);
    TileMarkStage_Reset(app->tile_marks);
}

void
app_world_tile_mark_begin(
    struct App* app,
    int key,
    int clip_x,
    int clip_y,
    int clip_w,
    int clip_h)
{
    assert(app);
    assert(app->tile_marks);
    TileMarkStage_Begin(app->tile_marks, key, clip_x, clip_y, clip_w, clip_h);
}

void
app_world_tile_mark_end(struct App* app)
{
    assert(app);
    assert(app->tile_marks);
    TileMarkStage_End(app->tile_marks);
}

/**
 * Resolve every staged marker to the painter command it is drawn after.
 *
 * Run once a frame, after the paint and before the frame is handed over,
 * because the answer is a position in THIS paint's command list and there is
 * no such thing as a stable one: the buckets drain from wherever the camera
 * is, so the command that carries a tile moves every time the eye does.
 *
 * The command wanted is the LAST terrain command for the marked tile at the
 * marked level. Last, not first, because a tile can put down several storeys'
 * ground in one pass (a bridge deck over the ground below it) and a marker
 * emitted after the first of them would be painted over by the rest. The
 * level is part of the match for the same reason.
 *
 * Only the ROOT view is searched. A marker on a boat's deck is addressed in
 * that view's own tiles and would collide with a root tile of the same number;
 * markers there keep the overlay's always-on-top path, which is where the
 * bridge leaves them.
 *
 * Marks whose tile this paint never drew keep `after_command` at the sentinel
 * and sort to the end, where the walk's own "not reached yet" test stops at
 * them. They are counted rather than dropped: the count is the difference
 * between "behind the player" and "not drawn at all", which the picture cannot
 * tell apart.
 */
void
app_world_tile_marks_place(struct App* app)
{
    struct PaintersBuffer* buffer;
    struct TileMarkPlacement placement;
    int depth = 0;

    assert(app);
    assert(app->tile_marks);
    if( TileMarkStage_PlaceBegin(app->tile_marks, &placement) <= 0 )
        return;

    buffer = app->painter_buffer;
    if( buffer )
    {
        for( int at = 0; at < buffer->command_count; at++ )
        {
            struct PaintersElementCommand const* cmd = &buffer->commands[at];

            if( cmd->_bf_kind == PNTR_CMD_BEGIN_WORLD )
            {
                depth++;
                continue;
            }
            if( cmd->_bf_kind == PNTR_CMD_END_WORLD )
            {
                depth--;
                continue;
            }
            if( depth != 0 )
                continue;
            if( cmd->_bf_kind != PNTR_CMD_TERRAIN &&
                cmd->_bf_kind != PNTR_CMD_TERRAIN_PICK_ONLY )
                continue;
            TileMarkPlacement_Saw(
                &placement,
                at,
                TileMarkStage_Key(
                    (int)cmd->_terrain._bf_terrain_x,
                    (int)cmd->_terrain._bf_terrain_z,
                    (int)cmd->_terrain._bf_terrain_y));
        }
    }

    TileMarkStage_PlaceFinish(app->tile_marks, &placement);

    /* The two ways an in-scene marker can fail to appear, said out loud.
     * Neither is an error -- a tile off screen has no ground to be drawn
     * after, and the budget is the budget -- but both look exactly like "the
     * plugin drew nothing", which is the confusion this whole directory of
     * captures exists to stop. Only when there is something to say. */
    if( (app->tile_marks->unplaced || app->tile_marks->overflow) &&
        ToriTelemetry_DebugEnv("TORIRS_TRACE_PLUGIN_WORLD") )
        TORIRS_LOG(
            "PLUGIN_TILE_MARKS staged=%d unplaced=%d overflow=%d\n",
            app->tile_marks->count,
            app->tile_marks->unplaced,
            app->tile_marks->overflow);
}

/* One entity's overlay set. combat/damage state lives on the shared facet, so
 * players and NPCs go through the same body (reference drawEntities treats
 * them identically). */
/* The overhead chat effect colours are RS_Chat_EffectColourArgb's; this is the
 * spelling that reads the scene cycle they flash on. */
static uint32_t
app_overlay_chat_colour(
    struct App* app,
    int chat_colour,
    int timer)
{
    assert(app);
    return RS_Chat_EffectColourArgb(
        chat_colour, timer, app->world ? app->world->cycle : 0);
}

bool
app_overlay_chat_shown(struct WorldEntityFacet_Chat const* chat)
{
    assert(chat);
    return chat->timer > 0 && chat->text != MOVER_TEXT_NONE;
}

struct AppOverhead
app_overhead_of_npc(
    struct WorldEntity_NPC const* npc,
    struct ToriRS_Npctype const* npctype)
{
    assert(npc);
    /* A type is absent until its config has come. Only an npc's states a height;
     * a player's is always the model's (Actor.getLogicalHeight). */
    return (struct AppOverhead){
        .element_id = npc->element_id,
        .type_height = npctype ? npctype->height : -1,
        .footprint = npctype ? npctype->footprint_size : 0,
        .actor_level = -1,
        .animation = &npc->animation,
        .draw_position = &npc->draw_position,
        .placement = &npc->view_placement,
    };
}

struct AppOverhead
app_overhead_of_player(struct WorldEntity_Player const* player)
{
    assert(player);
    return (struct AppOverhead){
        .element_id = player->element_id,
        .type_height = -1,
        .actor_level = player->grid_position.level,
        .animation = &player->animation,
        .draw_position = &player->draw_position,
        .placement = &player->view_placement,
    };
}

int
app_overhead_height(
    struct App* app,
    struct AppOverhead* over)
{
    assert(app);
    assert(over);
    if( !over->height_known )
    {
        over->height = app_entity_overlay_height(app, over->element_id, over->type_height) +
                       app_actor_seq_vertical_offset(app, over->animation);
        over->height_known = true;
    }
    return over->height;
}

bool
app_overhead_project(
    struct App* app,
    struct AppOverhead const* over,
    int height_above_ground,
    int* out_x,
    int* out_y)
{
    assert(over);
    return app_world_project_actor_footprint(
               app,
               over->placement,
               over->actor_level,
               (int)over->draw_position->x,
               (int)over->draw_position->z,
               over->footprint,
               height_above_ground,
               out_x,
               out_y) != 0;
}

/* A line over a head, as it is drawn this frame. */
struct AppSpeech
{
    char const* text; /* escaped */
    struct ToriDraw_Font* font;
    int font_id;
    int x; /* its middle and its baseline */
    int y;
    enum RS_SpeechEffect effect;
    int cycle;
    int cycles_shown;
    int colour;
    uint32_t argb; /* of a line that has one colour */
    uint8_t const* pattern;
    int pattern_length;
};

struct AppSpeechClip
{
    int x;
    int y;
    int w; /* 0: none */
    int h;
};

/* Text over the world with its black shadow a pixel below. `x`: its middle. */
static void
app_overlay_push_speech_text(
    struct App* app,
    struct AppSpeech const* speech,
    int x,
    int y,
    char const* text,
    uint32_t argb,
    struct AppSpeechClip clip)
{
    struct UITreeEntityOverlay item = {
        .kind = UITREE_ENTITY_OVERLAY_TEXT,
        .x = x,
        .y = y + 1,
        .font_id = speech->font_id,
        .color = 0xff000000u,
        .clip_x = clip.x,
        .clip_y = clip.y,
        .clip_w = clip.w,
        .clip_h = clip.h,
    };

    snprintf(item.text, sizeof(item.text), "%s", text);
    app_overlay_push(app, &item);
    item.y = y;
    item.color = argb;
    app_overlay_push(app, &item);
}

/* The line letter by letter: each is moved, or has its colour, by itself. */
static void
app_overlay_push_speech_letters(
    struct App* app,
    struct AppSpeech const* speech,
    int middle_x,
    int y,
    struct AppSpeechClip clip)
{
    bool const coloured =
        RS_OverheadSpeech_HasLetterColours(speech->colour, speech->pattern_length);
    int const letters = (int)strlen(speech->text);
    int x = middle_x - ToriDraw2D_MeasureString(speech->font, speech->text) / 2;
    char letter[8];
    int number = 0;
    int size;

    for( int at = 0; (size = RS_OverheadSpeech_CopyLetter(speech->text, at, letter)) > 0;
         at += size, number++ )
    {
        int const width = ToriDraw2D_MeasureString(speech->font, letter);
        int right;
        int down;

        RS_OverheadSpeech_LetterOffset(
            speech->effect, number, speech->cycle, speech->cycles_shown, &right, &down);
        if( letter[0] != ' ' )
            app_overlay_push_speech_text(
                app,
                speech,
                x + width / 2 + right,
                y + down,
                letter,
                coloured
                    ? RS_OverheadSpeech_LetterColourArgb(
                          speech->colour, speech->pattern, speech->pattern_length, number, letters)
                    : speech->argb,
                clip);
        x += width;
    }
}

/* Overhead chat (deob Statics.method6278): one line, its colour and effect as
 * the speaker typed them, over the head. With the player's "Chat effects" off
 * every line is yellow and still. */
void
app_overlay_build_chat(
    struct App* app,
    struct AppOverhead* over,
    struct WorldEntityFacet_Chat const* chat,
    int font_id)
{
    struct AppSpeech speech = { .font_id = font_id };
    struct AppSpeechClip clip = { 0 };
    int down = 0;

    assert(over);
    assert(chat);
    if( !app_overlay_chat_shown(chat) || font_id < 0 )
        return;
    if( !app_overhead_project(app, over, app_overhead_height(app, over), &speech.x, &speech.y) )
        return;
    speech.font = ToriDraw_SceneFontGet(app->scene, font_id);
    if( !speech.font )
        return;
    speech.text = World_ChatText(app->world, chat);
    speech.cycle = app->world->cycle;
    speech.cycles_shown = RS_SPEECH_CYCLES - chat->timer;
    speech.argb = app_overlay_chat_colour(app, 0, chat->timer);
    if( app->plain_speech_varp < 0 ||
        VarPManager_GetVarp(&app->varps, app->plain_speech_varp) == 0 )
    {
        speech.argb = app_overlay_chat_colour(app, chat->colour, chat->timer);
        speech.colour = chat->colour;
        if( chat->pattern_length > 0 &&
            RS_OverheadSpeech_IsPattern(chat->pattern, chat->pattern_length) )
        {
            speech.pattern = chat->pattern;
            speech.pattern_length = chat->pattern_length;
        }
        /* The numbers are OldSchool's: 2004's first servers call a scroll 2. */
        if( app->net && app->net->rev->revision == GAMEPROTO_REVISION_OSRS )
            speech.effect = (enum RS_SpeechEffect)chat->effect;
    }

    if( speech.effect == RS_SPEECH_EFFECT_SCROLL )
    {
        /* From the right to the left, past a window of 100 pixels. */
        int const width = ToriDraw2D_MeasureString(speech.font, speech.text);

        clip = (struct AppSpeechClip){ speech.x - RS_SPEECH_SCROLL_HALF_WIDTH,
                                       app->world_views.emit_desc.y,
                                       2 * RS_SPEECH_SCROLL_HALF_WIDTH,
                                       app->world_views.emit_desc.h };
        speech.x += RS_SPEECH_SCROLL_HALF_WIDTH + width / 2 -
                    RS_OverheadSpeech_ScrollOffset(width, speech.cycles_shown);
    }
    else if( speech.effect == RS_SPEECH_EFFECT_SLIDE )
    {
        clip = (struct AppSpeechClip){ app->world_views.emit_desc.x,
                                       speech.y - speech.font->line_height - 1,
                                       app->world_views.emit_desc.w,
                                       speech.font->line_height + 6 };
        down = RS_OverheadSpeech_SlideOffset(speech.cycles_shown);
    }

    if( speech.effect == RS_SPEECH_EFFECT_WAVE || speech.effect == RS_SPEECH_EFFECT_WAVE2 ||
        speech.effect == RS_SPEECH_EFFECT_SHAKE ||
        RS_OverheadSpeech_HasLetterColours(speech.colour, speech.pattern_length) )
        app_overlay_push_speech_letters(app, &speech, speech.x, speech.y + down, clip);
    else
        app_overlay_push_speech_text(
            app, &speech, speech.x, speech.y + down, speech.text, speech.argb, clip);
}

int
app_overlay_player_hint_lift(
    int art_height,
    int player_lift)
{
    assert(art_height >= 0);
    return art_height + player_lift;
}

int
app_overlay_bars_base_lift(bool chat_shown)
{
    int lift = -2;

    /* The chat line's slot (deob: field683 = sy - var27, then var27 += 12). */
    if( chat_shown )
        lift += 12;
    return lift;
}

int
app_overlay_overhead_lift(
    bool chat_shown,
    int bars_lift)
{
    int lift = app_overlay_bars_base_lift(chat_shown);

    assert(bars_lift >= 0);
    /* Each bar: var27 += its height, drawn, var27 += 2. */
    lift += bars_lift;
    /* `if (var27 == -2) var27 += 7`. */
    if( lift == -2 )
        lift += 7;
    return lift;
}

bool
app_overlay_player_name_shown(
    int mask,
    bool is_local,
    bool friend_online,
    bool in_friends_chat)
{
    if( mask == 0 )
        return false;
    /* `client.field767 == player.field1472`: the local player, bit 8. */
    if( is_local )
        return (mask & RS_CS2_DRAW_NAMES_SELF) != 0;
    /* Bit 4, else bit 1 and a friend (method6721 && method1321), else bit 2
     * and a friends-chat member (method1363). */
    if( mask & RS_CS2_DRAW_NAMES_OTHERS )
        return true;
    if( (mask & RS_CS2_DRAW_NAMES_FRIENDS) && friend_online )
        return true;
    return (mask & RS_CS2_DRAW_NAMES_CLAN) && in_friends_chat;
}

int
app_overlay_player_name_lift(int* io_lift)
{
    int baseline;

    assert(io_lift);
    *io_lift += 4;
    baseline = *io_lift;
    *io_lift += 18;
    return baseline;
}

int
app_overlay_player_headicon_stack(
    int skull,
    int prayer_mask,
    int* io_lift,
    struct AppPlayerHeadicon out[32])
{
    int n = 0;

    assert(io_lift);
    assert(out);
    /* `var27 += 25; field679[skull].draw(x - 12, y - var27)`. */
    if( skull >= 0 )
    {
        *io_lift += 25;
        out[n].pk = true;
        out[n].frame = skull;
        out[n].lift = *io_lift;
        n++;
    }
    /*
     * Then the prayer icon, the same way (`field145[prayer]`). The rev-239
     * wire carries one index, here a one-bit mask; a classic lane's mask can
     * carry several, and each takes the next 25 up. The mask is walked to
     * 31, not to 8: the pack is 24 frames deep at rev 239 and 30 with the
     * Ancient Curses overheads (torirs_extras) appended (24..29).
     */
    for( int icon = 0; icon < 31; icon++ )
    {
        if( (prayer_mask & (0x1 << icon)) == 0 )
            continue;
        *io_lift += 25;
        out[n].pk = false;
        out[n].frame = icon;
        out[n].lift = *io_lift;
        n++;
    }
    return n;
}

/*
 * A player's overhead icons (deob Statics.method6709, the player branch):
 * projected at the actor's height + 15, as the health bar, each at
 * (x - 12, y - lift) by app_overlay_player_headicon_stack. The skull comes
 * from the PK pack (`headicons_pk`) and the prayer icons from the prayer
 * pack; an older cache's one `headicons` pack holds both, in the mask.
 */
int
app_overlay_build_player_headicons(
    struct App* app,
    struct AppOverhead* over,
    int skull,
    int headicons,
    int lift,
    int headicons_scene,
    int pk_scene)
{
    struct AppPlayerHeadicon icons[32];
    int screen_x, screen_y;
    int count;

    assert(over);
    count = app_overlay_player_headicon_stack(skull, headicons, &lift, icons);
    if( count == 0 )
        return lift;
    if( !app_overhead_project(app, over, app_overhead_height(app, over) + 15, &screen_x, &screen_y) )
        return lift;

    for( int i = 0; i < count; i++ )
    {
        int const scene = icons[i].pk ? pk_scene : headicons_scene;

        if( scene <= 0 )
            continue;
        {
            struct UITreeEntityOverlay spr = {
                .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                .x = screen_x - 12,
                .y = screen_y - icons[i].lift,
                .w = 0,
                .h = 0,
                .scene_id = scene,
                .atlas_index = icons[i].frame,
            };
            app_overlay_push(app, &spr);
        }
    }
    return lift;
}

/*
 * The HINT ARROW -- the server pointing at something.
 *
 * `HINT_ARROW` (server prot 50) has been parsed into `app->hint_arrow` for as
 * long as the packet existed and drawn nowhere, which `app.h` recorded as
 * "drawing is a flagged follow-on". This is that follow-on.
 *
 * It is also the only mechanism this revision has for two All Settings rows:
 *
 *   272  Clue scroll helper - Worldmap marker
 *   273  Clue scroll helper - World arrows
 *
 * Neither has a reader in the cache and neither has one in the NXT engine --
 * the only marker family the reference carries is
 * `GraphicsDefaults::GetSpriteHintMapMarkersID` / `...HintHeadIconsID` /
 * `...HintMapEdgeID`, which is this. So the payload is one coord the server
 * sends, and the two rows are the server's choice of whether to send it; the
 * client's job is to draw the arrow it is given.
 *
 * ## The three subject kinds
 *
 * The wire's `type` byte selects what `id`/`z` mean, and the reference's own
 * values are 1 = an NPC by slot, 2..6 = a COORD (id is x, z is z, the height
 * byte is how far above the tile the arrow floats and the type itself picks
 * which point of the tile), 10 = a PLAYER by pid. 255 clears, and
 * RS_HintArrow_Set (game/rs_hint_arrow.h) normalises that to 0 and 3..6 to 2.
 *
 * A subject that is out of view is not an error and not a clear: an npc can
 * walk behind the camera and come back. It simply does not project this frame,
 * which is the same distinction the scripted-overlay reaper had to learn.
 *
 * ## Where and when the deob draws it
 *
 * - COORD (`class71`, after the scene draw): `method4513(view, x, z,
 *   height * 2, 0)` -- the tile's ground height minus twice the wire height --
 *   then frame 0 at (sx - 12, sy - 28).
 * - NPC (`Statics` entity overhead pass): `method6186(view, npc,
 *   npc.method2908() + 15)`, the same anchor as its health bar and headicon
 *   (type height override, else the model's, plus the seq's vertical offset;
 *   projected over the npc's footprint), then frame 0 at (sx - 12, sy - 28).
 * - PLAYER: the same `method2908() + 15` anchor, but FRAME 1, its art's
 *   height above the lift the player's overhead stack left (`field1034[1]
 *   .field6911 + var27`: app_overlay_overhead_lift and the icons above it),
 *   and it does NOT blink.
 *
 * NPC and COORD arrows blink: drawn only while `getGameCycle() % 20 < 10`
 * (`logic_cycle` here, as the minimap hint does).
 */
void
app_overlay_build_hint_arrow(
    struct App* app,
    int player_lift)
{
    int const type = app->hint_arrow.type;
    int hint_scene;
    int screen_x, screen_y;
    int world_x, world_z, height;
    /* A homed rider's draw position is deck-local; the arrow anchors through
     * the same actor projection as their health bar. NULL = a root point. */
    struct WorldEntityFacet_ViewPlacement const* placement = NULL;
    int actor_level = -1;
    int footprint = 0;
    int frame = 0;
    int y_lift = 28;

    if( type <= 0 || !app->world )
        return;

    hint_scene = UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_HEADICONS_HINT);
    if( hint_scene <= 0 )
        return;

    if( type != RS_HINT_ARROW_PLAYER &&
        FrameClockSerial_LogicCycle(&app->frame_clock.serial) % 20 >= 10 )
        return;

    switch( type )
    {
    case RS_HINT_ARROW_COORD:
    {
        /*
         * A tile, in ABSOLUTE world coordinates, converted to the scene's own
         * frame through the same origin `SET_MAP_FLAG`'s absolute form uses.
         * RS_HintArrow_Set has already folded the edge forms (3..6) into
         * the fine offset pair, as `class268.method6676` does.
         */
        /* Placed through the root's scene frame. With its translate 0 that
         * is the LOGICAL base, as it always was: notes C.3 HINT_ARROW, "the
         * two draw sites must read the SHOWN base" -- wrong by D inside a
         * rebuild's window. Translate 1 makes it the drawn one. */
        struct RS_SceneFrame frame;

        App_SceneFrame(app, WORLDVIEW_ROOT, &frame);
        world_x = RS_HintArrow_CoordFineX(&app->hint_arrow, RS_SceneFrame_PlacedBaseX(&frame));
        world_z = RS_HintArrow_CoordFineZ(&app->hint_arrow, RS_SceneFrame_PlacedBaseZ(&frame));
        height = app->hint_arrow.height * 2;
        break;
    }
    case RS_HINT_ARROW_NPC:
    {
        struct WorldEntity_NPC* npc = World_NpcGetByServerSlot(app->world, app->hint_arrow.target);
        struct ToriRS_Npctype* npctype;

        if( !npc || npc->multinpc_hidden || npc->element_id < 0 )
            return;
        npctype = CacheProvider_NpctypeGet(app->provider, npc->npc_id);
        world_x = (int)npc->draw_position.x;
        world_z = (int)npc->draw_position.z;
        placement = &npc->view_placement;
        footprint = npctype ? npctype->footprint_size : 0;
        height = app_entity_overlay_height(app, npc->element_id, npctype ? npctype->height : -1) +
                 app_actor_seq_vertical_offset(app, &npc->animation) + 15;
        break;
    }
    case RS_HINT_ARROW_PLAYER:
    {
        struct WorldEntity_Player* player =
            World_PlayerGetByServerPid(app->world, app->hint_arrow.target);
        int frame_count = 0;
        struct ToriDraw_Sprite** frames = ToriDraw_SceneSpriteGet(app->scene, hint_scene, &frame_count);

        /* Nor on a hidden player: the reference draws it inside the player's
         * overheads, after their hidden flag's return (deob Statics
         * ~24566, app_overlay_build_player). */
        if( !player || player->element_id < 0 || player->hidden )
            return;
        /* Placed by frame 1's art: not resident yet, it draws nothing. */
        if( !frames || frame_count < 2 || !frames[1] )
            return;
        world_x = (int)player->draw_position.x;
        world_z = (int)player->draw_position.z;
        placement = &player->view_placement;
        actor_level = player->grid_position.level;
        height = app_entity_overlay_height(app, player->element_id, -1) +
                 app_actor_seq_vertical_offset(app, &player->animation) + 15;
        /* `field1034[1].field6911 + var27`: frame 1's art height above the
         * lift the player's overhead stack left. */
        frame = 1;
        y_lift = app_overlay_player_hint_lift(frames[1]->trim_height, player_lift);
        break;
    }
    default:
        /* An unknown subject kind, which is a server sending something this
         * revision does not define. Silent: it is not this frame's business to
         * decide, and a log line per frame would be the whole log. */
        return;
    }

    if( !app_world_project_actor_footprint(
            app, placement, actor_level, world_x, world_z, footprint, height, &screen_x, &screen_y) )
        return;

    {
        /*
         * `headicons_hint` (sprite archive 441) declares six 25x25 frames and
         * only two have pixels: frame 0 (npc / coord) and frame 1 (player).
         * There is no screen-edge form; a subject that does not project is
         * the minimap's job (`App_MinimapBuildDots`).
         *
         * Re-derive with:
         *   3rd/rscache/tools/spritebake/spritebake --rev osrs239 cache.osrs239 \
         *       --list --probe headicons_hint
         */
        struct UITreeEntityOverlay spr = {
            .kind = UITREE_ENTITY_OVERLAY_SPRITE,
            .x = screen_x - 12,
            .y = screen_y - y_lift,
            .w = 0,
            .h = 0,
            .scene_id = hint_scene,
            .atlas_index = frame,
        };
        app_overlay_push(app, &spr);
    }
}

/*
 * Overhead icons for an NPC (deob Statics ~24626, drawActor2d's npc branch).
 *
 * The npc's slots are the server's headicon customisation when it set one
 * (class86.method2901 / method2902: the override's arrays, else the type's),
 * and EVERY slot whose group and frame are both set is drawn, each at its own
 * slot's place (app_overlay_npc_headicon_place). The type carries every slot
 * its opcode 102 states. A group is a sprite-archive id: 440
 * (`headicons_prayer`) is the client's own static pack, passed in; any other
 * is bound by its id and loads through the assets table, so a server naming a
 * group of its own draws it once it lands.
 */
int
app_overlay_npc_headicons(
    struct App* app,
    struct ToriRS_Npctype const* npctype,
    struct WorldEntity_NPC const* npc,
    int prayer_scene,
    int prayer_group,
    struct AppNpcHeadicon out[WORLD_NPC_HEADICON_SLOTS])
{
    int group[WORLD_NPC_HEADICON_SLOTS];
    int index[WORLD_NPC_HEADICON_SLOTS];
    int n = 0;

    assert(app);
    assert(npc);
    assert(out);
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        group[i] = npc->headicon_custom ? npc->headicon_group[i] : -1;
        index[i] = npc->headicon_custom ? npc->headicon_index[i] : -1;
    }
    if( !npc->headicon_custom && npctype )
    {
        _Static_assert(TORIRS_NPCTYPE_HEADICON_SLOTS == WORLD_NPC_HEADICON_SLOTS, "one slot count");
        for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
        {
            /* An older cache's opcode 102 names only the frame, of the one
             * headicons pack: the prayer pack here. */
            group[i] = npctype->head_icon_group[i] >= 0 ? npctype->head_icon_group[i] : prayer_group;
            index[i] = npctype->head_icon_index[i];
        }
    }
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        int scene_id;
        int frames = 0;

        if( group[i] < 0 || index[i] < 0 )
            continue;
        scene_id = group[i] == prayer_group ? prayer_scene : UITreeSceneBridge_BindSprite(&app->bridge, group[i]);
        if( scene_id <= 0 )
            continue;
        /* Resident and without that frame: nothing (the reference's bound
         * test). A reservation not filled yet draws as nothing anyway. */
        if( ToriDraw_SceneSpriteGet(app->scene, scene_id, &frames) && index[i] >= frames )
            continue;
        out[n].scene_id = scene_id;
        out[n].frame = index[i];
        out[n].slot = i;
        n++;
    }
    return n;
}

void
app_overlay_build_npc_headicon(
    struct App* app,
    struct AppOverhead* over,
    struct ToriRS_Npctype const* npctype,
    struct WorldEntity_NPC const* npc,
    int prayer_scene,
    int prayer_group)
{
    struct AppNpcHeadicon icons[WORLD_NPC_HEADICON_SLOTS];
    int screen_x, screen_y;
    int count;

    assert(over);
    assert(npc);
    count = app_overlay_npc_headicons(app, npctype, npc, prayer_scene, prayer_group, icons);
    if( count == 0 )
        return;
    if( !app_overhead_project(app, over, app_overhead_height(app, over) + 15, &screen_x, &screen_y) )
        return;

    for( int i = 0; i < count; i++ )
    {
        int frame_count = 0;
        struct ToriDraw_Sprite** frames = ToriDraw_SceneSpriteGet(app->scene, icons[i].scene_id, &frame_count);
        struct ToriDraw_Sprite const* art;
        int x;
        int y;

        /* Placed by the frame's art: a group whose pixels have not come
         * draws nothing yet, wherever it would go. */
        if( !frames || icons[i].frame >= frame_count || !frames[icons[i].frame] )
            continue;
        art = frames[icons[i].frame];
        assert(art->trim_width > 0);
        assert(art->trim_height > 0);
        app_overlay_npc_headicon_place(
            screen_x, screen_y, app->world_views.emit_desc.y, icons[i].slot, art->trim_width,
            art->trim_height, &x, &y);
        {
            struct UITreeEntityOverlay spr = {
                .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                /* The sprite is drawn on its canvas, at the offset of its art:
                 * the reference's draw(x, y) adds the art's offset itself. */
                .x = x,
                .y = y,
                .w = 0,
                .h = 0,
                .scene_id = icons[i].scene_id,
                .atlas_index = icons[i].frame,
            };
            app_overlay_push(app, &spr);
        }
    }
}

void
app_overlay_npc_headicon_place(
    int screen_x,
    int screen_y,
    int viewport_y,
    int slot,
    int art_width,
    int art_height,
    int* out_x,
    int* out_y)
{
    int const sy = screen_y - viewport_y;

    assert(slot >= 0);
    assert(slot < WORLD_NPC_HEADICON_SLOTS);
    assert(art_width >= 0);
    assert(art_height >= 0);
    assert(out_x);
    assert(out_y);
    *out_x = screen_x - (art_width >> 1);
    *out_y = sy + ((viewport_y - art_height - 2) * (slot + 1) - art_height) - 4;
}

/**
 * Push one projected world segment as a LINE overlay (box + diagonal).
 *
 * `line_width` is a THICKNESS in pixels and was a constant 2 here until a
 * caller had a thickness of its own to state: the cache's highlight groups
 * carry one, and a hard-coded width drew the hovered tile's 0 and the current
 * tile's 2 as the same two-pixel rim. The client's own marks keep asking for
 * APP_OVERLAY_SEGMENT_WIDTH, which is that constant given a name.
 */
void
app_overlay_push_segment(
    struct App* app,
    int screen_x0,
    int screen_y0,
    int screen_x1,
    int screen_y1,
    uint32_t color,
    int line_width)
{
    assert(app);
    /* A zero or negative thickness is the caller asking for no line, and the
     * emit floor (`line_width > 0 ? line_width : 1`) would turn it back into
     * one pixel. The polygon walk declines the whole outline rather than
     * reaching here with one, so this is the second, cheaper half of the same
     * rule and not a case to handle. */
    assert(line_width > 0);

    struct UITreeEntityOverlay seg = {
        .kind = UITREE_ENTITY_OVERLAY_LINE,
        .x = screen_x0 < screen_x1 ? screen_x0 : screen_x1,
        .y = screen_y0 < screen_y1 ? screen_y0 : screen_y1,
        .w = screen_x0 < screen_x1 ? screen_x1 - screen_x0 : screen_x0 - screen_x1,
        .h = screen_y0 < screen_y1 ? screen_y1 - screen_y0 : screen_y0 - screen_y1,
        .color = color,
        .line_width = (uint8_t)(line_width > 255 ? 255 : line_width),
        /* Direction 0 = TL->BR. The segment runs that diagonal when x and y
         * grow together; otherwise it is the other one. */
        .line_direction = ((screen_x0 < screen_x1) != (screen_y0 < screen_y1)) ? 1 : 0,
    };
    app_overlay_push(app, &seg);
}

/**
 * Emit a convex polygon as a closed outline.
 *
 * The overlay's own primitives are boxes and box-diagonals, so a polygon is
 * expanded here into one LINE per edge rather than reaching the draw layer as a
 * single command. That keeps the emit walk's one-item-one-command stepping
 * intact — a real multi-segment render command would need a sub-step counter
 * threaded through every backend, which is worth doing only when a highlight
 * needs to be FILLED rather than outlined.
 *
 * Degenerate hulls are drawn as what they are: two points are a single
 * segment (a footprint seen edge-on), and one point draws nothing rather than a
 * zero-length line the rasteriser would have to special-case.
 */
/**
 * Emit a convex polygon as a FILL: a begin / point... / end run.
 *
 * The run is three kinds of overlay item rather than one item holding an array
 * so that each still maps to exactly one render command — the emit walk is one
 * command per step, and bracketing is what lets a variable-length primitive
 * through it without a sub-step counter in the walk and in all four backends.
 *
 * @param trans 0 opaque .. 255 invisible. A highlight is a wash over the model
 *        it marks, so an opaque fill would hide the thing being highlighted.
 */
void
app_overlay_push_polygon_filled(
    struct App* app,
    const int* points_x,
    const int* points_y,
    int point_count,
    uint32_t color,
    int trans)
{
    struct UITreeEntityOverlay item;

    assert(app);
    assert(points_x);
    assert(points_y);

    /* Under three points there is no area to fill. The caller still draws the
     * outline, so a hull seen edge-on degrades to a line rather than vanishing. */
    if( point_count < 3 )
        return;

    memset(&item, 0, sizeof(item));
    item.kind = UITREE_ENTITY_OVERLAY_POLY_BEGIN;
    item.color = color;
    item.trans = trans;
    app_overlay_push(app, &item);

    for( int i = 0; i < point_count; i++ )
    {
        memset(&item, 0, sizeof(item));
        item.kind = UITREE_ENTITY_OVERLAY_POLY_POINT;
        item.x = points_x[i];
        item.y = points_y[i];
        app_overlay_push(app, &item);
    }

    memset(&item, 0, sizeof(item));
    item.kind = UITREE_ENTITY_OVERLAY_POLY_END;
    app_overlay_push(app, &item);
}

/**
 * @param line_width the border's thickness in pixels. 0 draws NOTHING: a
 *        caller that has a thickness to state -- the cache's highlight groups
 *        do, and 0 is one of the three values this cache sends -- means "no
 *        border", and the reference's own predicate reads exactly that way
 *        (`HasTileOutline = (flags & 2) && outline_width != 0`).
 */
void
app_overlay_push_polygon(
    struct App* app,
    const int* points_x,
    const int* points_y,
    int point_count,
    uint32_t color,
    int line_width)
{
    assert(app);
    assert(points_x);
    assert(points_y);
    assert(point_count >= 0);

    if( line_width <= 0 )
        return;
    if( point_count < 2 )
        return;

    if( point_count == 2 )
    {
        app_overlay_push_segment(
            app, points_x[0], points_y[0], points_x[1], points_y[1], color, line_width);
        return;
    }

    for( int i = 0; i < point_count; i++ )
    {
        int const next = (i + 1) % point_count;
        app_overlay_push_segment(
            app, points_x[i], points_y[i], points_x[next], points_y[next], color, line_width);
    }
}

/**
 * Outline the MODEL of a scene element: a silhouette that wraps the thing in
 * three dimensions, not a quad on the ground under it.
 *
 * Renderer-independent by construction, which is the constraint that shapes it.
 * The projection is the app's own integer camera transform and the output is
 * the LINE primitives the overlay pass already carries, so soft3d, gl3 and
 * gl3zb all draw this without knowing it exists. Anything that reached into a
 * renderer — a stencil pass, an edge filter over the depth buffer, a shader —
 * would have to be written three times and would not exist at all in the
 * software rasteriser.
 *
 * The shape projected is the model's bounds CYLINDER as an eight-corner box:
 * `radius` either way in x and z, `min_y`..`max_y` vertically. The cylinder is
 * what the renderer itself culls and sorts against, so an outline drawn from it
 * agrees with what is on screen; and because a cylinder has no orientation in
 * xz, this needs no yaw and is correct for a loc at any angle and for an npc
 * mid-turn.
 *
 * Hulling eight corners rather than the mesh's vertices is a deliberate stop:
 * it is one outline that always wraps the model, at fixed cost per entity per
 * frame. Hugging the mesh exactly means projecting every vertex, which is the
 * same code with a bigger input — see ToriDraw_ConvexHullScratch, which exists
 * for that and has no point cap.
 *
 * @param fill_trans 0 opaque .. 255 invisible, or -1 for no fill at all. The
 *        hover and editor marks pass APP_OUTLINE_FILL_TRANS; a plugin picks
 *        its own, because a highlight over a crowd of npcs wants to be lighter
 *        than one over a single latched selection -- or absent entirely.
 * @return 1 when an outline was emitted.
 */
int
app_overlay_outline_element_model_trans(
    struct App* app,
    int element_id,
    uint32_t color,
    int fill_trans)
{
    struct ToriDraw_SceneElement* element;
    struct ToriDraw_BoundsCylinder* bounds;
    int px[8];
    int py[8];
    int hull_x[8];
    int hull_y[8];
    int count = 0;
    int hull_size;
    struct ToriDraw_Position place;
    int ox;
    int oy;
    int oz;
    int radius;

    assert(app);

    if( !app->scene || element_id < 0 )
        return 0;
    if( !ToriDraw_SceneElementIsLive(app->scene, element_id) )
        return 0;

    element = ToriDraw_SceneElementGet(app->scene, element_id);
    if( !element )
        return 0;

    app_element_pose_for_frame(app, element_id);
    bounds = ToriDraw_ModelGetBoundsCylinder(element->model);
    /* No bounds is not a failure: a handle that is not a full model (a sprite
     * billboard, an empty slot) has none, and there is nothing to outline. */
    if( !bounds )
        return 0;

    place = ToriDraw_SceneElementPlace(app->scene, element);
    ox = place.x;
    oy = place.y;
    oz = place.z;
    radius = bounds->radius;
    if( radius <= 0 )
        return 0;

    for( int corner = 0; corner < 8; corner++ )
    {
        /* Bit 0 = east, bit 1 = south, bit 2 = the model's top edge. `min_y` is
         * the TOP in scene space, where y grows downward. */
        int const wx = ox + ((corner & 1) ? radius : -radius);
        int const wz = oz + ((corner & 2) ? radius : -radius);
        int const wy = oy + ((corner & 4) ? bounds->min_y : bounds->max_y);
        int screen_x;
        int screen_y;

        if( !app_world_project_at(app, wx, wz, wy, &screen_x, &screen_y) )
            continue;
        px[count] = screen_x;
        py[count] = screen_y;
        count++;
    }

    if( count < 2 )
        return 0;

    hull_size = ToriDraw_ConvexHull(px, py, count, hull_x, hull_y);
    /* Fill first, outline over it: the wash says "this one" at a glance and the
     * outline gives it a definite edge, which a translucent fill alone does not
     * have against busy ground. */
    if( fill_trans >= 0 )
        app_overlay_push_polygon_filled(app, hull_x, hull_y, hull_size, color, fill_trans);
    app_overlay_push_polygon(app, hull_x, hull_y, hull_size, color, APP_OVERLAY_SEGMENT_WIDTH);
    return 1;
}

/**
 * Outline the MESH of a scene element: the model's own posed vertices, rather
 * than the box that contains them.
 *
 * The bounds outline above is the cylinder — `radius` in every horizontal
 * direction — so an npc is wrapped at the radius of whatever sticks out
 * furthest: a halberd, a cape, a wing. That reads on screen as a square around
 * every npc regardless of its shape, which is exactly what this is for. Here
 * the geometry that is actually drawn is what gets hulled, so a thin thing
 * outlines thin and a turning thing narrows as it turns.
 *
 * The vertices read are the LIVE ones (`vertices_*`, never
 * `original_vertices_*`), put in this frame's pose first: the animation frame, the post-transform placement
 * and any merged spot graphic are already applied to them, which is what keeps
 * the outline on the pose being rendered instead of the bind pose.
 *
 * Placement is re-derived here the way the projector derives it — roll, then
 * pitch, then yaw about the model's own origin, then the element's world
 * position — because a model's vertices are stored in its own frame and only
 * the projector has ever combined them with the element's angles.
 *
 * Cost is one projection per vertex per frame against the bounds outline's
 * eight, which is why the shape is the caller's choice and not the only mode.
 *
 * @param fill_trans 0 opaque .. 255 invisible, or -1 for no fill at all.
 * @return 1 when an outline was emitted.
 */
int
app_overlay_outline_element_mesh_trans(
    struct App* app,
    int element_id,
    uint32_t color,
    int fill_trans)
{
    enum
    {
        DIRECTIONS = APP_OUTLINE_HULL_MESH_DIRECTIONS,
        CANDIDATES = DIRECTIONS * 2
    };
    struct ToriDraw_SceneElement* element;
    vertexint_t const* vertices_x;
    vertexint_t const* vertices_y;
    vertexint_t const* vertices_z;
    int vertex_count;
    int sin_dir[DIRECTIONS];
    int cos_dir[DIRECTIONS];
    long long extreme[CANDIDATES];
    int extreme_x[CANDIDATES];
    int extreme_y[CANDIDATES];
    int extreme_seen[CANDIDATES];
    int px[CANDIDATES];
    int py[CANDIDATES];
    int hull_x[CANDIDATES];
    int hull_y[CANDIDATES];
    int count = 0;
    int hull_size;
    struct ToriDraw_Position place;
    int ox;
    int oy;
    int oz;
    int yaw;
    int pitch;
    int roll;
    int sin_yaw;
    int cos_yaw;
    int sin_pitch;
    int cos_pitch;
    int sin_roll;
    int cos_roll;

    assert(app);

    if( !app->scene || element_id < 0 )
        return 0;
    if( !ToriDraw_SceneElementIsLive(app->scene, element_id) )
        return 0;

    element = ToriDraw_SceneElementGet(app->scene, element_id);
    if( !element )
        return 0;

    app_element_pose_for_frame(app, element_id);
    vertex_count = ToriDraw_ModelGetVertexCount(element->model);
    vertices_x = ToriDraw_ModelGetVerticesX(element->model);
    vertices_y = ToriDraw_ModelGetVerticesY(element->model);
    vertices_z = ToriDraw_ModelGetVerticesZ(element->model);
    /* No mesh is not a failure, for the same reason no bounds cylinder is not:
     * a handle that is not a full model (a sprite billboard, an empty slot)
     * has no vertices and there is nothing to outline. */
    if( vertex_count <= 0 || !vertices_x || !vertices_y || !vertices_z )
        return 0;

    for( int d = 0; d < DIRECTIONS; d++ )
    {
        /* Half a turn of directions, not a whole one: the minimum along a
         * direction IS the maximum along its opposite, so the other half would
         * ask every vertex the same question a second time. */
        int const angle = d * (2048 / (DIRECTIONS * 2));
        sin_dir[d] = ToriDraw_Sin(angle);
        cos_dir[d] = ToriDraw_Cos(angle);
        extreme_seen[d * 2] = 0;
        extreme_seen[d * 2 + 1] = 0;
    }

    place = ToriDraw_SceneElementPlace(app->scene, element);
    ox = place.x;
    oy = place.y;
    oz = place.z;
    yaw = place.yaw;
    pitch = place.pitch;
    roll = place.roll;
    sin_yaw = ToriDraw_Sin(yaw);
    cos_yaw = ToriDraw_Cos(yaw);
    sin_pitch = ToriDraw_Sin(pitch);
    cos_pitch = ToriDraw_Cos(pitch);
    sin_roll = ToriDraw_Sin(roll);
    cos_roll = ToriDraw_Cos(roll);

    for( int v = 0; v < vertex_count; v++ )
    {
        /* 64-bit intermediates. A vertex coordinate is a signed 16-bit
         * quantity and the trig tables are 16.16, so one product alone reaches
         * 2^31 and the sum of two passes it -- the same shape the projection
         * kernels carry, but they are fed a model that has already been culled
         * against the scene's capacity while this runs on whatever the
         * element holds. The >>16 result is identical wherever int would not
         * have overflowed. */
        long long vx = vertices_x[v];
        long long vy = vertices_y[v];
        long long vz = vertices_z[v];
        int screen_x;
        int screen_y;
        long long tmp;

        /* graphics/projection.u.c project_orthographic order: roll (Z), pitch
         * (X), yaw (Y). Any other order puts the outline somewhere the model
         * is not the moment two of the three are non-zero. */
        if( roll != 0 )
        {
            tmp = (vy * sin_roll + vx * cos_roll) >> 16;
            vy = (vy * cos_roll - vx * sin_roll) >> 16;
            vx = tmp;
        }
        if( pitch != 0 )
        {
            tmp = (vy * cos_pitch - vz * sin_pitch) >> 16;
            vz = (vy * sin_pitch + vz * cos_pitch) >> 16;
            vy = tmp;
        }
        if( yaw != 0 )
        {
            tmp = (vz * sin_yaw + vx * cos_yaw) >> 16;
            vz = (vz * cos_yaw - vx * sin_yaw) >> 16;
            vx = tmp;
        }

        /* A vertex behind the near plane is dropped rather than clamped: the
         * hull of what IS on screen is a smaller mark, while a clamped one is
         * a wrong mark. */
        if( !app_world_project_at(
                app, ox + (int)vx, oz + (int)vz, oy + (int)vy, &screen_x, &screen_y) )
            continue;

        for( int d = 0; d < DIRECTIONS; d++ )
        {
            /* 64-bit: screen coordinates run to six figures once a model is
             * close to the camera, and a 16.16 direction multiplies that past
             * 2^32. A wrapped dot product picks the wrong vertex and the
             * outline folds through itself. */
            long long const dot =
                (long long)screen_x * cos_dir[d] + (long long)screen_y * sin_dir[d];
            int const hi = d * 2;
            int const lo = d * 2 + 1;

            if( !extreme_seen[hi] || dot > extreme[hi] )
            {
                extreme_seen[hi] = 1;
                extreme[hi] = dot;
                extreme_x[hi] = screen_x;
                extreme_y[hi] = screen_y;
            }
            if( !extreme_seen[lo] || dot < extreme[lo] )
            {
                extreme_seen[lo] = 1;
                extreme[lo] = dot;
                extreme_x[lo] = screen_x;
                extreme_y[lo] = screen_y;
            }
        }
    }

    /* Distinct points only. One vertex is the extreme in many directions at
     * once — on a small model, in nearly all of them — and repeated points
     * make the scan's collinear tie-break decide a turn between two copies of
     * the same coordinate. */
    for( int i = 0; i < CANDIDATES; i++ )
    {
        int duplicate = 0;

        if( !extreme_seen[i] )
            continue;
        for( int j = 0; j < count; j++ )
        {
            if( px[j] == extreme_x[i] && py[j] == extreme_y[i] )
            {
                duplicate = 1;
                break;
            }
        }
        if( duplicate )
            continue;
        px[count] = extreme_x[i];
        py[count] = extreme_y[i];
        count++;
    }

    if( count < 2 )
        return 0;

    hull_size = ToriDraw_ConvexHull(px, py, count, hull_x, hull_y);
    if( fill_trans >= 0 )
        app_overlay_push_polygon_filled(app, hull_x, hull_y, hull_size, color, fill_trans);
    app_overlay_push_polygon(app, hull_x, hull_y, hull_size, color, APP_OVERLAY_SEGMENT_WIDTH);
    return 1;
}

/* The mark the hover footprint and the editor selection both draw: the
 * silhouette with the standard wash under it. */
int
app_overlay_outline_element_model(
    struct App* app,
    int element_id,
    uint32_t color)
{
    return app_overlay_outline_element_model_trans(app, element_id, color, APP_OUTLINE_FILL_TRANS);
}

void
app_overlay_outline_scenery(
    struct App* app,
    struct WorldEntity_Scenery const* scenery)
{
    int base_x = scenery->grid_position.x;
    int base_z = scenery->grid_position.z;
    int size_x = scenery->draw_size_x > 0 ? scenery->draw_size_x : 1;
    int size_z = scenery->draw_size_z > 0 ? scenery->draw_size_z : 1;
    int plane_y;

    /* One flat plane at the SW corner's ground height, the height the loc was
     * placed against — not per-corner terrain samples. Sampling each corner's
     * own column bends the outline over every slope and, on the raised ground
     * an overhung footprint reaches into, floats it clear of the loc it is
     * meant to describe. */
    plane_y = app_world_height(app, base_x * 128, base_z * 128, scenery->grid_position.level);

    /*
     * The SILHOUETTE of the footprint, not a box per tile.
     *
     * Outlining each tile separately draws every internal edge — a 3x3 loc came
     * out as nine overlapping quads, which reads as a grid laid over the loc
     * rather than as the loc being highlighted. Hulling the projected corners
     * collapses that to the one closed outline the eye is looking for, and it
     * costs less to draw: four segments instead of thirty-six.
     *
     * The corners are projected first and hulled in SCREEN space, not hulled on
     * the ground and then projected. A footprint is convex on the ground, but
     * "convex after projection" is what makes the outline enclose the pixels,
     * and the two only agree for an axis-aligned camera.
     */
    {
        /* Corner order SW, SE, NE, NW; fine coords are tile * 128. */
        static const int corner[4][2] = {
            { 0, 0 },
            { 1, 0 },
            { 1, 1 },
            { 0, 1 }
        };
        int px[TORIDRAW_CONVEX_HULL_MAX_POINTS];
        int py[TORIDRAW_CONVEX_HULL_MAX_POINTS];
        int hull_x[TORIDRAW_CONVEX_HULL_MAX_POINTS];
        int hull_y[TORIDRAW_CONVEX_HULL_MAX_POINTS];
        int count = 0;
        int hull_size;

        for( int tz = base_z; tz < base_z + size_z; tz++ )
        {
            for( int tx = base_x; tx < base_x + size_x; tx++ )
            {
                for( int c = 0; c < 4; c++ )
                {
                    int screen_x;
                    int screen_y;

                    if( count >= TORIDRAW_CONVEX_HULL_MAX_POINTS )
                        break;
                    /* A corner behind the camera projects to nothing usable, so
                     * it is dropped rather than clamped: the hull of what IS in
                     * front is still the right outline for the visible part,
                     * where a clamped point would drag an edge across the
                     * screen. */
                    if( !app_world_project_at(
                            app,
                            (tx + corner[c][0]) * 128,
                            (tz + corner[c][1]) * 128,
                            plane_y,
                            &screen_x,
                            &screen_y) )
                        continue;
                    px[count] = screen_x;
                    py[count] = screen_y;
                    count++;
                }
            }
        }

        if( count == 0 )
            return;

        hull_size = ToriDraw_ConvexHull(px, py, count, hull_x, hull_y);
        /* Why an outline looks wrong, in one line: too few corners means the
         * projection dropped some (behind the camera), and hull < corners is
         * the interior points being discarded, which is the point. */
        if( ToriTelemetry_DebugEnv("TORIRS_HULL_DEBUG") )
            TORIRS_LOG(
                "hull: loc %d footprint %dx%d corners=%d hull=%d\n",
                scenery->loc_id,
                size_x,
                size_z,
                count,
                hull_size);
        app_overlay_push_polygon(
            app, hull_x, hull_y, hull_size, APP_OUTLINE_COLOR_FOOTPRINT, APP_OVERLAY_SEGMENT_WIDTH);
    }
}



/* ------------------------------------------------------------------------
 * THE WATCHER'S AIDS (docs/minigames/raid_loop/CAMERA_TRIAGE_seam2.md,
 * watch_debug_aids). While a script's view is attached (struct
 * App_ViewSplit), the presented frame is the watcher's picture through the
 * PlayerClient view, and three things say what the runner is doing in it:
 *
 *   - the BADGE, "Runner has control" or a warning-coloured "You can
 *     interact" (the Interact switch, App_ViewSplit.interact), top-centre of
 *     the world viewport on the CANVAS list, so it sits over every interface
 *     at every window size and on every lane (the canvas list is the plugin
 *     overlay surface; the client never wrote to it before this);
 *   - the GHOST CURSOR at the runner's pointer (App_ViewSplit.runner_x/y,
 *     screen space, which the two views share), a red click cross on it while
 *     a runner button is held or just after a runner press, and a label with
 *     what the runner's own pick holds (views[APP_VIEW_RUNNER].world_pickset),
 *     also on the canvas;
 *   - the PRESS OUTLINE: when the runner presses a menu row on the world, the
 *     npc, loc, obj or player that row names -- or the tile, for Walk here --
 *     is outlined in the WATCHER's projection for APP_WATCH_PRESS_MARK_MS on
 *     the world list, beside the hover outline. The runner's pixel means
 *     nothing in the watcher's picture; the thing it pressed does.
 *
 * Nothing here runs with one view: every entry point's first test is
 * `world_views.split.attached`, which is 0 headless and in a client with no script
 * attached. Nothing here runs for the runner's own frames either: the marks
 * are drawn only while world_views.frame is the PlayerClient view, so a script's
 * photograph (app_capture_runner_render, which walks the emit through the
 * runner's view) carries none of them.
 *
 * State lives in this unit, not on struct App: it is presentation-only, it
 * is reset at every attach, and nothing outside this file reads it.
 * ------------------------------------------------------------------------ */

#define APP_WATCH_PRESS_MARK_MS 1500
#define APP_WATCH_CLICK_CROSS_MS 400
#define APP_WATCH_MENU_ROWS_MAX 48
#define APP_WATCH_LABEL_LEN 96

#define APP_WATCH_COLOR_PRESS 0xFF00FFFFu   /* cyan: the hover outline is yellow */
#define APP_WATCH_COLOR_GHOST 0xFF00FFFFu
#define APP_WATCH_COLOR_GHOST_SHADOW 0xFF000000u
#define APP_WATCH_COLOR_CLICK_CROSS 0xFFFF2020u
#define APP_WATCH_COLOR_BADGE_TEXT_OFF 0xFFFFFFFFu
#define APP_WATCH_COLOR_BADGE_FILL_OFF 0xFF202428u
#define APP_WATCH_COLOR_BADGE_TEXT_ON 0xFF000000u
#define APP_WATCH_COLOR_BADGE_FILL_ON 0xFFFF981Fu /* the game's own orange text colour */
#define APP_WATCH_COLOR_BADGE_EDGE_ON 0xFFFFFF00u

/** One row of the runner's menu while it was open: the band of screen y a
 *  press on it lands in, and what the row names. */
struct App_WatchMenuRow
{
    int y_top;
    int y_bottom;
    struct UIMinimenuPick pick;
    char text[APP_WATCH_LABEL_LEN];
};

struct App_WatchState
{
    uint64_t attaches_seen;
    /* The runner menu as last seen open. */
    int menu_x;
    int menu_width;
    int menu_row_count;
    struct App_WatchMenuRow menu_rows[APP_WATCH_MENU_ROWS_MAX];
    /* The click cross as last seen (a new one is a press). */
    int cross_x;
    int cross_y;
    int cross_mode;
    int cross_cycle;
    /* The runner's buttons as last seen (a rise is a press). */
    int runner_buttons;
    uint64_t click_cross_until_ms;
    int click_cross_x;
    int click_cross_y;
    /* The press mark. */
    int press_active;
    uint64_t press_until_ms;
    struct UIMinimenuPick press_pick;
    char press_text[APP_WATCH_LABEL_LEN];
    uint64_t presses;
    int press_items_last; /* world items the outline pushed, last build */
    /* The ghost label, recomputed only when the runner's first pick moves. */
    int label_element_id;
    int label_type;
    int label_count;
    char ghost_label[APP_WATCH_LABEL_LEN];
    /* The canvas list's length before the watch items (the photograph cut),
     *  and how many walks through the runner's view were cut (the proof). */
    int canvas_base;
    uint64_t canvas_cuts;
    /* The badge as last placed, for the trace. */
    int badge_x;
    int badge_y;
    int badge_w;
    /* TORIRS_WATCH_TRACE (proofs): resolved once per process. */
    int trace_resolved;
    FILE* trace;
};

static struct App_WatchState g_watch_state;

static int
app_watch_presented(struct App* app)
{
    return app->world_views.frame == &app->world_views.views[APP_VIEW_PLAYER_CLIENT];
}

/* Strip <col=..> tags and @yel@ colour codes, so a menu row reads as words
 * in a label. */
static void
app_watch_plain_text(
    char* out,
    int out_size,
    char const* text)
{
    int n = 0;
    int in_tag = 0;

    assert(out);
    assert(out_size > 0);
    assert(text);
    for( int i = 0; text[i] && n < out_size - 1; i++ )
    {
        if( !in_tag && text[i] == '@' && text[i + 1] && text[i + 2] && text[i + 3] && text[i + 4] == '@' )
        {
            i += 4;
            continue;
        }
        if( text[i] == '<' )
        {
            in_tag = 1;
            continue;
        }
        if( in_tag )
        {
            if( text[i] == '>' )
                in_tag = 0;
            continue;
        }
        out[n++] = text[i];
    }
    out[n] = '\0';
}

/* Per-attach reset: a new run starts with no remembered menu, cross or mark. */
static void
app_watch_sync_attach(struct App* app)
{
    struct App_WatchState* state = &g_watch_state;

    if( state->attaches_seen == app->world_views.split.attaches )
        return;
    state->attaches_seen = app->world_views.split.attaches;
    state->menu_row_count = 0;
    state->cross_x = app->cross.x;
    state->cross_y = app->cross.y;
    state->cross_mode = (int)app->cross.mode;
    state->cross_cycle = app->cross.cycle;
    state->runner_buttons = app->world_views.split.runner_buttons_held;
    state->click_cross_until_ms = 0;
    state->press_active = 0;
    state->press_items_last = 0;
    state->label_element_id = -2;
    state->ghost_label[0] = '\0';
}

/* While the runner's menu is open, remember its rows' bands: the driver's
 * row press lands in the same input step that closes the menu, so by the
 * time a frame is drawn the menu is gone and only this record says which
 * row the runner's pointer pressed. */
static void
app_watch_note_runner_menu(struct App* app)
{
    struct App_WatchState* state = &g_watch_state;
    struct UIMinimenu const* menu = App_RunnerView(app)->minimenu;
    int rows;

    assert(menu);
    if( !menu->visible )
        return;
    rows = menu->option_count < APP_WATCH_MENU_ROWS_MAX ? menu->option_count : APP_WATCH_MENU_ROWS_MAX;
    state->menu_x = menu->x;
    state->menu_width = menu->width;
    for( int i = 0; i < rows; i++ )
    {
        int const option_y = UIMinimenu_OptionY(menu, i);
        struct App_WatchMenuRow* row = &state->menu_rows[i];
        row->y_top = option_y - menu->layout.hover_above;
        row->y_bottom = option_y + menu->layout.hover_below;
        row->pick = menu->options[i].pick;
        app_watch_plain_text(row->text, (int)sizeof(row->text), menu->options[i].text);
    }
    state->menu_row_count = rows;
}

static int
app_watch_pick_is_world(enum UIMinimenuPickKind kind)
{
    return kind == UI_MINIMENU_PICK_NPC || kind == UI_MINIMENU_PICK_SCENERY ||
           kind == UI_MINIMENU_PICK_OBJ || kind == UI_MINIMENU_PICK_PLAYER ||
           kind == UI_MINIMENU_PICK_TERRAIN;
}

/* A press the runner made: a click cross that was not there last frame (the
 * game shows one for every op row and every walk that resolves) while the
 * runner moved last, or a rise of a runner button seen between frames. The
 * row under the runner's pointer in the remembered menu is what it pressed. */
static void
app_watch_note_press(struct App* app)
{
    struct App_WatchState* state = &g_watch_state;
    struct App_ViewSplit const* split = &app->world_views.split;
    uint64_t const now = FrameClockSerial_LastFrameMs(&app->frame_clock.serial);
    int new_cross;
    int button_rise;

    new_cross = app->cross.mode != UI_CROSS_OFF &&
                (app->cross.x != state->cross_x || app->cross.y != state->cross_y ||
                 (int)app->cross.mode != state->cross_mode || app->cross.cycle < state->cross_cycle);
    button_rise = (split->runner_buttons_held & ~state->runner_buttons) != 0;
    state->cross_x = app->cross.x;
    state->cross_y = app->cross.y;
    state->cross_mode = (int)app->cross.mode;
    state->cross_cycle = app->cross.cycle;
    state->runner_buttons = split->runner_buttons_held;

    if( split->physical_moved_last )
        return;
    if( !new_cross && !button_rise )
        return;
    if( split->runner_pointer_valid )
    {
        state->click_cross_until_ms = now + APP_WATCH_CLICK_CROSS_MS;
        state->click_cross_x = split->runner_x;
        state->click_cross_y = split->runner_y;
    }
    if( !new_cross || state->menu_row_count == 0 )
        return;
    if( split->runner_x <= state->menu_x || split->runner_x >= state->menu_x + state->menu_width )
        return;
    for( int i = 0; i < state->menu_row_count; i++ )
    {
        struct App_WatchMenuRow const* row = &state->menu_rows[i];
        if( split->runner_y <= row->y_top || split->runner_y >= row->y_bottom )
            continue;
        if( !app_watch_pick_is_world(row->pick.kind) )
            break;
        state->press_active = 1;
        state->press_until_ms = now + APP_WATCH_PRESS_MARK_MS;
        state->press_pick = row->pick;
        snprintf(state->press_text, sizeof(state->press_text), "%s", row->text);
        state->presses++;
        break;
    }
    /* One press per remembered menu: the next press needs the next menu. */
    state->menu_row_count = 0;
}

/* The ground quad of one tile at its own height, through the frame's view. */
static int
app_watch_outline_tile(
    struct App* app,
    int tile_x,
    int tile_z,
    int level,
    uint32_t color)
{
    static const int corner[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    int px[4];
    int py[4];
    int count = 0;

    for( int c = 0; c < 4; c++ )
    {
        int const fine_x = (tile_x + corner[c][0]) * 128;
        int const fine_z = (tile_z + corner[c][1]) * 128;
        int const height = app_world_height(app, fine_x, fine_z, level);
        if( !app_world_project_at(app, fine_x, fine_z, height, &px[count], &py[count]) )
            continue;
        count++;
    }
    if( count < 2 )
        return 0;
    app_overlay_push_polygon(app, px, py, count, color, APP_OVERLAY_SEGMENT_WIDTH);
    return 1;
}

/**
 * The press outline, on the world list of the PRESENTED frame (called with
 * the hover footprint, app_build_entity_overlays). One predicted branch when
 * no script's view is attached.
 */
void
app_overlay_build_watch_world(struct App* app)
{
    struct App_WatchState* state = &g_watch_state;
    int before;

    assert(app);
    if( !app->world_views.split.attached )
        return;
    if( !app_watch_presented(app) || !app->world )
        return;
    app_watch_sync_attach(app);
    app_watch_note_runner_menu(app);
    app_watch_note_press(app);
    state->press_items_last = 0;
    if( !state->press_active )
        return;
    if( FrameClockSerial_LastFrameMs(&app->frame_clock.serial) >= state->press_until_ms )
    {
        state->press_active = 0;
        return;
    }
    before = OverlayStage_Count(&app->overlays, OVERLAY_SURFACE_WORLD);
    if( state->press_pick.kind == UI_MINIMENU_PICK_TERRAIN )
    {
        /* A deck tile (view_id != 0) is in its view's own coordinates; the
         * root world's is a scene tile. Only the root's is outlined. */
        if( state->press_pick.view_id == 0 )
            app_watch_outline_tile(
                app,
                state->press_pick.secondary_id,
                state->press_pick.tertiary_id,
                state->press_pick.quaternary_id,
                APP_WATCH_COLOR_PRESS);
    }
    else
    {
        /* A model that has gone (despawned, picked up, out of view) draws
         * nothing: the mark is about the thing, not where it was. */
        (void)app_overlay_outline_element_model(app, state->press_pick.id, APP_WATCH_COLOR_PRESS);
    }
    state->press_items_last = OverlayStage_Count(&app->overlays, OVERLAY_SURFACE_WORLD) - before;
}

static void
app_watch_canvas_push(
    struct App* app,
    struct UITreeEntityOverlay const* item)
{
    OverlayStage_Push(&app->overlays, OVERLAY_SURFACE_CANVAS, item);
}

static void
app_watch_canvas_segment(
    struct App* app,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t color,
    int line_width)
{
    struct UITreeEntityOverlay seg = {
        .kind = UITREE_ENTITY_OVERLAY_LINE,
        .x = x0 < x1 ? x0 : x1,
        .y = y0 < y1 ? y0 : y1,
        .w = x0 < x1 ? x1 - x0 : x0 - x1,
        .h = y0 < y1 ? y1 - y0 : y0 - y1,
        .color = color,
        .line_width = (uint8_t)line_width,
        .line_direction = ((x0 < x1) != (y0 < y1)) ? 1 : 0,
    };
    app_watch_canvas_push(app, &seg);
}

static void
app_watch_canvas_rect(
    struct App* app,
    int x,
    int y,
    int w,
    int h,
    uint32_t color,
    int trans)
{
    struct UITreeEntityOverlay rect = {
        .kind = UITREE_ENTITY_OVERLAY_RECT,
        .x = x,
        .y = y,
        .w = w,
        .h = h,
        .color = color,
        .trans = trans,
    };
    app_watch_canvas_push(app, &rect);
}

/* Centred on x, baseline at y, with a one-pixel shadow (the overhead chat's
 * recipe) unless the text sits on its own fill. */
static void
app_watch_canvas_text(
    struct App* app,
    int x,
    int y,
    int font_id,
    uint32_t color,
    int shadow,
    char const* text)
{
    struct UITreeEntityOverlay item = {
        .kind = UITREE_ENTITY_OVERLAY_TEXT,
        .x = x,
        .y = y + 1,
        .font_id = font_id,
        .color = APP_WATCH_COLOR_GHOST_SHADOW,
    };

    snprintf(item.text, sizeof(item.text), "%s", text);
    if( shadow )
    {
        item.x = x + 1;
        app_watch_canvas_push(app, &item);
        item.x = x;
    }
    item.y = y;
    item.color = color;
    app_watch_canvas_push(app, &item);
}

static int
app_watch_text_width(
    struct App* app,
    int font_id,
    char const* text)
{
    int width = font_id >= 0 ? app_measure_text_cb(app, font_id, text) : 0;
    /* No font resident yet: a fixed advance keeps the badge a sane size. */
    return width > 0 ? width : (int)strlen(text) * 7;
}

/* What the runner's own pick holds, as words: kind, the config id, the
 * absolute tile, and how many more hits are under it. Recomputed only when
 * the first world hit or the count changes (the getters walk a pool). */
static void
app_watch_ghost_label(struct App* app)
{
    struct App_WatchState* state = &g_watch_state;
    struct World_PickSet const* pickset = &App_RunnerView(app)->world_pickset;
    struct World_Picked const* hit = NULL;
    char const* kind = "tile";
    int id = -1;

    for( int i = 0; i < pickset->count && !hit; i++ )
    {
        enum World_PickType const type = pickset->items[i].type;
        if( type == WORLD_PICK_NPC || type == WORLD_PICK_SCENERY || type == WORLD_PICK_OBJSTACK ||
            type == WORLD_PICK_PLAYER )
            hit = &pickset->items[i];
    }
    if( !hit && pickset->count > 0 && pickset->items[0].type == WORLD_PICK_TERRAIN )
        hit = &pickset->items[0];
    if( !hit )
    {
        if( state->label_element_id != -1 || state->label_count != pickset->count )
            snprintf(state->ghost_label, sizeof(state->ghost_label), "runner");
        state->label_element_id = -1;
        state->label_count = pickset->count;
        return;
    }
    if( hit->element_id == state->label_element_id && (int)hit->type == state->label_type &&
        pickset->count == state->label_count )
        return;
    state->label_element_id = hit->element_id;
    state->label_type = (int)hit->type;
    state->label_count = pickset->count;
    switch( hit->type )
    {
    case WORLD_PICK_NPC:
    {
        struct WorldEntity_NPC* npc = World_NpcGetByElementId(app->world, hit->element_id, NULL);
        kind = "npc";
        id = npc ? npc->npc_id : -1;
        break;
    }
    case WORLD_PICK_SCENERY:
    {
        struct WorldEntity_Scenery* scenery = SceneryElement_Get(app->world, hit->element_id);
        kind = "loc";
        id = scenery ? scenery->loc_id : -1;
        break;
    }
    case WORLD_PICK_OBJSTACK:
    {
        struct WorldEntity_ObjStack* stack = World_ObjStackGetByElementId(app->world, hit->element_id);
        kind = "obj";
        id = stack ? stack->obj_id : -1;
        break;
    }
    case WORLD_PICK_PLAYER:
        kind = "player";
        break;
    default:
        kind = "tile";
        break;
    }
    if( id >= 0 )
        snprintf(
            state->ghost_label,
            sizeof(state->ghost_label),
            "runner: %s %d at %d,%d (%d hit%s)",
            kind,
            id,
            app->world->_base_tile_x + hit->tile_x,
            app->world->_base_tile_z + hit->tile_z,
            pickset->count,
            pickset->count == 1 ? "" : "s");
    else
        snprintf(
            state->ghost_label,
            sizeof(state->ghost_label),
            "runner: %s at %d,%d (%d hit%s)",
            kind,
            app->world->_base_tile_x + hit->tile_x,
            app->world->_base_tile_z + hit->tile_z,
            pickset->count,
            pickset->count == 1 ? "" : "s");
}

static void
app_watch_trace(
    struct App* app,
    char const* badge)
{
    struct App_WatchState* state = &g_watch_state;
    struct App_ViewSplit const* split = &app->world_views.split;

    if( !state->trace_resolved )
    {
        char const* path = ToriTelemetry_DebugEnv("TORIRS_WATCH_TRACE");
        state->trace_resolved = 1;
        if( path && path[0] )
        {
            state->trace = fopen(path, "w");
            assert(state->trace);
        }
    }
    if( !state->trace )
        return;
    fprintf(
        state->trace,
        "presented=%llu ms=%llu interact=%d badge=\"%s\" ghost=%d,%d,%d buttons=%d click_cross=%d "
        "runner_menu=%d rows=%d presses=%llu press=%d kind=%d element=%d a=%d b=%d c=%d items=%d "
        "text=\"%s\" label=\"%s\" badge_box=%d,%d,%d viewport=%d,%d,%d,%d cuts=%llu\n",
        (unsigned long long)split->presented_frames,
        (unsigned long long)FrameClockSerial_LastFrameMs(&app->frame_clock.serial),
        split->interact,
        badge,
        split->runner_pointer_valid,
        split->runner_x,
        split->runner_y,
        split->runner_buttons_held,
        FrameClockSerial_LastFrameMs(&app->frame_clock.serial) < state->click_cross_until_ms,
        App_RunnerView(app)->minimenu->visible ? 1 : 0,
        state->menu_row_count,
        (unsigned long long)state->presses,
        state->press_active,
        (int)state->press_pick.kind,
        state->press_pick.id,
        state->press_pick.secondary_id,
        state->press_pick.tertiary_id,
        state->press_pick.quaternary_id,
        state->press_items_last,
        state->press_active ? state->press_text : "",
        state->ghost_label,
        state->badge_x,
        state->badge_y,
        state->badge_w,
        app->world_views.emit_desc.x,
        app->world_views.emit_desc.y,
        app->world_views.emit_desc.w,
        app->world_views.emit_desc.h,
        (unsigned long long)state->canvas_cuts);
    fflush(state->trace);
}

/*
 * An op tap's popup text -- Jagex Minimenu::DrawFeedbackText (desktop 216;
 * Android 241 FUN_00617174's second half): the row the tap ran, "<op> <target>",
 * in a box beside the tap, right of it on the left half of the canvas and left
 * of it on the right, clear of the disc. 40 client cycles; with the feedback's
 * fade on, the alpha falls from cycle 20. Only for an op (the red run) and
 * only while setfeedbackshowpopuptext (3131) is on, which the cache says for
 * the phone's toplevel.
 *
 * The box is the minimenu's: Android 241's popup draws in the menu palette
 * (FUN_0068dab8 +0x60: 0x5d5447 edge and fill, 0x000000 rule, white text).
 */
#define APP_FEEDBACK_TEXT_CYCLES 40
#define APP_FEEDBACK_TEXT_FADE_CYCLE 20
#define APP_FEEDBACK_TEXT_BOX_H 18
#define APP_FEEDBACK_TEXT_BASELINE 13

void
app_overlay_build_feedback_text(struct App* app)
{
    struct RS_CS2ClientState const* client;
    int const cycle = app->ink.cycle / APP_FEEDBACK_CYCLE_MS;
    int font_id;
    int half = 0;
    int trans = 0;
    int box_w;
    int box_x;
    int box_y;

    assert(app);
    client = &app->host.client;
    if( !UIInk_IsActive(&app->ink) || !client->show_mouse_cross || !client->feedback_popup_text )
        return;
    if( app->ink.colour != TORIRS_INKWELL_RED || app->ink.text[0] == '\0' )
        return;
    if( cycle >= APP_FEEDBACK_TEXT_CYCLES )
        return;
    if( client->feedback_fade && cycle > APP_FEEDBACK_TEXT_FADE_CYCLE )
        trans = 255 * (cycle - APP_FEEDBACK_TEXT_FADE_CYCLE) /
                (APP_FEEDBACK_TEXT_CYCLES - APP_FEEDBACK_TEXT_FADE_CYCLE);
    if( client->feedback_scene > 0 )
    {
        int count = 0;
        struct ToriDraw_Sprite** frames =
            ToriDraw_SceneSpriteGet(app->bridge.scene, client->feedback_scene, &count);
        if( frames && count > 0 )
            half = frames[0]->width / 2;
    }

    font_id = app_minimenu_font_scene_id(app);
    box_w = app_watch_text_width(app, font_id, app->ink.text) + 6;
    box_x = app->ink.x <= UITREE_LAYOUT_ROOT_W / 2 ? app->ink.x + half : app->ink.x - half - box_w;
    box_y = app->ink.y;
    app_watch_canvas_rect(app, box_x, box_y, box_w, APP_FEEDBACK_TEXT_BOX_H, 0xFF5D5447u, trans);
    app_watch_canvas_rect(
        app, box_x + 1, box_y + 1, box_w - 2, APP_FEEDBACK_TEXT_BOX_H - 2, 0xFF000000u, trans);
    app_watch_canvas_rect(
        app, box_x + 2, box_y + 2, box_w - 4, APP_FEEDBACK_TEXT_BOX_H - 4, 0xFF5D5447u, trans);
    {
        struct UITreeEntityOverlay item = {
            .kind = UITREE_ENTITY_OVERLAY_TEXT,
            .x = box_x + box_w / 2,
            .y = box_y + APP_FEEDBACK_TEXT_BASELINE,
            .font_id = font_id,
            .color = 0xFFFFFFFFu,
            .trans = trans,
        };
        snprintf(item.text, sizeof(item.text), "%s", app->ink.text);
        app_watch_canvas_push(app, &item);
    }
}

/**
 * The badge and the ghost cursor, appended to the CANVAS list after every
 * plugin's items (app_build_canvas_overlays). `count` is the list's length
 * before them; the answer is its length after. With no script's view
 * attached, or for a walk through the runner's view, nothing is added.
 */
int
app_overlay_build_watch_canvas(
    struct App* app,
    int count)
{
    struct App_WatchState* state = &g_watch_state;
    struct App_ViewSplit const* split = &app->world_views.split;
    struct UITreeEmitDesc const* viewport = &app->world_views.emit_desc;
    char const* badge;
    int font_id;
    int badge_w;
    int badge_h = 18;
    int badge_x;
    int badge_y;

    assert(app);
    state->canvas_base = count;
    if( !split->attached )
        return count;
    if( !app_watch_presented(app) )
        return count;
    app_watch_sync_attach(app);
    font_id = app_minimenu_font_scene_id(app);

    /* THE BADGE: top-centre of the world viewport, which every window size
     * and every gameframe has. */
    badge = split->interact ? "You can interact (Scripts: Interact is on)" : "Runner has control";
    badge_w = app_watch_text_width(app, font_id, badge) + 16;
    badge_x = viewport->x + (viewport->w - badge_w) / 2;
    if( badge_x < 2 )
        badge_x = 2;
    badge_y = viewport->y + 4;
    state->badge_x = badge_x;
    state->badge_y = badge_y;
    state->badge_w = badge_w;
    if( split->interact )
    {
        app_watch_canvas_rect(app, badge_x - 1, badge_y - 1, badge_w + 2, badge_h + 2, APP_WATCH_COLOR_BADGE_EDGE_ON, 0);
        app_watch_canvas_rect(app, badge_x, badge_y, badge_w, badge_h, APP_WATCH_COLOR_BADGE_FILL_ON, 0);
        app_watch_canvas_text(app, badge_x + badge_w / 2, badge_y + 13, font_id, APP_WATCH_COLOR_BADGE_TEXT_ON, 0, badge);
    }
    else
    {
        app_watch_canvas_rect(app, badge_x, badge_y, badge_w, badge_h, APP_WATCH_COLOR_BADGE_FILL_OFF, 80);
        app_watch_canvas_text(app, badge_x + badge_w / 2, badge_y + 13, font_id, APP_WATCH_COLOR_BADGE_TEXT_OFF, 1, badge);
    }

    /* THE GHOST CURSOR: a ring of four ticks around the runner's pointer
     * (shadowed, so it reads on sky and on sand), a red X while it presses,
     * and what its pick holds under it. */
    if( split->runner_pointer_valid )
    {
        int const x = split->runner_x;
        int const y = split->runner_y;
        static const int tick[4][4] = {
            { -9, 0, -3, 0 },
            { 3, 0, 9, 0 },
            { 0, -9, 0, -3 },
            { 0, 3, 0, 9 },
        };

        for( int pass = 0; pass < 2; pass++ )
        {
            uint32_t const color = pass == 0 ? APP_WATCH_COLOR_GHOST_SHADOW : APP_WATCH_COLOR_GHOST;
            int const offset = pass == 0 ? 1 : 0;
            for( int i = 0; i < 4; i++ )
                app_watch_canvas_segment(
                    app,
                    x + tick[i][0] + offset,
                    y + tick[i][1] + offset,
                    x + tick[i][2] + offset,
                    y + tick[i][3] + offset,
                    color,
                    2);
        }
        app_watch_canvas_rect(app, x - 1, y - 1, 3, 3, APP_WATCH_COLOR_GHOST, 0);
        if( split->runner_buttons_held ||
            FrameClockSerial_LastFrameMs(&app->frame_clock.serial) < state->click_cross_until_ms )
        {
            int const cx = split->runner_buttons_held ? x : state->click_cross_x;
            int const cy = split->runner_buttons_held ? y : state->click_cross_y;
            app_watch_canvas_segment(app, cx - 6, cy - 6, cx + 6, cy + 6, APP_WATCH_COLOR_CLICK_CROSS, 2);
            app_watch_canvas_segment(app, cx - 6, cy + 6, cx + 6, cy - 6, APP_WATCH_COLOR_CLICK_CROSS, 2);
        }
        if( app->world )
            app_watch_ghost_label(app);
        else
            snprintf(state->ghost_label, sizeof(state->ghost_label), "runner");
        app_watch_canvas_text(app, x, y + 22, font_id, APP_WATCH_COLOR_GHOST, 1, state->ghost_label);
    }
    app_watch_trace(app, badge);
    return OverlayStage_Count(&app->overlays, OVERLAY_SURFACE_CANVAS);
}

/**
 * The canvas list's length for a walk that reuses this frame's list (the
 * list is built once per frame): a walk through the runner's view (its
 * photograph) stops before the watch items.
 */
int
app_overlay_watch_canvas_count(
    struct App* app,
    int count)
{
    assert(app);
    if( !app->world_views.split.attached )
        return count;
    if( app_watch_presented(app) )
        return count;
    if( g_watch_state.canvas_base >= count )
        return count;
    g_watch_state.canvas_cuts++;
    return g_watch_state.canvas_base;
}

/* ---- in-scene tile markers as world geometry ---------------------------- */

enum
{
    APP_WORLD_MARKS_MAX = 256,
    /** Height units above the plane (negative is up), as the collision layers
     *  lie (app_mapeditor_overlay.c APP_COLL_WORLD_LIFT). */
    APP_WORLD_MARK_LIFT = 3,
};
static struct AppWorldOverlayVerts s_mark_fills;
static struct AppWorldOverlayVerts s_mark_lines;

void
app_world_overlay_marks_reset(void)
{
    s_mark_fills.count = 0;
    s_mark_lines.count = 0;
}

static void
app_world_mark_quad(
    struct ToriRS_WorldOverlayVertex* out,
    float const* x,
    float y,
    float const* z,
    uint32_t argb)
{
    static const int k_order[6] = { 0, 1, 2, 0, 2, 3 };
    for( int i = 0; i < 6; i++ )
    {
        out[i].x = x[k_order[i]];
        out[i].y = y;
        out[i].z = z[k_order[i]];
        out[i].argb = argb;
    }
}

void
app_world_overlay_mark_tile(
    struct App* app,
    int scene_x,
    int scene_z,
    int plane_y,
    uint32_t fill_argb,
    uint32_t line_argb,
    int line_width)
{
    float const x0 = (float)(scene_x * 128);
    float const z0 = (float)(scene_z * 128);
    float const x1 = x0 + 128.0f;
    float const z1 = z0 + 128.0f;
    float const y = (float)(plane_y - APP_WORLD_MARK_LIFT);

    assert(app);
    assert(line_width >= 0);
    if( s_mark_fills.count + 6 > APP_WORLD_MARKS_MAX * 6 )
        return;
    if( (fill_argb >> 24) != 0u )
    {
        float const qx[4] = { x0, x1, x1, x0 };
        float const qz[4] = { z0, z0, z1, z1 };
        app_world_mark_quad(AppWorldOverlayVerts_Add(&s_mark_fills, 6), qx, y, qz, fill_argb);
    }
    if( line_width > 0 )
    {
        /* The border's half width on the ground: about `line_width` pixels at
         * the tile's distance from the eye, the collision lines' rule. */
        double const dx = x0 + 64.0 - app->world_views.frame->world_camera_pos.x;
        double const dz = z0 + 64.0 - app->world_views.frame->world_camera_pos.z;
        double px = sqrt(dx * dx + dz * dz) / 760.0;
        float hw;
        if( px < 1.5 )
            px = 1.5;
        hw = (float)(px * line_width);
        {
            /* The four edges as ribbons centred on them, each running past
             * the corners by its half width so the corners close. */
            float const ex[4][4] = { { x0 - hw, x1 + hw, x1 + hw, x0 - hw },
                                     { x1 - hw, x1 + hw, x1 + hw, x1 - hw },
                                     { x0 - hw, x1 + hw, x1 + hw, x0 - hw },
                                     { x0 - hw, x0 + hw, x0 + hw, x0 - hw } };
            float const ez[4][4] = { { z0 - hw, z0 - hw, z0 + hw, z0 + hw },
                                     { z0 - hw, z0 - hw, z1 + hw, z1 + hw },
                                     { z1 - hw, z1 - hw, z1 + hw, z1 + hw },
                                     { z0 - hw, z0 - hw, z1 + hw, z1 + hw } };
            for( int e = 0; e < 4; e++ )
                app_world_mark_quad(AppWorldOverlayVerts_Add(&s_mark_lines, 6), ex[e], y, ez[e], line_argb);
        }
    }
}

void
app_world_overlay_marks(
    struct ToriRS_WorldOverlayVertex const** out_fills,
    int* out_fill_count,
    struct ToriRS_WorldOverlayVertex const** out_lines,
    int* out_line_count)
{
    assert(out_fills);
    assert(out_fill_count);
    assert(out_lines);
    assert(out_line_count);
    if( s_mark_fills.count + s_mark_lines.count == 0 )
    {
        AppWorldOverlayVerts_Free(&s_mark_fills);
        AppWorldOverlayVerts_Free(&s_mark_lines);
    }
    *out_fills = s_mark_fills.at;
    *out_fill_count = s_mark_fills.count;
    *out_lines = s_mark_lines.at;
    *out_line_count = s_mark_lines.count;
}
