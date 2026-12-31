/*
 * PluginExec, of the picture: marks, lines, words and pictures of plugins.
 *
 * They are drawn when the picture is painted, in v3's three places: over the world and behind the
 * interface, over the interface and behind the menu, and on a plugin's own page. A tile that is
 * marked as part of the ground goes among the tiles: for a painter as entries behind the tile's own
 * in the Painter's list, for a renderer that tests depth as triangles in the world.
 */
#include "configs/configs.h"
#include "engine/png_decode.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/paint.h"
#include "game/picture.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_worldmap.h"
#include "graphics/convex_hull.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "plugins/plugins.h"
#include "render/torirs_world_projection.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw.h"
#include "toridraw_font.h"
#include "toridraw_sprite.h"
#include "ui/minimap_view.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum
{
    NEAR_PLANE = 50,            /* as for the client's own marks */
    DEFAULT_ACTOR_HEIGHT = 200, /* an actor whose model is not here */
    MARK_HEIGHT = 3,            /* over the ground, or the two would fight for the depth */
    HULL_DIRECTIONS = 16        /* the directions in which a hull is measured, each both ways */
};

static struct Plugins*
get_plugins(void* core)
{
    return ((struct GameCore*)core)->plugins;
}

/* ---- where ---- */

/* `up`: over sea level. */
static int
project_point(
    struct GameCore const* core,
    int x,
    int z,
    int y,
    int* out_x,
    int* out_y)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct WorldPictureCamera eye;

    /* The outermost tiles have no ground. */
    if( view->kind != UITREE_EMIT_WORLD || !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) ||
        x < 128 || z < 128 )
        return 0;
    eye = GameCore_GetPictureCamera(core);
    return ToriRS_WorldProjectPoint(
        &eye.camera,
        &eye.pos,
        view->x,
        view->y,
        view->w,
        view->h,
        NEAR_PLANE,
        x,
        y,
        z,
        out_x,
        out_y);
}

static int
project_above_ground(
    void* user,
    int x,
    int z,
    int height,
    int* out_x,
    int* out_y)
{
    struct GameCore* const core = user;

    return project_point(
        core,
        x,
        z,
        Ground_GetHeight(
            GameWorld_GetRootMap(core->world), x, z, GameWorld_GetPlayerLevel(core->world)) -
            height,
        out_x,
        out_y);
}

/* ---- lines and words ---- */

static void
select_canvas(
    void* user,
    int where)
{
    struct Plugins* const p = get_plugins(user);

    p->active_drawing = where == TORIRS_PLUGIN_ENGINE_DRAW_CANVAS  ? &p->drawn_over_all
                        : where == TORIRS_PLUGIN_ENGINE_DRAW_PANEL ? &p->drawn_on_panel
                                                                   : &p->drawn_over_world;
}

static int
draw_line(
    void* user,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t rgb)
{
    return PluginDrawing_AddLine(
        get_plugins(user)->active_drawing, x0, y0, x1, y1, rgb, TORIRS_TILE_OUTLINE_WIDTH_DEFAULT);
}

static int
draw_rect(
    void* user,
    int x,
    int y,
    int w,
    int h,
    uint32_t rgb,
    int alpha)
{
    return PluginDrawing_AddRect(get_plugins(user)->active_drawing, x, y, w, h, rgb, alpha);
}

static int
draw_polygon(
    void* user,
    int const* xs,
    int const* ys,
    int count,
    uint32_t fill,
    int alpha,
    uint32_t outline,
    int width)
{
    return PluginDrawing_AddPolygon(
        get_plugins(user)->active_drawing, xs, ys, count, fill, alpha, outline, width);
}

static SceneId
get_font_id(struct GameCore* core)
{
    int const font = Revision_FindFont(core->revision, "p11");

    return font >= 0 ? GameCore_LoadFont(core, font) : 0;
}

static struct ToriDraw_Font*
get_font(struct GameCore* core)
{
    SceneId const id = get_font_id(core);
    union SceneData const* const data = id ? Scene_GetAsset(core->scene, id) : NULL;

    return data ? data->font : NULL;
}

static int
draw_text(
    void* user,
    int x,
    int y,
    char const* text,
    uint32_t rgb)
{
    struct UITreeEntityOverlay item = { .kind = UITREE_ENTITY_OVERLAY_TEXT,
                                        .x = x,
                                        .y = y,
                                        .color = rgb,
                                        .font_id = get_font_id(user) };

    snprintf(item.text, sizeof(item.text), "%s", text);
    return PluginDrawing_AddItem(get_plugins(user)->active_drawing, &item);
}

