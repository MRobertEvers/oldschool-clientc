/*
 * Handlers shared by the underlay and overlay forms (flo_forms.h).
 */

#include "flo_forms.h"

#include "../../rscache_alloc.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

/* ---- underlay ---------------------------------------------------------------- */

static void
underlay_init(void* record)
{
    memset(record, 0, sizeof(struct RSCache_Dat2ConfigUnderlay));
}

/* OldSchool: a code other than 1 carries no payload and is skipped. */
static bool
underlay_unknown_skip(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

static bool
underlay_colour_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigUnderlay*)record)->rgb_color = g3_123(buffer);
    return true;
}

static void
underlay_colour_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p3_123(buffer, ((const struct RSCache_Dat2ConfigUnderlay*)record)->rgb_color);
}

/* RS2 2: u16 texture, 65535 = none. */
static bool
underlay_rs2_texture_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int texture = g2_12(buffer);
    ((struct RSCache_Dat2ConfigUnderlay*)record)->rs2_texture = texture == 65535 ? -1 : texture;
    return true;
}

/* RS2 3: u16 scale, stored << 2. */
static bool
underlay_rs2_scale_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigUnderlay*)record)->rs2_scale = g2_12(buffer) << 2;
    return true;
}

/* A flag code consumed and not stored (underlay RS2 4/5, overlay RS2 8/10/12). */
static bool
flo_flag_dropped_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

/* ---- overlay ------------------------------------------------------------------ */

static void
overlay_init(void* record)
{
    struct RSCache_Dat2ConfigOverlay* overlay = record;
    memset(overlay, 0, sizeof(struct RSCache_Dat2ConfigOverlay));
    overlay->rgb_color = 0;
    overlay->texture = -1;
    overlay->secondary_rgb_color = -1;
    overlay->rs2_secondary_texture = -1;
    overlay->hide_underlay = true;
    overlay->flotype_overlay = false;
}

#define OVERLAY_INT_GET(NAME, EXPR)                                                                \
    static bool NAME(void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)   \
    {                                                                                              \
        struct RSCache_Dat2ConfigOverlay* overlay = record;                                        \
        (void)state;                                                                               \
        EXPR;                                                                                      \
        return true;                                                                               \
    }

OVERLAY_INT_GET(overlay_colour_get, overlay->rgb_color = g3_123(buffer))
OVERLAY_INT_GET(overlay_texture_u8_get, overlay->texture = g1(buffer))
OVERLAY_INT_GET(overlay_blend_colour_get, overlay->secondary_rgb_color = g3_123(buffer))
OVERLAY_INT_GET(overlay_rs2_scale_get, overlay->rs2_scale = g2_12(buffer) << 2)
OVERLAY_INT_GET(overlay_rs2_opcode_11_get, overlay->rs2_opcode_11 = g1(buffer))
OVERLAY_INT_GET(overlay_rs2_water_colour_get, overlay->rs2_water_colour = g3_123(buffer))
OVERLAY_INT_GET(overlay_rs2_water_scale_get, overlay->rs2_water_scale = g1(buffer) << 2)
OVERLAY_INT_GET(overlay_rs2_water_intensity_get, overlay->rs2_water_intensity = g1(buffer))

#undef OVERLAY_INT_GET

/* OldSchool 3: a bare flag. */
static bool
overlay_flotype_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    ((struct RSCache_Dat2ConfigOverlay*)record)->flotype_overlay = true;
    return true;
}

/* 5: clears hide_underlay (which defaults to true). */
static bool
overlay_show_underlay_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    ((struct RSCache_Dat2ConfigOverlay*)record)->hide_underlay = false;
    return true;
}

/* OldSchool 6: a newline-terminated (dat1-era) name. A repeat replaces it. */
static bool
overlay_flotype_name_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigOverlay* overlay = record;
    (void)state;
    RSCACHE_FREE(overlay->flotype_name);
    overlay->flotype_name = gstrnl(buffer);
    return true;
}

/* RS2 3: u16 texture, 65535 = none -- the TEXTURE field opcode 2 states on
 * OldSchool. */
static bool
overlay_rs2_texture_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int texture = g2_12(buffer);
    ((struct RSCache_Dat2ConfigOverlay*)record)->texture = texture == 65535 ? -1 : texture;
    return true;
}

/* RS2 15: secondary texture, u16, 65535 = none. */
static bool
overlay_rs2_secondary_texture_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int texture = g2_12(buffer);
    ((struct RSCache_Dat2ConfigOverlay*)record)->rs2_secondary_texture =
        texture == 65535 ? -1 : texture;
    return true;
}

static void
overlay_colour_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p3_123(buffer, ((const struct RSCache_Dat2ConfigOverlay*)record)->rgb_color);
}

static void
overlay_texture_u8_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigOverlay* overlay = record;
    assert(overlay->texture >= 0);
    assert(overlay->texture <= 255);
    p1(buffer, row->code);
    p1(buffer, overlay->texture);
}

static void
overlay_flag_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

static void
overlay_flotype_name_nl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigOverlay* overlay = record;
    assert(overlay->flotype_name);
    p1(buffer, row->code);
    pstrnl(buffer, overlay->flotype_name);
}

static void
overlay_blend_colour_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p3_123(buffer, ((const struct RSCache_Dat2ConfigOverlay*)record)->secondary_rgb_color);
}

/*
 * S2: overlay_osrs_v1 writes only the OldSchool codes. A record that states an
 * RS2 field (decoded by overlay_rs2_v1) is refused rather than written as an
 * OldSchool record with those fields dropped; RS2 revision tables name no
 * overlay encoder (RSCache_Dat2ConfigOverlayHasEncoder).
 */
static bool
overlay_osrs_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigOverlay* overlay = record;
    static const int k_rs2_fields[] = {
        RSCACHE_OVERLAY_FIELD_RS2_SCALE,
        RSCACHE_OVERLAY_FIELD_RS2_OPCODE_11,
        RSCACHE_OVERLAY_FIELD_RS2_WATER_COLOUR,
        RSCACHE_OVERLAY_FIELD_RS2_WATER_SCALE,
        RSCACHE_OVERLAY_FIELD_RS2_SECONDARY_TEXTURE,
        RSCACHE_OVERLAY_FIELD_RS2_WATER_INTENSITY,
    };
    for( size_t i = 0; i < sizeof(k_rs2_fields) / sizeof(k_rs2_fields[0]); i++ )
        if( RSCache_PresenceHas(&overlay->present, k_rs2_fields[i]) )
            return false;
    return true;
}
