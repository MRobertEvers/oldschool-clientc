#include "dat2_worldmap.h"
#include "../rscache_alloc.h"

#include "../forms/misc/worldmap_forms.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"

#include <assert.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct RSCache_WorldMapIconsForm*
worldmap_icons_form(const struct RSCache* cache)
{
    const struct RSCache_WorldMapIconsForm* form = RSCache_ProfileRev(cache)->misc.worldmap_icons;
    assert(form);
    return form;
}

void
RSCache_WorldMapAreaDecodeIconsInplaceProfile(
    const struct RSCache* cache,
    struct RSCache_WorldMapArea* entry,
    const void* data,
    int data_size)
{
    const struct RSCache_WorldMapIconsForm* form = worldmap_icons_form(cache);
    struct RSCache_Buffer buffer;

    assert(entry);
    assert(data_size >= 0);
    /* An empty record is a real cache state: no regions and no icons. */
    if( data_size == 0 )
        return;
    assert(data);

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    form->decode(entry, &buffer);
}

uint32_t
RSCache_WorldMapAreaEncodeIconsProfile(
    const struct RSCache* cache,
    const struct RSCache_WorldMapArea* entry,
    uint8_t* out,
    uint32_t out_capacity)
{
    const struct RSCache_WorldMapIconsForm* form = worldmap_icons_form(cache);
    struct RSCache_Buffer buffer;

    assert(entry);
    assert(out);
    assert(out_capacity >= RSCache_WorldMapAreaEncodeIconsBound(entry));

    RSCache_BufferInit(&buffer, out, out_capacity);
    form->encode(entry, &buffer);
    return buffer.position;
}

static bool
rscache_worldmap_section_decode(
    struct RSCache_Buffer* buffer,
    struct RSCache_WorldMapSection* out)
{
    int type = RSCache_BufferG1(buffer);

    memset(out, 0, sizeof(*out));
    out->type = type;