static int
text_width(
    void* user,
    char const* text)
{
    struct ToriDraw_Font* const f = get_font(user);

    return f ? ToriDraw_FontMeasurePlain(f, text) : -1;
}

static int
text_height(void* user)
{
    struct ToriDraw_Font* const f = get_font(user);

    return f ? f->line_height : -1;
}

/* ---- pictures ---- */

static void
image_release(
    void* user,
    int slot)
{
    struct Plugins* const p = get_plugins(user);

    assert(slot >= 0);
    assert(slot < TORIRS_PLUGIN_IMAGES_MAX);
    if( !p->images[slot] )
        return;
    GameCore_RemovePluginSprite(user, p->images[slot]);
    Scene_UnlockAsset(((struct GameCore*)user)->scene, p->images[slot]);
    p->images[slot] = 0;
}

/* Takes the pixels: they are ToriDraw's. */
static int
set_image(
    struct GameCore* core,
    int slot,
    int w,
    int h,
    uint32_t* pixels)
{
    image_release(core, slot);
    core->plugins->images[slot] =
        Scene_AddLockedSprite(core->scene, ToriDraw_SpriteNewFromArgbOwned(pixels, w, h));
    core->picture_dirty = true;
    return 1;
}

static uint32_t*
new_pixels(
    int w,
    int h)
{
    uint32_t* const pixels = TORIDRAW_MALLOC((size_t)w * (size_t)h * sizeof(*pixels));

    assert(pixels);
    return pixels;
}

static int
image_publish_argb(
    void* core,
    int slot,
    int w,
    int h,
    uint32_t const* argb)
{
    uint32_t* pixels;

    if( w <= 0 || h <= 0 )
        return 0;
    pixels = new_pixels(w, h);
    memcpy(pixels, argb, (size_t)w * (size_t)h * sizeof(*pixels));
    return set_image(core, slot, w, h, pixels);
}

/* One pixel of the small picture: the mean of those that it stands for. */
static uint32_t
average_pixels(
    uint32_t const* from,
    int stride,
    int x0,
    int x1,
    int y0,
    int y1)
{
    uint32_t sum[4] = { 0 };
    uint32_t const count = (uint32_t)((x1 - x0) * (y1 - y0));

    for( int y = y0; y < y1; y++ )
        for( int x = x0; x < x1; x++ )
            for( int part = 0; part < 4; part++ )
                sum[part] += from[y * stride + x] >> 8 * part & 0xff;
    return sum[3] / count << 24 | sum[2] / count << 16 | sum[1] / count << 8 | sum[0] / count;
}

static int
at_least_one_more(
    int first,
    int last)
{
    return last > first ? last : first + 1;
}

/* Never larger than it is. */
static int
image_publish_fit(
    void* core,
    int slot,
    void const* data,
    int size,
    int max_w,
    int max_h,
    int* out_w,
    int* out_h)
{
    uint32_t* read = NULL;
    uint32_t* pixels;
    int w = 0;
    int h = 0;
    double part;

    if( !PngDecode_Argb(ToriMem_Frame(), data, size, &w, &h, &read) )
        return 0;
    part = fmin(1.0, fmin((double)max_w / w, (double)max_h / h));
    *out_w = part * w < 1 ? 1 : (int)(part * w);
    *out_h = part * h < 1 ? 1 : (int)(part * h);
    pixels = new_pixels(*out_w, *out_h);
    for( int y = 0; y < *out_h; y++ )
        for( int x = 0; x < *out_w; x++ )
        {
            int const x0 = (int)((int64_t)x * w / *out_w);
            int const y0 = (int)((int64_t)y * h / *out_h);

            pixels[y * *out_w + x] = average_pixels(
                read,
                w,
                x0,
                at_least_one_more(x0, (int)((int64_t)(x + 1) * w / *out_w)),
                y0,
                at_least_one_more(y0, (int)((int64_t)(y + 1) * h / *out_h)));
        }
    ToriMem_Free(ToriMem_Frame(), read);
    return set_image(core, slot, *out_w, *out_h, pixels);
}

static int
image_publish(
    void* core,
    int slot,
    void const* data,
    int size,
    int* out_w,
    int* out_h)
{
    return image_publish_fit(core, slot, data, size, INT_MAX, INT_MAX, out_w, out_h);
}

/* NULL: it has not come yet. */
static struct ToriDraw_Sprite const*
get_sprite(
    struct GameCore* core,
    SceneId id,
    int frame)
{
    union SceneData const* const data = Scene_GetAsset(core->scene, id);

    return data && frame < data->sprite.count ? data->sprite.frames[frame] : NULL;
}

