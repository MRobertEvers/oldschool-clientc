#include "worldstream/zone_owners.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

static struct ZoneOwnersRegion*
row_of(
    struct ZoneOwners* owners,
    void const* region)
{
    assert(owners);
    assert(region);
    for( int i = 0; i < ZONE_OWNERS_REGIONS_MAX; i++ )
        if( owners->regions[i].region == region )
            return &owners->regions[i];
    assert(0 && "no such region");
    return NULL;
}

/* The place of place `place` of `from` in the window of `to`, or -1. */
static int
same_place(
    struct ZoneOwnersRegion const* to,
    struct ZoneOwnersRegion const* from,
    int place)
{
    int const x = from->window.base_x + place % from->window.side - to->window.base_x;
    int const z = from->window.base_z + place / from->window.side - to->window.base_z;

    return x < 0 || z < 0 || x >= to->window.side || z >= to->window.side ? -1 : x + z * to->window.side;
}

/* The next row after `after` (NULL: the first) but `from` that names the same zone as place
 * `place` of `from`, and `*at`, where. */
static struct ZoneOwnersRegion*
another(
    struct ZoneOwners* owners,
    struct ZoneOwnersRegion const* from,
    int place,
    struct ZoneOwnersRegion* after,
    int* at)
{
    uint32_t const zone = owners->zone_at(from->region, place);
    struct ZoneOwnersRegion* const end = owners->regions + ZONE_OWNERS_REGIONS_MAX;

    if( zone == owners->none )
        return NULL;
    for( struct ZoneOwnersRegion* row = after ? after + 1 : owners->regions; row < end; row++ )
    {
        if( !row->region || row == from )
            continue;
        *at = same_place(row, from, place);
        if( *at >= 0 && owners->zone_at(row->region, *at) == zone )
            return row;
    }
    return NULL;
}

void
ZoneOwners_Add(
    struct ZoneOwners* owners,
    void* region,
    struct WorldStreamWindow window,
    uint8_t* owns)
{
    assert(owners);
    assert(owners->zone_at);
    assert(region);
    assert(owns);
    for( int i = 0; i < ZONE_OWNERS_REGIONS_MAX; i++ )
        if( !owners->regions[i].region )
        {
            owners->regions[i] = (struct ZoneOwnersRegion){ region, window, owns, false };
            return;
        }
    assert(0 && "more regions than there may be");
}

void
ZoneOwners_Remove(
    struct ZoneOwners* owners,
    void* region)
{
    struct ZoneOwnersRegion* const row = row_of(owners, region);

    memset(row, 0, sizeof(*row));
}

void
ZoneOwners_Own(
    struct ZoneOwners* owners,
    void* region,
    int place)
{
    struct ZoneOwnersRegion* const row = row_of(owners, region);
    struct ZoneOwnersRegion* other = NULL;
    int at;

    while( (other = another(owners, row, place, other, &at)) )
        assert(!other->owns[at] && "a zone of the scene has two owners");
    row->owns[place] = 1;
}

void
ZoneOwners_Begin(
    struct ZoneOwners* owners,
    void* region,
    int place)
{
    struct ZoneOwnersRegion* const row = row_of(owners, region);
    struct ZoneOwnersRegion* other = NULL;
    int at;

    row->owns[place] = 0;
    /* One that took it over, or that it was taken over from and that is not all freed. */
    while( (other = another(owners, row, place, other, &at)) )
        other->owns[at] = 0;
}

bool
ZoneOwners_LetGo(
    struct ZoneOwners* owners,
    void* region,
    int place)
{
    struct ZoneOwnersRegion* const row = row_of(owners, region);
    struct ZoneOwnersRegion* other = NULL;
    int at;

    row->going = true;
    if( !row->owns[place] )
        return false;
    row->owns[place] = 0;
    /* It was never read. */
    if( owners->zone_at(region, place) == owners->none )
        return false;
    do
        other = another(owners, row, place, other, &at);
    while( other && other->going );
    if( !other )
        return true;
    assert(!other->owns[at] && "a zone of the scene has two owners");
    other->owns[at] = 1;
    return false;
}
