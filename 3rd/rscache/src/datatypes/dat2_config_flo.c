#include "dat2_config_flo.h"
#include "../rscache_alloc.h"

#include "../forms/misc/flo_forms.h"
#include "../forms/parts/opstream.h"
#include "../rsbuffer.h"
#include "../rscache_profile.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Underlay and overlay records: the forms are in src/forms/misc/flo_forms.h,
 * and the revision table names the pair a profile decodes with (misc.underlay,
 * misc.overlay). The entry points without a profile decode and encode the
 * OldSchool shape; the `...Profile` ones use the table's forms, RS2's
 * included.
 */

static int
flo_decode_with(
    const struct RSCache_OpForm* form,
    void* record,
    char* data,
    int data_size)
{
    struct RSCache_Buffer buffer;
    assert(record);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    RSCache_OpStreamDecode(form, record, &buffer);
    return (int)buffer.position;
}

static const struct RSCache_MiscSlots*
flo_slots(const struct RSCache* cache)
{
    const struct RSCache_MiscSlots* slots = &RSCache_ProfileRev(cache)->misc;
    assert(slots->underlay);
    assert(slots->overlay);
    return slots;
}

struct RSCache_Dat2ConfigOverlay*
RSCache_Dat2ConfigOverlayNewDecode(
    char* data,
    int data_size)
{
    struct RSCache_Dat2ConfigOverlay* overlay =
        (struct RSCache_Dat2ConfigOverlay*)RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigOverlay));
    assert(overlay);

    RSCache_Dat2ConfigOverlayDecodeInplace(overlay, data, data_size);

    return overlay;
}

int
RSCache_Dat2ConfigOverlayDecodeInplace(
    struct RSCache_Dat2ConfigOverlay* overlay,
    char* data,
    int data_size)
{
    return flo_decode_with(&overlay_osrs_v1, overlay, data, data_size);
}

int
RSCache_Dat2ConfigOverlayDecodeInplaceProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigOverlay* overlay,
    char* data,
    int data_size)
{
    return flo_decode_with(flo_slots(cache)->overlay, overlay, data, data_size);
}

bool
RSCache_Dat2ConfigOverlayHasEncoder(const struct RSCache* cache)
{
    return flo_slots(cache)->overlay_encode != NULL;
}

uint32_t
RSCache_Dat2ConfigOverlayEncode(
    const struct RSCache_Dat2ConfigOverlay* overlay,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(overlay);
    assert(out);
    assert(out_capacity >= RSCache_Dat2ConfigOverlayEncodeBound(overlay));

    /* Stated, not inferred: a record that stated colour 0 keeps its opcode 1.
     * The order is a fixed one (overlay_osrs_v1's rows); the cache's own varies
     * record to record (author order), which is the `same-len` column of
     * `cachepack verify`. */
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(&overlay_osrs_v1, overlay, &buffer);
}

uint32_t
RSCache_Dat2ConfigUnderlayEncode(
    const struct RSCache_Dat2ConfigUnderlay* underlay,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(underlay);
    assert(out);
    assert(out_capacity >= RSCache_Dat2ConfigUnderlayEncodeBound(underlay));

    /* A single colour. Colour 0 is a legitimate value (black) one osrs239 record
     * states explicitly: presence, not the value, decides. */
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(&underlay_osrs_v1, underlay, &buffer);
}

uint32_t
RSCache_Dat2ConfigOverlayEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigOverlay* overlay,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(overlay);
    assert(out);
    assert(out_capacity >= RSCache_Dat2ConfigOverlayEncodeBound(overlay));
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(flo_slots(cache)->overlay, overlay, &buffer);
}

uint32_t
RSCache_Dat2ConfigUnderlayEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigUnderlay* underlay,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(underlay);
    assert(out);
    assert(out_capacity >= RSCache_Dat2ConfigUnderlayEncodeBound(underlay));
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(flo_slots(cache)->underlay, underlay, &buffer);
}

void
RSCache_Dat2ConfigOverlayFree(struct RSCache_Dat2ConfigOverlay* overlay)
{
    if( !overlay )
        return;

    RSCache_Dat2ConfigOverlayFreeInplace(overlay);
    RSCACHE_FREE(overlay);
}

void
RSCache_Dat2ConfigOverlayFreeInplace(struct RSCache_Dat2ConfigOverlay* overlay)
{
    if( !overlay )
        return;
    RSCACHE_FREE(overlay->flotype_name);
}

struct RSCache_Dat2ConfigUnderlay*
RSCache_Dat2ConfigUnderlayNewDecode(
    char* data,
    int data_size)
{
    struct RSCache_Dat2ConfigUnderlay* underlay =
        (struct RSCache_Dat2ConfigUnderlay*)RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigUnderlay));
    assert(underlay);

    RSCache_Dat2ConfigUnderlayDecodeInplace(underlay, data, data_size);

    return underlay;
}

int
RSCache_Dat2ConfigUnderlayDecodeInplace(
    struct RSCache_Dat2ConfigUnderlay* underlay,
    char* data,
    int data_size)
{
    return flo_decode_with(&underlay_osrs_v1, underlay, data, data_size);
}

int
RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigUnderlay* underlay,
    char* data,
    int data_size)
{
    return flo_decode_with(flo_slots(cache)->underlay, underlay, data, data_size);
}

void
RSCache_Dat2ConfigUnderlayFree(struct RSCache_Dat2ConfigUnderlay* underlay)
{
    if( !underlay )
        return;

    RSCache_Dat2ConfigUnderlayFreeInplace(underlay);

    RSCACHE_FREE(underlay);
}

void
RSCache_Dat2ConfigUnderlayFreeInplace(struct RSCache_Dat2ConfigUnderlay* underlay)
{
    if( !underlay )
        return;
    (void)underlay;
}

uint32_t
RSCache_Dat2ConfigOverlayEncodeBound(const struct RSCache_Dat2ConfigOverlay* overlay)
{
    /* Every scalar opcode plus the one string field, which uses a newline
     * terminator rather than a NUL — same length either way. */
    uint32_t need = 64u;

    assert(overlay);
    if( overlay->flotype_name )
        need += (uint32_t)strlen(overlay->flotype_name) + 2u;
    return need;
}

uint32_t
RSCache_Dat2ConfigUnderlayEncodeBound(const struct RSCache_Dat2ConfigUnderlay* underlay)
{
    /* A single opcode-1 colour, or a bare terminator; RS2's colour, texture,
     * scale and two flags are 13 bytes with the terminator. */
    (void)underlay;
    return 16u;
}