static int
image_read(
    void* user,
    int slot,
    uint32_t* out,
    int max)
{
    struct Plugins const* const p = get_plugins(user);
    struct ToriDraw_Sprite const* const sprite =
        p->images[slot] ? get_sprite(user, p->images[slot], 0) : NULL;
    int const count = sprite ? sprite->width * sprite->height : 0;

    if( count == 0 || count > max )
        return 0;
    memcpy(out, sprite->pixels_argb, (size_t)count * sizeof(*out));
    return count;
}

/* 1: here. 0: it comes. -1: never. */
static int
get_sprite_state(
    struct GameCore* core,
    SceneId id,
    int frame)
{
    if( id <= 0 || Scene_IsMissing(core->scene, id) )
        return -1;
    if( !Scene_GetAsset(core->scene, id) )
        return 0;
    return get_sprite(core, id, frame) && get_sprite(core, id, frame)->pixels_argb ? 1 : -1;
}

/* The interface's own icon of it. */
static int
obj_image(
    void* user,
    int slot,
    int obj,
    int count,
    int style,
    int* out_w,
    int* out_h)
{
    struct GameCore* const core = user;
    SceneId const id = GameCore_LockItemIcon(
        core,
        obj,
        count,
        style == TORIRS_ITEM_ICON_PLAIN      ? SCENE_ICON_PLAIN
        : style == TORIRS_ITEM_ICON_SELECTED ? SCENE_ICON_WHITE
                                             : SCENE_ICON_BLACK);
    int const state = get_sprite_state(core, id, 0);
    struct ToriDraw_Sprite const* const sprite = state > 0 ? get_sprite(core, id, 0) : NULL;

    if( !sprite )
        return state;
    *out_w = sprite->width;
    *out_h = sprite->height;
    return image_publish_argb(core, slot, sprite->width, sprite->height, sprite->pixels_argb);
}

static int
sprite_pixels(
    void* user,
    int graphic,
    int frame,
    uint32_t const** out,
    int* out_w,
    int* out_h)
{
    struct GameCore* const core = user;
    SceneId const id = GameCore_LoadSprite(core, graphic);
    int const state = get_sprite_state(core, id, frame);
    struct ToriDraw_Sprite const* const sprite = state > 0 ? get_sprite(core, id, frame) : NULL;

    if( !sprite )
        return state;
    *out = sprite->pixels_argb;
    *out_w = sprite->width;
    *out_h = sprite->height;
    return 1;
}

static int
draw_image(
    void* user,
    int slot,
    int x,
    int y,
    int w,
    int h,
    int clip_x,
    int clip_y,
    int clip_w,
    int clip_h,
    int trans)
{
    struct Plugins* const p = get_plugins(user);

    if( !p->images[slot] )
        return 0;
    return PluginDrawing_AddItem(
        p->active_drawing,
        &(struct UITreeEntityOverlay){
            .kind = UITREE_ENTITY_OVERLAY_SPRITE,
            .scene_id = p->images[slot],
            .x = x,
            .y = y,
            .w = w,
            .h = h,
            .trans = trans < 0     ? 0
                     : trans > 255 ? 255
                                   : trans,
            .clip_x = clip_x,
            .clip_y = clip_y,
            .clip_w = clip_w,
            .clip_h = clip_h,
        });
}

/* ---- tiles ---- */

/* The corners of a tile on the canvas, those before the camera. On a boat's deck it is where the
 * boat has it. `*y`: how high its south-west corner is; a mark is flat. */
static int
tile_corners(
    struct GameCore* core,
    int view,
    int x,
    int z,
    int level,
    int* out_y,
    int xs[4],
    int ys[4])
{
    static int const corners[4][2] = {
        { 0, 0 },
        { 1, 0 },
        { 1, 1 },
        { 0, 1 }
    };
    int count = 0;

    *out_y = GameWorld_GroundHeightAt(core->world, view, x * 128, z * 128, level, true);
    for( int i = 0; i < 4; i++ )
    {
        int at_x = (x + corners[i][0]) * 128;
        int at_z = (z + corners[i][1]) * 128;

        GameWorld_DeckToRootPosition(core->world, view, &at_x, &at_z);
        count += project_point(core, at_x, at_z, *out_y, &xs[count], &ys[count]);
    }
    return count;
}

