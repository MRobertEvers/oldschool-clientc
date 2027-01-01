#include "game/rs_marked_tiles.h"

#include "3rd/ini/ini.h"
#include "game/rs_highlight.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_NAME "marked_tiles.ini"
#define SECTION_PREFIX "region_"

enum
{
    REGION_TILES = 64,
    REGIONS_MAX = 1 << 16, /* 256 x 256 */
    LINE_LONGEST = 48,
    HEAD_LONGEST = 512
};

/* RuneLite's number of a region. */
static int
find_region(int coord)
{
    return RS_HIGHLIGHT_COORD_X(coord) / REGION_TILES << 8 |
           RS_HIGHLIGHT_COORD_Z(coord) / REGION_TILES;
}

/* ---- the file ---- */

void
RS_MarkedTiles_SetFile(
    struct RS_MarkedTiles* marks,
    char const* preferences_file)
{
    char const* name;

    assert(marks);
    marks->file[0] = '\0';
    if( !preferences_file )
        return;
    name = preferences_file;
    for( char const* at = preferences_file; *at; at++ )
        if( *at == '/' || *at == '\\' )
            name = at + 1;
    assert((size_t)(name - preferences_file) + sizeof(FILE_NAME) <= sizeof(marks->file));
    snprintf(
        marks->file,
        sizeof(marks->file),
        "%.*s%s",
        (int)(name - preferences_file),
        preferences_file,
        FILE_NAME);
}

static void
free_loaded(struct RS_MarkedTiles* marks)
{
    ToriMem_Free(ToriMem_Process(), marks->loaded);
    marks->loaded = NULL;
    marks->loaded_count = 0;
}

void
RS_MarkedTiles_Cleanup(struct RS_MarkedTiles* marks)
{
    if( marks )
        free_loaded(marks);
}

/* -1: no region's section. */
static int
parse_region(char const* section)
{
    size_t const prefix = sizeof(SECTION_PREFIX) - 1;
    int region;

    if( strncmp(section, SECTION_PREFIX, prefix) != 0 )
        return -1;
    region = atoi(section + prefix);
    return region > 0 && region < REGIONS_MAX ? region : -1;
}

static bool
parse_mark(
    int region,
    char const* text,
    struct RS_MarkedTile* out)
{
    int x;
    int z;
    int level;

    if( sscanf(text, " %d , %d , %d , %d", &out->group, &x, &z, &level) != 4 || out->group < 0 ||
        out->group >= RS_HIGHLIGHT_GROUP_MAX || x < 0 || x >= REGION_TILES || z < 0 ||
        z >= REGION_TILES || level < 0 || level > 3 )
        return false;
    out->coord = RS_HIGHLIGHT_COORD(
        level, (region >> 8) * REGION_TILES + x, (region & 0xff) * REGION_TILES + z);
    return true;
}

void
RS_MarkedTiles_Decode(
    struct RS_MarkedTiles* marks,
    void const* data,
    int size)
{
    struct INIReader reader;
    struct INIElement element;
    int region = -1;

    assert(marks);
    assert(size >= 0);
    free_loaded(marks);
    if( size == 0 )
        return;
    assert(data);
    marks->loaded =
        ToriMem_Alloc(ToriMem_Process(), RS_HIGHLIGHT_SAVED_TILES_MAX * sizeof(*marks->loaded));
    assert(marks->loaded);
    ini_reader_init(&reader);
    while( ini_reader_next(&reader, (uint8_t*)(uintptr_t)data, (uint32_t)size, &element) ==
           TORI_INI_ERR_OK )
        if( element.kind == INI_ELEMENT_SECTION )
            region = parse_region(element._section.name);
        else if(
            element.kind == INI_ELEMENT_KEYVAL && region >= 0 &&
            marks->loaded_count < RS_HIGHLIGHT_SAVED_TILES_MAX &&
            parse_mark(region, element._keyval.value, &marks->loaded[marks->loaded_count]) )
            marks->loaded_count++;
}

