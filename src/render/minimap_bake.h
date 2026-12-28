#ifndef RENDER_MINIMAP_BAKE_H
#define RENDER_MINIMAP_BAKE_H

/* The minimap's pixels: world/map/minimap holds what each tile is (colours,
 * shape, wall lines), this turns it into ARGB for the renderer. */

#include "world/map/minimap.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * Plot one loc's mapscene icon into a baked minimap (reference drawDetail +
 * Pix8.plotSprite).
 *
 * Three coordinate conventions meet here, which is the whole difficulty:
 *
 *   - the bake places tile (x, z)'s top-left at (x*4, (height - z)*4), because
 *     minimap y grows SOUTH while scene z grows north.
 *   - a loc extends north over `loc_l` tiles, so its footprint's TOP pixel row
 *     is (height - z - (loc_l - 1))*4, not (height - z)*4. Getting this wrong
 *     puts a multi-tile icon one or more tiles south of its building.
 *   - the icon is centred in the loc_w x loc_l footprint (reference
 *     offsetX/offsetY) and then shifted by its own crop origin, because a
 *     cache sprite is stored cropped to its ink with the offset recorded.
 *
 * Fully clipped on both axes, and source pixels with zero alpha are skipped --
 * palette index 0 in the cache's Pix8, which is transparent rather than black.
 *
 * Takes the sprite as plain arrays so this stays a leaf: the mapscene atlas
 * lives in the scene, and the caller is what knows how to reach into it.
 */
/**
 * Whether one loc's mapscene icon belongs on the minimap being baked at
 * `bake_level` (reference drawDetail's mapscene pass).
 *
 * Two ways in, and the second is the whole reason this is not `icon_level ==
 * bake_level`:
 *
 *   - the icon's own level draws, UNLESS its tile is a hole onto the level
 *     below. A tile marked VisBelow shows the floor underneath, and the bake
 *     composes that floor's colours there; leaving the icon on top plants a
 *     building's marker in the middle of the storey below it.
 *   - an icon one level UP draws where that upper tile is VisBelow -- a
 *     balcony or an overhang, whose floor is what you are looking at from
 *     here. This is the case that makes a first-floor landmark visible from
 *     the ground, and dropping it is a minimap that goes blank the moment you
 *     step under anything.
 *
 * FORCE_HIGH_DETAIL joins VisBelow on the first arm only. It marks a tile the
 * bake always draws at full detail, which the composition already treats as
 * showing something other than this level's plain floor.
 *
 * Flags may be absent: a world whose terrain has not been decoded yet has no
 * holes and no overhangs, so only the icon's own level draws. Out-of-scene
 * coordinates draw nothing -- a loc whose anchor is off the edge has no tile
 * to test and no pixels to cover.
 *
 * Plain arrays, so this stays a leaf: the icons themselves are gathered on the
 * World at scene build, and the atlas they index lives in the scene.
 */
bool
minimap_mapscene_draws_at_level(
    uint8_t const* tile_flags,
    int scene_size,
    int level_count,
    int bake_level,
    int icon_level,
    int icon_x,
    int icon_z);

void
minimap_plot_mapscene(
    uint32_t* destination,
    int destination_w,
    int destination_h,
    uint32_t const* sprite_argb,
    int sprite_w,
    int sprite_h,
    int sprite_crop_x,
    int sprite_crop_y,
    int tile_x,
    int tile_z,
    int map_height,
    int loc_w,
    int loc_l);

/** minimap_plot_mapscene, writing only inside [clip_x0, clip_x1) x
 * [clip_y0, clip_y1) -- how a one-tile redraw puts back the icons over that
 * tile without touching its neighbours. */
void
minimap_plot_mapscene_clipped(
    uint32_t* destination,
    int destination_w,
    int destination_h,
    uint32_t const* sprite_argb,
    int sprite_w,
    int sprite_h,
    int sprite_crop_x,
    int sprite_crop_y,
    int tile_x,
    int tile_z,
    int map_height,
    int loc_w,
    int loc_l,
    int clip_x0,
    int clip_y0,
    int clip_x1,
    int clip_y1);

/** Returns a malloc'd (width*4 x height*4) ARGB buffer of the whole map for one
 * level; caller owns. tile_flags is the per-level land-settings plane
 * (World.tile_flags, indexed x + z*width + level*width*height) used for the
 * reference VisBelow composition; NULL bakes the level plainly. */
uint32_t*
minimap_bake_argb(
    struct Minimap* minimap,
    int level,
    uint8_t const* tile_flags,
    int* out_width,
    int* out_height);

/** The same buffer with nothing on it: minimap_bake_argb's image once every tile was
 * drawn into it (minimap_bake_redraw_tile). */
uint32_t*
minimap_bake_blank(struct Minimap const* minimap);

/** Redraw tile (sx, sz) of a level already baked into `pixels` (pw x ph, as
 * minimap_bake_argb made it), from the tile as it is now: its 4x4 pixels come
 * out exactly as a full bake would draw them, before the mapscene icons (the
 * caller re-plots those over the tile, clipped to it). How a door's line
 * moves without rebaking the map. */
void
minimap_bake_redraw_tile(
    struct Minimap* minimap,
    uint32_t* pixels,
    int pw,
    int ph,
    int level,
    uint8_t const* tile_flags,
    int sx,
    int sz);

/** Map-texture pivot for the camera position (matches minimap_bake_argb tile layout). */
void
minimap_compute_camera_src_anchor(
    int camera_world_x,
    int camera_world_z,
    int sprite_w,
    int sprite_h,
    int map_tile_w,
    int map_tile_h,
    int* out_src_anchor_x,
    int* out_src_anchor_y);

#endif