static int
draw_tile(
    void* user,
    int tile_x,
    int tile_z,
    int level,
    uint32_t rgb,
    int outline_width,
    uint32_t fill_rgb,
    int fill_alpha,
    int depth)
{
    struct GameCore* const core = user;
    struct Plugins* const p = core->plugins;
    struct World const* const root = GameWorld_GetRootMap(core->world);
    int xs[4];
    int ys[4];
    int hull_x[4];
    int hull_y[4];
    int x;
    int z;
    int y;
    int count;
    int view;
    bool in_scene;
    struct PluginDrawing* onto;

    if( !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return 0;
    view = WorldviewRegistry_HomeViewForAbsTile(&core->world->views, tile_x, tile_z, &x, &z);
    if( view == WORLDVIEW_ROOT )
    {
        x = tile_x - root->_base_tile_x;
        z = tile_z - root->_base_tile_z;
    }
    fill_alpha = fill_alpha > 255 ? 255 : fill_alpha;
    in_scene = depth == TORIRS_TILE_IN_SCENE && view == WORLDVIEW_ROOT && x >= 0 && z >= 0 &&
               x < root->_scene_size && z < root->_scene_size && level >= 0 &&
               level < WORLD_MAP_TERRAIN_LEVELS;
    count = tile_corners(core, view, x, z, level, &y, xs, ys);
    if( count < 2 && !(in_scene && core->features.renderer.has_depth_test) )
        return 0;
    onto = in_scene ? &p->drawn_on_ground : p->active_drawing;
    if( in_scene )
        Plugins_AddGroundMark(
            p,
            &(struct PluginGroundMark){
                .x = x,
                .z = z,
                .level = level,
                .y = y,
                .fill_colour =
                    fill_alpha > 0 ? (uint32_t)fill_alpha << 24 | (fill_rgb & 0xffffff) : 0,
                .line_colour = rgb | 0xff000000u,
                .line_width = outline_width,
                .first_item = onto->count,
            });
    if( in_scene && core->features.renderer.has_depth_test )
        return 1;
    count = ToriDraw_ConvexHull(xs, ys, count, hull_x, hull_y);
    count = PluginDrawing_AddPolygon(
        onto, hull_x, hull_y, count, fill_rgb, fill_alpha, rgb, outline_width);
    if( in_scene )
        p->ground_marks[p->ground_mark_count - 1].item_count = count;
    return count;
}

/* ---- the outline of something in the world ---- */

/* Its place in the pool of the big map; -1: it is no loc of it. */
static int
find_loc_pool_index(
    struct GameCore* core,
    int entity)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldEntity_Scenery const* loc;
    int* const known = &core->plugins->loc_lookup[entity & (PLUGIN_LOC_LOOKUP_SIZE - 1)].entity;
    int* const at = &core->plugins->loc_lookup[entity & (PLUGIN_LOC_LOOKUP_SIZE - 1)].pool_index;

    if( *known == entity &&
        (*at < 0 || ((loc = GameWorld_GetLoc(map, *at)) && loc->element_id == entity)) )
        return *at;
    *known = entity;
    for( *at = -1; (loc = GameWorld_NextLoc(map, at)); )
        if( loc->element_id == entity )
            break;
    return *at;
}

/* Its model as it stands in the picture, and where: fine units of the map in use. False: nothing is
 * drawn of it. */
static bool
find_entity_model(
    struct GameCore* core,
    int entity,
    struct ToriDraw_ModelHandle* model,
    struct ToriDraw_Position* place)
{
    struct EntityModel const* look;
    struct PainterMap const* const map = core->painter_maps[WORLDVIEW_ROOT];
    SceneId thing = 0;
    int at;