static int
compare_by_region(
    void const* a,
    void const* b)
{
    struct RS_MarkedTile const* const left = a;
    struct RS_MarkedTile const* const right = b;
    int const regions = find_region(left->coord) - find_region(right->coord);

    if( regions != 0 )
        return regions;
    return left->coord < right->coord ? -1 : left->coord > right->coord;
}

void
RS_MarkedTiles_Encode(
    struct RS_HighlightState const* highlights,
    void** out_data,
    int* out_size)
{
    struct RS_MarkedTile kept[RS_HIGHLIGHT_SAVED_TILES_MAX];
    int count = 0;
    int size;
    int length;
    char* text;

    assert(highlights);
    assert(out_data);
    assert(out_size);
    for( int i = 0; i < highlights->member_count[RS_HIGHLIGHT_TILE]; i++ )
    {
        struct RS_HighlightMember const* const member = &highlights->member[RS_HIGHLIGHT_TILE][i];

        if( !member->is_saved )
            continue;
        assert(count < RS_HIGHLIGHT_SAVED_TILES_MAX);
        kept[count++] = (struct RS_MarkedTile){ .group = member->group, .coord = member->coord };
    }
    qsort(kept, (size_t)count, sizeof(kept[0]), compare_by_region);
    size = HEAD_LONGEST + count * 2 * LINE_LONGEST; /* a region's line for each, at the most */
    text = ToriMem_Alloc(ToriMem_Process(), (size_t)size);
    assert(text);
    length = snprintf(
        text,
        (size_t)size,
        "; The tiles marked with \"Mark tile\", by region of the world map, for every account "
        "that\n"
        "; plays on this machine. <number>=<highlight group>,<x>,<z>,<level>, x and z within the\n"
        "; region (0..63). Written by src/game/rs_marked_tiles.c.\n");
    for( int i = 0; i < count; i++ )
    {
        int const region = find_region(kept[i].coord);

        if( i == 0 || region != find_region(kept[i - 1].coord) )
            length += snprintf(
                text + length, (size_t)(size - length), "\n[" SECTION_PREFIX "%d]\n", region);
        length += snprintf(
            text + length,
            (size_t)(size - length),
            "%d=%d,%d,%d,%d\n",
            i + 1,
            kept[i].group,
            RS_HIGHLIGHT_COORD_X(kept[i].coord) % REGION_TILES,
            RS_HIGHLIGHT_COORD_Z(kept[i].coord) % REGION_TILES,
            RS_HIGHLIGHT_COORD_PLANE(kept[i].coord));
        assert(length < size);
    }
    *out_data = text;
    *out_size = length;
}

/* ---- when ---- */

void
RS_MarkedTiles_Restore(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState* highlights)
{
    assert(marks);
    assert(highlights);
    if( !marks->file[0] )
        return;
    for( int i = 0; i < marks->loaded_count; i++ )
        (void)RS_HighlightRestoreTile(highlights, marks->loaded[i].group, marks->loaded[i].coord);
    free_loaded(marks);
    marks->is_restored = true;
    marks->seen_revision = highlights->saved_tiles_revision;
    RS_SaveDebounce_Clear(&marks->save);
}

/* True: marks came or went since it was last asked. */
static bool
take_change(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState const* highlights)
{
    if( marks->seen_revision == highlights->saved_tiles_revision )
        return false;
    marks->seen_revision = highlights->saved_tiles_revision;
    return true;
}

bool
RS_MarkedTiles_IsSaveDue(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState const* highlights,
    uint64_t cycle)
{
    assert(marks);
    assert(highlights);
    if( !marks->is_restored )
        return false;
    if( take_change(marks, highlights) )
    {
        RS_SaveDebounce_Mark(&marks->save, cycle);
        return false;
    }
    if( !RS_SaveDebounce_Due(&marks->save, cycle, RS_MARKED_TILES_SAVE_SETTLE_TICKS) )
        return false;
    RS_SaveDebounce_Clear(&marks->save);
    return true;
}

bool
RS_MarkedTiles_TakeUnsaved(
    struct RS_MarkedTiles* marks,
    struct RS_HighlightState const* highlights)
{
    assert(marks);
    assert(highlights);
    return marks->is_restored && RS_SaveDebounce_Take(&marks->save, take_change(marks, highlights));
}
