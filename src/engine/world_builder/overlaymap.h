#ifndef OVERLAYMAP_H
#define OVERLAYMAP_H

#include <stdbool.h>
#include <stdint.h>

struct OverlaymapTile
{
    bool active;
    uint32_t minimap_rgb_color;
    uint32_t rgb_color;
    int32_t secondary_rgb_color;
    int16_t texture_id;
    uint16_t texture_avg_hsl16;
};

/*
 * A build's overlay per tile: the flotype id, nothing else. Every colour the
 * terrain pass needs is the flotype's own and the texture's average, so it is
 * resolved from the id where it is read (world_terrain_overlay_resolve), into
 * a struct OverlaymapTile -- 2 bytes a cell held for the build instead of 20.
 */
struct Overlaymap
{
    /* Flotype id + 1; 0 = no overlay. */
    uint16_t* ids;
    /* What an overlay came to, by its id, for a builder that makes meshes when it has no
     * records to read (overlaymap_keep). */
    struct OverlaymapTile* kept;
    int kept_count;
    int width;
    int height;
    int levels;
};

struct Overlaymap*
overlaymap_new(
    int width,
    int height,
    int levels);

void
overlaymap_free(struct Overlaymap* overlaymap);

/* The tile's overlay flotype. */
void
overlaymap_set_overlay(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level,
    int overlay_id);

/* Back to no overlay, as a fresh map holds. */
void
overlaymap_clear(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level);

/* The tile's overlay flotype id, or -1. */
int
overlaymap_overlay(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level);

/* Overlay `overlay_id` resolves to `tile` from now on. */
void
overlaymap_keep(
    struct Overlaymap* overlaymap,
    int overlay_id,
    struct OverlaymapTile const* tile);

/* What was kept of it, or NULL. */
struct OverlaymapTile const*
overlaymap_kept(
    struct Overlaymap const* overlaymap,
    int overlay_id);

/* The values an overlay tile resolves to with no overlay. */
void
overlaymap_tile_init(struct OverlaymapTile* tile);

#endif