    if( entity <= 0 || !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return false;
    look = EntityModels_FindModel(&core->world->entity_models, entity);
    if( look )
        thing = look->thing;
    else if( (at = find_loc_pool_index(core, entity)) >= 0 && map )
        thing = PainterMap_GetLocId(map, at);
    if( thing <= 0 || (thing & WORLD_PAINTER_ENTITY) ||
        !Scene_FindInstance(core->scene, thing, model, place) )
        return false;
    place->x -= GameWorld_GetRootMap(core->world)->_base_tile_x * 128;
    place->z -= GameWorld_GetRootMap(core->world)->_base_tile_z * 128;
    return true;
}

static int
draw_convex_hull(
    struct GameCore* core,
    int const* xs,
    int const* ys,
    int count,
    uint32_t rgb,
    int alpha)
{
    int hull_x[2 * HULL_DIRECTIONS];
    int hull_y[2 * HULL_DIRECTIONS];

    if( count < 2 )
        return 0;
    count = ToriDraw_ConvexHull(xs, ys, count, hull_x, hull_y);
    return PluginDrawing_AddPolygon(
        core->plugins->active_drawing,
        hull_x,
        hull_y,
        count,
        rgb,
        alpha,
        rgb,
        TORIRS_TILE_OUTLINE_WIDTH_DEFAULT);
}

/* The box round it. */
static int
draw_model_box(
    struct GameCore* core,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    uint32_t rgb,
    int alpha)
{
    struct ToriDraw_BoundsCylinder const* const bounds = ToriDraw_ModelGetBoundsCylinder(model);
    int xs[8];
    int ys[8];
    int count = 0;

    if( !bounds || bounds->radius <= 0 )
        return 0;
    for( int i = 0; i < 8; i++ )
        count += project_point(
            core,
            place->x + (i & 1 ? bounds->radius : -bounds->radius),
            place->z + (i & 2 ? bounds->radius : -bounds->radius),
            place->y + (i & 4 ? bounds->min_y : bounds->max_y),
            &xs[count],
            &ys[count]);
    return draw_convex_hull(core, xs, ys, count, rgb, alpha);
}

static int64_t
rotate_pair(
    int64_t* a,
    int64_t b,
    int angle)
{
    int64_t const sin = ToriDraw_Sin(angle & 2047);
    int64_t const cos = ToriDraw_Cos(angle & 2047);
    int64_t const was = *a;

    *a = (b * sin + was * cos) >> 16;
    return (b * cos - was * sin) >> 16;
}

/* Its shape: of all its corners on the canvas, those that lie the farthest in each of some
 * directions. */
static int
draw_model_hull(
    struct GameCore* core,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    uint32_t rgb,
    int alpha)
{
    vertexint_t const* const vx = ToriDraw_ModelGetVerticesX(model);
    vertexint_t const* const vy = ToriDraw_ModelGetVerticesY(model);
    vertexint_t const* const vz = ToriDraw_ModelGetVerticesZ(model);
    int const vertices = ToriDraw_ModelGetVertexCount(model);
    int64_t far[2 * HULL_DIRECTIONS];
    int xs[2 * HULL_DIRECTIONS];
    int ys[2 * HULL_DIRECTIONS];
    int count = 0;
    bool any = false;

    if( !vx || !vy || !vz )
        return 0;
    for( int v = 0; v < vertices; v++ )
    {
        int64_t x = vx[v];
        int64_t y = vy[v];
        int64_t z = vz[v];
        int sx;
        int sy;

        if( place->roll )
            y = rotate_pair(&x, y, place->roll);
        if( place->pitch )
            y = -rotate_pair(&z, -y, place->pitch);
        if( place->yaw )
            z = rotate_pair(&x, z, place->yaw);
        if( !project_point(
                core, place->x + (int)x, place->z + (int)z, place->y + (int)y, &sx, &sy) )
            continue;
        for( int way = 0; way < 2 * HULL_DIRECTIONS; way++ )
        {
            int const angle = way * (2048 / (2 * HULL_DIRECTIONS));
            int64_t const reach =
                (int64_t)sx * ToriDraw_Cos(angle) + (int64_t)sy * ToriDraw_Sin(angle);

            if( any && reach <= far[way] )
                continue;
            far[way] = reach;
            xs[way] = sx;
            ys[way] = sy;
        }
        any = true;
    }
    if( !any )
        return 0;
    /* Each once: v3's hull does not like two in one place. */
    for( int i = 0; i < 2 * HULL_DIRECTIONS; i++ )
    {
        bool again = false;

        for( int j = 0; j < count && !again; j++ )
            again = xs[j] == xs[i] && ys[j] == ys[i];
        if( again )
            continue;
        xs[count] = xs[i];
        ys[count++] = ys[i];
    }
    return draw_convex_hull(core, xs, ys, count, rgb, alpha);
}

static int
draw_hull(
    void* core,
    int entity,
    uint32_t rgb,
    int alpha,
    int shape)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;

    if( !find_entity_model(core, entity, &model, &place) )
        return 0;
    return shape == TORIRS_HULL_MESH ? draw_model_hull(core, model, &place, rgb, alpha)
                                     : draw_model_box(core, model, &place, rgb, alpha);
}

int
GameCore_GetEntityHeight(
    struct GameCore* core,
    int entity)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;
    vertexint_t const* y;
    int height = 0;

    if( !find_entity_model(core, entity, &model, &place) )
        return entity > 0 && EntityModels_FindModel(&core->world->entity_models, entity)
                   ? DEFAULT_ACTOR_HEIGHT
                   : 0;
    y = ToriDraw_ModelGetVerticesY(model);
    for( int i = 0; y && i < ToriDraw_ModelGetVertexCount(model); i++ )
        height = -(int)y[i] > height ? -(int)y[i] : height;
    return height > 0 ? height : DEFAULT_ACTOR_HEIGHT;
}