    switch( type )
    {
    case RSCACHE_WORLDMAP_SECTION_REGION_RANGE:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->src_region_x_end = RSCache_BufferG2_12(buffer);
        out->src_region_y_end = RSCache_BufferG2_12(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        out->dst_region_x_end = RSCache_BufferG2_12(buffer);
        out->dst_region_y_end = RSCache_BufferG2_12(buffer);
        return true;

    case RSCACHE_WORLDMAP_SECTION_REGION:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        return true;

    case RSCACHE_WORLDMAP_SECTION_CHUNK_RANGE:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_chunk_x_low = RSCache_BufferG1(buffer);
        out->src_chunk_x_high = RSCache_BufferG1(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->src_chunk_y_low = RSCache_BufferG1(buffer);
        out->src_chunk_y_high = RSCache_BufferG1(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_chunk_x_low = RSCache_BufferG1(buffer);
        out->dst_chunk_x_high = RSCache_BufferG1(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        out->dst_chunk_y_low = RSCache_BufferG1(buffer);
        out->dst_chunk_y_high = RSCache_BufferG1(buffer);
        return true;

    case RSCACHE_WORLDMAP_SECTION_CHUNK:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_chunk_x_low = RSCache_BufferG1(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->src_chunk_y_low = RSCache_BufferG1(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_chunk_x_low = RSCache_BufferG1(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        out->dst_chunk_y_low = RSCache_BufferG1(buffer);
        return true;

    default:
        printf("RSCache_WorldMapAreaDecodeInplace: unknown section type %d\n", type);
        return false;
    }
}

bool
RSCache_WorldMapAreaDecodeInplace(
    struct RSCache_WorldMapArea* entry,
    int area_id,
    const void* data,
    int data_size)
{
    struct RSCache_Buffer buffer;
    int section_count;

    assert(entry);
    assert(data_size >= 0);
    /* An empty record is a real cache state (a file with nothing in it), not
     * a caller's mistake: there is no area in it. */
    if( data_size == 0 )
        return false;
    assert(data);

    memset(entry, 0, sizeof(*entry));
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);

    entry->id = area_id;
    entry->internal_name = RSCache_BufferGjstr(&buffer);
    entry->external_name = RSCache_BufferGjstr(&buffer);
    entry->origin = RSCache_BufferG4_1234(&buffer);
    entry->unknown_int = RSCache_BufferG4_1234(&buffer); /* unused by the client; kept to re-encode */
    entry->background_colour = RSCache_BufferG4_1234(&buffer);
    entry->unknown_byte = RSCache_BufferG1(&buffer);
    entry->is_main = RSCache_BufferG1(&buffer) == 1;
    entry->zoom = RSCache_BufferG1(&buffer);

    section_count = RSCache_BufferG1(&buffer);
    if( section_count <= 0 )
        return true;

    entry->sections = RSCACHE_CALLOC((size_t)section_count, sizeof(*entry->sections));
    assert(entry->sections);

    for( int i = 0; i < section_count; i++ )
    {
        if( !rscache_worldmap_section_decode(&buffer, &entry->sections[i]) )
            return false;
        entry->section_count++;
    }
    return true;
}


void
RSCache_WorldMapAreaFreeInplace(struct RSCache_WorldMapArea* entry)
{
    if( !entry )
        return;
    RSCACHE_FREE(entry->internal_name);
    RSCACHE_FREE(entry->external_name);
    RSCACHE_FREE(entry->regions);
    RSCACHE_FREE(entry->sections);
    RSCACHE_FREE(entry->icons);
    memset(entry, 0, sizeof(*entry));
}

/* ---- encode -------------------------------------------------------------- */

static bool
rscache_worldmap_section_encode(
    struct RSCache_Buffer* buffer,
    const struct RSCache_WorldMapSection* section)
{
    RSCache_BufferP1(buffer, section->type);
    switch( section->type )
    {
    case RSCACHE_WORLDMAP_SECTION_REGION_RANGE:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP2_12(buffer, section->src_region_x_end);
        RSCache_BufferP2_12(buffer, section->src_region_y_end);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        RSCache_BufferP2_12(buffer, section->dst_region_x_end);
        RSCache_BufferP2_12(buffer, section->dst_region_y_end);
        return true;
    case RSCACHE_WORLDMAP_SECTION_REGION:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        return true;
    case RSCACHE_WORLDMAP_SECTION_CHUNK_RANGE:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP1(buffer, section->src_chunk_x_low);
        RSCache_BufferP1(buffer, section->src_chunk_x_high);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP1(buffer, section->src_chunk_y_low);
        RSCache_BufferP1(buffer, section->src_chunk_y_high);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP1(buffer, section->dst_chunk_x_low);
        RSCache_BufferP1(buffer, section->dst_chunk_x_high);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        RSCache_BufferP1(buffer, section->dst_chunk_y_low);
        RSCache_BufferP1(buffer, section->dst_chunk_y_high);
        return true;
    case RSCACHE_WORLDMAP_SECTION_CHUNK:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP1(buffer, section->src_chunk_x_low);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP1(buffer, section->src_chunk_y_low);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP1(buffer, section->dst_chunk_x_low);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        RSCache_BufferP1(buffer, section->dst_chunk_y_low);
        return true;
    default:
        return false;
    }
}

uint32_t
RSCache_WorldMapAreaEncodeBound(const struct RSCache_WorldMapArea* entry)
{
    assert(entry);
    uint32_t bound = 32;
    bound += (uint32_t)(entry->internal_name ? strlen(entry->internal_name) : 0) + 1;
    bound += (uint32_t)(entry->external_name ? strlen(entry->external_name) : 0) + 1;
    /* The widest section is CHUNK_RANGE at 21 bytes including its type byte. */
    bound += (uint32_t)entry->section_count * 24u;
    return bound;
}

uint32_t
RSCache_WorldMapAreaEncode(
    const struct RSCache_WorldMapArea* entry,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(entry);
    assert(out);
    assert(out_capacity >= RSCache_WorldMapAreaEncodeBound(entry));

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    RSCache_BufferPjstr(
        &buffer, entry->internal_name ? entry->internal_name : "");
    RSCache_BufferPjstr(
        &buffer, entry->external_name ? entry->external_name : "");
    RSCache_BufferP4_1234(&buffer, entry->origin);
    RSCache_BufferP4_1234(&buffer, entry->unknown_int);
    RSCache_BufferP4_1234(&buffer, entry->background_colour);
    RSCache_BufferP1(&buffer, entry->unknown_byte);
    RSCache_BufferP1(&buffer, entry->is_main ? 1 : 0);
    RSCache_BufferP1(&buffer, entry->zoom);

    RSCache_BufferP1(&buffer, entry->section_count);
    for( int i = 0; i < entry->section_count; i++ )
    {
        if( !rscache_worldmap_section_encode(&buffer, &entry->sections[i]) )
            return 0;
    }
    return buffer.position;
}

uint32_t
RSCache_WorldMapAreaEncodeIconsBound(const struct RSCache_WorldMapArea* entry)
{
    assert(entry);
    /* Per region: 15 fixed bytes plus two BigSmarts at 4 each. Per icon: a
     * BigSmart, a coord and a flag. */
    return 8u + (uint32_t)entry->region_count * 24u + (uint32_t)entry->icon_count * 10u;
}

