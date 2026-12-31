#include "zonelight/zone_lights.h"

#include <assert.h>
#include <string.h>

_Static_assert(
    sizeof(struct ZoneLight) == 20,
    "a light is 20 bytes");

size_t
ZoneLights_Bytes(int count)
{
    assert(count >= 0);
    assert(count <= UINT16_MAX);
    return sizeof(struct ZoneLights) + (size_t)count * sizeof(struct ZoneLight);
}

static int
light_row(struct ZoneLight const* light)
{
    return light->tile >> 3;
}

struct ZoneLights*
ZoneLights_Write(
    void* block,
    int zone_x,
    int zone_z,
    struct ZoneLight const* lights,
    int count)
{
    struct ZoneLights* list = block;
    int at[ZONE_LIGHTS_LEVELS * ZONE_LIGHTS_TILES * ZONE_LIGHTS_TILES + 1] = { 0 };

    assert(block);
    assert(lights || count == 0);
    assert(count >= 0);
    assert(count <= UINT16_MAX);
    memset(list, 0, sizeof(*list));
    list->zone_x = zone_x;
    list->zone_z = zone_z;
    list->count = count;
    for( int i = 0; i < count; i++ )
    {
        assert(lights[i].size_x <= ZONE_LIGHTS_MAX_FOOTPRINT);
        assert(lights[i].size_z <= ZONE_LIGHTS_MAX_FOOTPRINT);
        if( lights[i].size_x > list->reach_x )
            list->reach_x = lights[i].size_x;
        if( lights[i].size_z > list->reach_z )
            list->reach_z = lights[i].size_z;
        at[lights[i].tile + 1]++;
        list->row_first[light_row(&lights[i]) + 1]++;
    }
    for( int r = 0; r < ZONE_LIGHTS_LEVELS * ZONE_LIGHTS_TILES; r++ )
        list->row_first[r + 1] += list->row_first[r];
    for( int t = 0; t < ZONE_LIGHTS_LEVELS * ZONE_LIGHTS_TILES * ZONE_LIGHTS_TILES; t++ )
        at[t + 1] += at[t];
    for( int i = 0; i < count; i++ )
        list->lights[at[lights[i].tile]++] = lights[i];
    return list;
}

struct ZoneLightsAround
ZoneLightsAround_Make(
    struct ZoneLights const* const* lists,
    int zone_x,
    int zone_z,
    int size_x,
    int size_z)
{
    struct ZoneLightsAround around = { zone_x, zone_z, size_x, size_z, lists, 0, 0 };

    assert(lists);
    assert(size_x > 0);
    assert(size_z > 0);
    for( int i = 0; i < size_x * size_z; i++ )
    {
        if( !lists[i] )
            continue;
        assert(lists[i]->zone_x == zone_x + i % size_x);
        assert(lists[i]->zone_z == zone_z + i / size_x);
        if( lists[i]->reach_x > around.reach_x )
            around.reach_x = lists[i]->reach_x;
        if( lists[i]->reach_z > around.reach_z )
            around.reach_z = lists[i]->reach_z;
    }
    return around;
}

int
ZoneLights_ReachZones(int footprint)
{
    assert(footprint >= 0);
    assert(footprint <= ZONE_LIGHTS_MAX_FOOTPRINT);
    /* From the zone's last tile to the far edge, one past the footprint. */
    return (ZONE_LIGHTS_TILES - 1 + (footprint > 1 ? footprint : 1)) / ZONE_LIGHTS_TILES;
}

/* Does the gather of a size_x x size_z placement cover the tile dx, dz tiles
 * and dlevel levels from its anchor. */
static bool
gather_covers(
    int size_x,
    int size_z,
    int dx,
    int dz,
    int dlevel)
{
    if( dx > size_x || dz > size_z || dz < -1 )
        return false;
    if( dlevel == 0 )
        return dx >= 0 && (dx == size_x || dz == size_z);
    return dlevel == 1 && dx >= -1;
}

static int
floor_zone(int tile)
{
    return tile >> 3;
}

int
ZoneLights_Joins(
    struct ZoneLightsAround const* around,
    struct ZoneLights const* list,
    int index,
    struct ZoneLightJoin* out,
    int cap)
{
    struct ZoneLight const* light;
    int x;
    int z;
    int level;
    int x0;
    int z0;
    int x1;
    int z1;
    int count = 0;

    assert(around);
    assert(around->lists);
    assert(list);
    assert(index >= 0);
    assert(index < list->count);
    assert(out || cap == 0);
    light = &list->lights[index];
    x = ZoneLights_X(list, light);
    z = ZoneLights_Z(list, light);
    level = ZoneLight_Level(light);
    /* The anchors that can join it: as far back as the widest gather comes
     * from, as far on as its own goes. */
    x0 = floor_zone(x - (around->reach_x > 1 ? around->reach_x : 1)) - around->zone_x;
    z0 = floor_zone(z - (around->reach_z > 1 ? around->reach_z : 1)) - around->zone_z;
    x1 = floor_zone(x + (light->size_x > 1 ? light->size_x : 1)) - around->zone_x;
    z1 = floor_zone(z + (light->size_z > 1 ? light->size_z : 1)) - around->zone_z;
    x0 = x0 < 0 ? 0 : x0;
    z0 = z0 < 0 ? 0 : z0;
    x1 = x1 >= around->size_x ? around->size_x - 1 : x1;
    z1 = z1 >= around->size_z ? around->size_z - 1 : z1;

    for( int zz = z0; zz <= z1; zz++ )
        for( int zx = x0; zx <= x1; zx++ )
        {
            struct ZoneLights const* there = around->lists[zx + zz * around->size_x];
            int first_z;
            int last_z;

            if( !there || there->count == 0 )
                continue;
            first_z = z - (there->reach_z > 1 ? there->reach_z : 1) - there->zone_z * 8;
            last_z = z + (light->size_z > 1 ? light->size_z : 1) - there->zone_z * 8;
            first_z = first_z < 0 ? 0 : first_z;
            last_z = last_z > 7 ? 7 : last_z;
            if( first_z > last_z )
                continue;
            for( int l = level > 0 ? level - 1 : 0; l <= level + 1 && l < ZONE_LIGHTS_LEVELS; l++ )
            {
                int const end = there->row_first[l * 8 + last_z + 1];

                for( int i = there->row_first[l * 8 + first_z]; i < end; i++ )
                {
                    struct ZoneLight const* other = &there->lights[i];
                    int const dx = ZoneLights_X(there, other) - x;
                    int const dz = ZoneLights_Z(there, other) - z;
                    int const times =
                        gather_covers(light->size_x, light->size_z, dx, dz, l - level) +
                        gather_covers(other->size_x, other->size_z, -dx, -dz, level - l);

                    if( times == 0 || other == light )
                        continue;
                    if( count < cap )
                        out[count] = (struct ZoneLightJoin){
                            .list = there,
                            .other = other,
                            .offset_x = dx * 128 + (other->size_x - light->size_x) * 64,
                            .offset_y = other->height - light->height,
                            .offset_z = dz * 128 + (other->size_z - light->size_z) * 64,
                            .times = (uint8_t)times,
                            .hides = l == level,
                        };
                    count++;
                }
            }
        }
    return count;
}