static int
element_height(
    void* core,
    int entity)
{
    return GameCore_GetEntityHeight(core, entity);
}

/* ---- the two maps ---- */

static int
minimap_bounds(
    void* user,
    struct ToriRS_MinimapBounds* out)
{
    struct MinimapView const* const map = &((struct GameCore*)user)->minimap.view;

    if( !map->valid )
        return 0;
    *out = (struct ToriRS_MinimapBounds){
        .box = { map->x, map->y, map->w, map->h },
        .centre_x = map->x + map->w / 2,
        .centre_y = map->y + map->h / 2,
        .radius = MINIMAP_DOT_RADIUS_PIXELS,
    };
    return 1;
}

static int
minimap_project(
    void* user,
    int x,
    int z,
    int* out_x,
    int* out_y)
{
    struct GameCore* const core = user;
    struct MinimapView const* const map = &core->minimap.view;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct MinimapRotation turn;
    int from_x;
    int from_z;
    int dx = 0;
    int dy = 0;

    if( !map->valid || !player || !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return 0;
    from_x = (int)player->draw_position.x;
    from_z = (int)player->draw_position.z;
    GameWorld_DeckToRootPosition(core->world, player->view_placement.view_id, &from_x, &from_z);
    if( llabs((int64_t)x - from_x) > 1 << 20 || llabs((int64_t)z - from_z) > 1 << 20 )
        return 0;
    turn.sin = ToriDraw_Sin(MinimapView_Yaw(map));
    turn.cos = ToriDraw_Cos(MinimapView_Yaw(map));
    if( !MinimapView_PlaceDot(&turn, x - from_x, z - from_z, 0, 0, &dx, &dy) )
        return 0;
    *out_x = map->x + map->w / 2 + dx;
    *out_y = map->y + map->h / 2 + dy;
    return *out_x >= map->x && *out_x < map->x + map->w && *out_y >= map->y &&
           *out_y < map->y + map->h;
}

/* NULL: it is not open. */
static struct RS_WorldMapState*
get_open_world_map(struct GameCore* core)
{
    struct RS_WorldMapState* const map = core->cs2->worldmap;

    return map && core->entries.world_map && RS_WorldMap_IsLoaded(map) &&
                   RS_WorldMap_CurrentArea(map)
               ? map
               : NULL;
}

static int
worldmap_bounds(
    void* core,
    struct ToriRS_Rect* out)
{
    struct UITreeEmitDesc const* const shown = ((struct GameCore*)core)->entries.world_map;

    if( !get_open_world_map(core) )
        return 0;
    *out = (struct ToriRS_Rect){ shown->x, shown->y, shown->w, shown->h };
    return 1;
}

static int
worldmap_project(
    void* core,
    int tile_x,
    int tile_z,
    int level,
    int* out_x,
    int* out_y)
{
    struct UITreeEmitDesc const* const shown = ((struct GameCore*)core)->entries.world_map;
    struct RS_WorldMapState* const map = get_open_world_map(core);
    int from_x;
    int from_y;
    int map_x;
    int map_y;
    int scale;
    int square;
    int64_t x;
    int64_t y;

    if( !map || !ToriRS_WorldMapArea_Position(
                    RS_WorldMap_CurrentArea(map), level, tile_x, tile_z, &map_x, &map_y) )
        return 0;
    RS_WorldMap_DisplayPosition(map, &from_x, &from_y);
    if( from_x < 0 || from_y < 0 )
        return 0;
    scale = RS_WorldMap_ZoomScaleFp(map);
    square = 64 * (scale > 0 ? scale : RS_WORLDMAP_ZOOM_SCALE_ONE) / RS_WORLDMAP_ZOOM_SCALE_ONE;
    square = square > 0 ? square : 1; /* the pixels of 64 tiles */
    x = shown->x + shown->w / 2 + ((int64_t)(map_x - from_x) * 2 + 1) * square / 128;
    y = shown->y + shown->h / 2 - ((int64_t)(map_y - from_y) * 2 + 1) * square / 128;
    if( x < INT_MIN || x > INT_MAX || y < INT_MIN || y > INT_MAX )
        return 0;
    *out_x = (int)x;
    *out_y = (int)y;
    return 1;
}

static int
worldmap_jump(
    void* core,
    int tile_x,
    int tile_z,
    int level)
{
    struct RS_WorldMapState* const map = get_open_world_map(core);
    int const coord = ToriRS_WorldMapPackCoord(level, tile_x, tile_z);
    int x;
    int y;

    if( !map )
        return TORIRS_RESULT_UNSUPPORTED;
    if( !RS_WorldMap_SourceToDisplay(map, coord, &x, &y) )
        return TORIRS_RESULT_NOT_FOUND;
    RS_WorldMap_JumpToSourceCoord(map, coord, false);
    return TORIRS_RESULT_OK;
}

/* ---- into the picture ---- */

/* The marks behind their tiles in the Painter's list, which is made. */
static void
place_ground_marks(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    int deck = 0;
    int count = 0;

    ToriMem_Free(ToriMem_Plugins(), p->visible_marks);
    p->visible_marks = NULL;
    if( p->ground_mark_count == 0 )
        return;
    p->visible_marks =
        ToriMem_Calloc(ToriMem_Plugins(), (size_t)p->ground_mark_count, sizeof(*p->visible_marks));
    assert(p->visible_marks);
    for( int i = 0; i < core->world_paint_order->command_count; i++ )
    {
        struct PaintersElementCommand const* const c = &core->world_paint_order->commands[i];

        deck += (c->_bf_kind == PNTR_CMD_BEGIN_WORLD) - (c->_bf_kind == PNTR_CMD_END_WORLD);
        if( deck > 0 ||
            (c->_bf_kind != PNTR_CMD_TERRAIN && c->_bf_kind != PNTR_CMD_TERRAIN_PICK_ONLY) )
            continue;
        for( int m = 0; m < p->ground_mark_count && count < p->ground_mark_count; m++ )
            if( p->ground_marks[m].x == (int)c->_terrain._bf_terrain_x &&
                p->ground_marks[m].z == (int)c->_terrain._bf_terrain_z &&
                p->ground_marks[m].level == (int)c->_terrain._bf_terrain_y &&
                p->ground_marks[m].item_count > 0 )
                p->visible_marks[count++] = (struct PictureGroundMark){
                    .after_command = i,
                    .draw_entry = { .kind = UITREE_EMIT_ENTITY_OVERLAY,
                                   .entity_overlay_source = UITREE_EMIT_OVERLAY_ENTITY,
                                   .node_index = -1,
                                   .component_id = -1,
                                   .entity_overlays =
                                        p->drawn_on_ground.items + p->ground_marks[m].first_item,
                                   .entity_overlay_count = p->ground_marks[m].item_count,
                                   .clip = { view->x, view->y, view->w, view->h } },
                };
    }
    core->picture.ground_marks = p->visible_marks;
    core->picture.ground_mark_count = count;
}

static struct ToriRS_WorldOverlayVertex*
add_flat_quad(
    struct ToriRS_WorldOverlayVertex* out,
    float x0,
    float x1,
    float z0,
    float z1,
    float y,
    uint32_t argb)
{
    float const xs[6] = { x0, x1, x1, x0, x1, x0 };
    float const zs[6] = { z0, z0, z1, z0, z1, z1 };

    for( int i = 0; i < 6; i++ )
        *out++ = (struct ToriRS_WorldOverlayVertex){ xs[i], y, zs[i], argb };
    return out;
}

/* The border as four strips on the ground, each about so many pixels wide where it is, and past the
 * corners by half of that, so that they close. */
static struct ToriRS_WorldOverlayVertex*
add_border(
    struct ToriRS_WorldOverlayVertex* out,
    struct GameCore const* core,
    struct PluginGroundMark const* mark,
    float y)
{
    float const x = (float)mark->x * 128;
    float const z = (float)mark->z * 128;
    double const far =
        hypot(x + 64 - core->picture.v3_frame.cam_x, z + 64 - core->picture.v3_frame.cam_z);
    float const half = (float)(fmax(1.5, far / 760.0) * mark->line_width);

    out = add_flat_quad(out, x - half, x + 128 + half, z - half, z + half, y, mark->line_colour);
    out = add_flat_quad(
        out, x + 128 - half, x + 128 + half, z - half, z + 128 + half, y, mark->line_colour);
    out = add_flat_quad(
        out, x - half, x + 128 + half, z + 128 - half, z + 128 + half, y, mark->line_colour);
    return add_flat_quad(out, x - half, x + half, z - half, z + 128 + half, y, mark->line_colour);
}

static void
build_mark_triangles(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;
    struct ToriRS_WorldOverlayVertex* at;
    int lines;

    ToriMem_Free(ToriMem_Plugins(), p->mark_triangles);
    p->mark_triangles = NULL;
    if( p->ground_mark_count == 0 )
        return;
    p->mark_triangles = at = ToriMem_Alloc(
        ToriMem_Plugins(), (size_t)p->ground_mark_count * 5 * 6 * sizeof(*p->mark_triangles));
    assert(at);
    for( int i = 0; i < p->ground_mark_count; i++ )
        if( p->ground_marks[i].fill_colour )
            at = add_flat_quad(
                at,
                (float)p->ground_marks[i].x * 128,
                (float)p->ground_marks[i].x * 128 + 128,
                (float)p->ground_marks[i].z * 128,
                (float)p->ground_marks[i].z * 128 + 128,
                (float)(p->ground_marks[i].y - MARK_HEIGHT),
                p->ground_marks[i].fill_colour);
    lines = (int)(at - p->mark_triangles);
    for( int i = 0; i < p->ground_mark_count; i++ )
        if( p->ground_marks[i].line_width > 0 )
            at = add_border(
                at, core, &p->ground_marks[i], (float)(p->ground_marks[i].y - MARK_HEIGHT));
    ToriRS_FrameSetWorldOverlay(
        &core->picture.v3_frame, p->mark_triangles, (int)(at - p->mark_triangles), lines);
}

void
GameCore_PaintPluginsOverWorld(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;

    if( !p )
        return;
    p->drawn_over_world.count = p->drawn_on_ground.count = p->ground_mark_count = 0;
    PluginHost_DrawWorld(p->host, core->config.canvas_width, core->config.canvas_height);
    for( int i = 0; i < p->drawn_over_world.count; i++ )
        Overlays_AddPluginItem(&core->overlays, &p->drawn_over_world.items[i]);
    if( core->features.renderer.has_depth_test )
    {
        if( p->ground_mark_count > 0 || p->mark_triangles )
            build_mark_triangles(core);
        return;
    }
    place_ground_marks(core);
}

void
GameCore_PaintPluginsOverInterface(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;

    if( !p || !p->over_all_entry )
        return;
    p->drawn_over_all.count = 0;
    PluginHost_DrawCanvas(p->host, core->config.canvas_width, core->config.canvas_height);
    p->over_all_entry->entity_overlays = p->drawn_over_all.items;
    p->over_all_entry->entity_overlay_count = p->drawn_over_all.count;
}

int
GameCore_AnswerTreePluginsRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    if( !core->plugins )
        return 0;
    /* v3 has no entry for none. */
    if( !core->plugins->drawn_over_all.items )
        (void)PluginDrawing_AddItem(
            &core->plugins->drawn_over_all, &(struct UITreeEntityOverlay){ 0 });
    *request->u.get_entity_overlays.out_items = core->plugins->drawn_over_all.items;
    *request->u.get_entity_overlays.out_clip_x = 0;
    *request->u.get_entity_overlays.out_clip_y = 0;
    *request->u.get_entity_overlays.out_clip_w = core->config.canvas_width;
    *request->u.get_entity_overlays.out_clip_h = core->config.canvas_height;
    return 1;
}

