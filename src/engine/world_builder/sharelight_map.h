#ifndef SHARELIGHT_MAP_H
#define SHARELIGHT_MAP_H

#include "zonelight/zone_light_task.h"

#include <stdbool.h>
#include <stdint.h>

struct SharelightMapElement
{
    int32_t element_idx;
    uint8_t size_x;
    uint8_t size_z;

    /* LocType ambient/contrast, carried from the build pass to the lighting
     * pass. Signed and 16-bit wide because both are: ambient is a signed byte
     * (-128..127) and contrast is a signed byte pre-scaled by 25 on dat2
     * (-3200..3175). These were `uint8_t`, which turned cache.osrs230's ~1,300
     * negative-ambient locs into +230-ish and truncated every contrast above
     * 255 — the model then lit at ambient 64+230 and rendered flat white. */
    int16_t light_ambient;
    int16_t light_attenuation;
    /* Its WorldBuildPlacement. */
    int32_t placement;
    /* Which light of its zone's list it is, or of the ones that join nobody
     * (world_zone_light.u.c). */
    int32_t listed;
};

struct SharelightMap
{
    /* Every placement that is lit, in the order they were placed. */
    struct SharelightMapElement* pool;
    int pool_count;
    int pool_capacity;
    /* The sharelight placements by the zone they are anchored in, once all are
     * placed; the others; and what lights them. */
    struct ZoneLights** zones;
    int zone_count;
    struct ZoneLight* alone;
    struct ZoneLightTask task;
};

struct SharelightMap*
sharelight_map_new(void);

/* Accepts NULL. */
void
sharelight_map_free(struct SharelightMap* map);

/* Returns its place in the pool. */
int
sharelight_map_push(
    struct SharelightMap* map,
    struct SharelightMapElement element);

#endif