void
GameCore_BindPluginEntries(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    struct Plugins* const p = core->plugins;

    if( !p )
        return;
    p->over_all_entry = NULL;
    for( int i = 0; list && i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_ENTITY_OVERLAY &&
            list->cmds[i].entity_overlay_source == UITREE_EMIT_OVERLAY_CANVAS )
            p->over_all_entry = &list->cmds[i];
}

bool
GameCore_GetPluginSpritePixels(
    struct GameCore const* core,
    int id,
    uint32_t const** argb,
    int* width,
    int* height)
{
    union SceneData const* const data = Scene_GetAsset(core->scene, id);
    struct ToriDraw_Sprite const* const sprite = data ? data->sprite.frames[0] : NULL;

    if( !sprite || !sprite->pixels_argb )
        return false;
    *argb = sprite->pixels_argb;
    *width = sprite->width;
    *height = sprite->height;
    return true;
}

void
PluginExec_Draw(struct ToriRS_PluginEngine* t)
{
    t->project = project_above_ground;
    t->draw_select_canvas = select_canvas;
    t->draw_line = draw_line;
    t->draw_rect = draw_rect;
    t->draw_polygon = draw_polygon;
    t->draw_text = draw_text;
    t->text_width = text_width;
    t->text_height = text_height;
    t->draw_image = draw_image;
    t->image_publish = image_publish;
    t->image_publish_argb = image_publish_argb;
    t->image_publish_fit = image_publish_fit;
    t->image_read = image_read;
    t->image_release = image_release;
    t->obj_image = obj_image;
    t->sprite_pixels = sprite_pixels;
    t->draw_tile = draw_tile;
    t->draw_hull = draw_hull;
    t->element_height = element_height;
    t->minimap_bounds = minimap_bounds;
    t->minimap_project = minimap_project;
    t->worldmap_bounds = worldmap_bounds;
    t->worldmap_project = worldmap_project;
    t->worldmap_jump = worldmap_jump;
}
