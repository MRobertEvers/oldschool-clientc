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

/* A payload-free flag code (underlay RS2 4/5, overlay RS2 8/10/12): the row's
 * presence bit, which the driver sets, is the whole value. */
static bool
flo_flag_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

/* The opcode alone: a payload-free flag. */
static void
flo_flag_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

/* A u16 texture: -1 (none) is spelled 65535. */
static void
flo_texture_u16_put(
    struct RSCache_Buffer* buffer,
    int code,
    int texture)
{
    p1(buffer, code);
    p2_12(buffer, texture == -1 ? 65535 : texture);
}

static void
underlay_rs2_texture_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    flo_texture_u16_put(buffer, row->code, ((const struct RSCache_Dat2ConfigUnderlay*)record)->rs2_texture);
}

static void
underlay_rs2_scale_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p2_12(buffer, ((const struct RSCache_Dat2ConfigUnderlay*)record)->rs2_scale >> 2);
}

/* F1: what the writers' widths cannot see -- a texture of 65535 would read
 * back as none, a scale not a multiple of 4 as a smaller one. */
static bool
underlay_rs2_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigUnderlay* underlay = record;
    bool texture_ok = !RSCache_PresenceHas(&underlay->present, RSCACHE_UNDERLAY_FIELD_RS2_TEXTURE) ||
                      underlay->rs2_texture != 65535;
    bool scale_ok = !RSCache_PresenceHas(&underlay->present, RSCACHE_UNDERLAY_FIELD_RS2_SCALE) ||
                    (underlay->rs2_scale & 3) == 0;
    return texture_ok && scale_ok;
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

/* RS2 2: the u8 texture, as on OldSchool; it replaces a u16 one an earlier
 * 3 stated, so the width it came in is forgotten. */
static bool
overlay_rs2_texture_u8_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigOverlay* overlay = record;
    (void)state;
    overlay->texture = g1(buffer);
    RSCache_PresenceClear(&overlay->present, RSCACHE_OVERLAY_FIELD_RS2_TEXTURE_U16);
    return true;
}

/* RS2 3: u16 texture, 65535 = none -- the TEXTURE field opcode 2 states on
 * OldSchool. RS2_TEXTURE_U16 remembers the width for the encoder. */
static bool
overlay_rs2_texture_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigOverlay* overlay = record;
    (void)state;
    int texture = g2_12(buffer);
    overlay->texture = texture == 65535 ? -1 : texture;
    RSCache_PresenceSet(&overlay->present, RSCACHE_OVERLAY_FIELD_RS2_TEXTURE_U16);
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
    /* A texture past u8 is refused by the fits probe (D3), not asserted. */
    p1(buffer, row->code);
    p1(buffer, ((const struct RSCache_Dat2ConfigOverlay*)record)->texture);
}

/* RS2 writes the texture in the width it came in: u8 under 2, u16 under 3.
 * A hand-built texture u8 cannot carry (none, or past 255) takes 3. */
static bool
overlay_rs2_texture_is_u16(const struct RSCache_Dat2ConfigOverlay* overlay)
{
    return RSCache_PresenceHas(&overlay->present, RSCACHE_OVERLAY_FIELD_RS2_TEXTURE_U16) ||
           overlay->texture < 0 || overlay->texture > 255;
}

static void
overlay_rs2_texture_u8_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigOverlay* overlay = record;
    if( overlay_rs2_texture_is_u16(overlay) )
        return;
    p1(buffer, row->code);
    p1(buffer, overlay->texture);
}

static void
overlay_rs2_texture_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigOverlay* overlay = record;
    if( !overlay_rs2_texture_is_u16(overlay) )
        return;
    flo_texture_u16_put(buffer, row->code, overlay->texture);
}

#define OVERLAY_INT_PUT(NAME, WRITE)                                                               \
    static void NAME(const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row) \
    {                                                                                              \
        const struct RSCache_Dat2ConfigOverlay* overlay = record;                                  \
        p1(buffer, row->code);                                                                     \
        WRITE;                                                                                     \
    }

OVERLAY_INT_PUT(overlay_rs2_scale_put, p2_12(buffer, overlay->rs2_scale >> 2))
OVERLAY_INT_PUT(overlay_rs2_opcode_11_put, p1(buffer, overlay->rs2_opcode_11))
OVERLAY_INT_PUT(overlay_rs2_water_colour_put, p3_123(buffer, overlay->rs2_water_colour))
OVERLAY_INT_PUT(overlay_rs2_water_scale_put, p1(buffer, overlay->rs2_water_scale >> 2))
OVERLAY_INT_PUT(overlay_rs2_water_intensity_put, p1(buffer, overlay->rs2_water_intensity))

#undef OVERLAY_INT_PUT

static void
overlay_rs2_secondary_texture_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    flo_texture_u16_put(
        buffer, row->code, ((const struct RSCache_Dat2ConfigOverlay*)record)->rs2_secondary_texture);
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

/* Whether `overlay` states any of `fields`. */
static bool
overlay_states_any(
    const struct RSCache_Dat2ConfigOverlay* overlay,
    const int* fields,
    size_t count)
{
    for( size_t i = 0; i < count; i++ )
        if( RSCache_PresenceHas(&overlay->present, fields[i]) )
            return true;
    return false;
}

/*
 * S2: overlay_osrs_v1 writes only the OldSchool codes. A record that states an
 * RS2 field (decoded by overlay_rs2_v1) is refused rather than written as an
 * OldSchool record with those fields dropped; it is written by overlay_rs2_v1
 * (RSCache_Dat2ConfigOverlayEncodeProfile).
 */
static bool
overlay_osrs_encode_check(const void* record)
{
    static const int k_rs2_fields[] = {
        RSCACHE_OVERLAY_FIELD_RS2_SCALE,
        RSCACHE_OVERLAY_FIELD_RS2_OPCODE_11,
        RSCACHE_OVERLAY_FIELD_RS2_WATER_COLOUR,
        RSCACHE_OVERLAY_FIELD_RS2_WATER_SCALE,
        RSCACHE_OVERLAY_FIELD_RS2_SECONDARY_TEXTURE,
        RSCACHE_OVERLAY_FIELD_RS2_WATER_INTENSITY,
        RSCACHE_OVERLAY_FIELD_RS2_FLAG_8,
        RSCACHE_OVERLAY_FIELD_RS2_FLAG_10,
        RSCACHE_OVERLAY_FIELD_RS2_FLAG_12,
        RSCACHE_OVERLAY_FIELD_RS2_TEXTURE_U16,
    };
    return !overlay_states_any(record, k_rs2_fields, sizeof(k_rs2_fields) / sizeof(k_rs2_fields[0]));
}

/*
 * F1: overlay_rs2_v1 has no opcode for OldSchool's flotype flag or name, and
 * refuses what the writers' widths cannot see -- a u16 texture of 65535 would
 * read back as none, a scale not a multiple of 4 as a smaller one.
 */
static bool
overlay_rs2_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigOverlay* overlay = record;
    static const int k_osrs_fields[] = {
        RSCACHE_OVERLAY_FIELD_FLOTYPE,
        RSCACHE_OVERLAY_FIELD_FLOTYPE_NAME,
    };
    bool texture_ok = !RSCache_PresenceHas(&overlay->present, RSCACHE_OVERLAY_FIELD_TEXTURE) ||
                      overlay->texture != 65535;
    bool secondary_ok =
        !RSCache_PresenceHas(&overlay->present, RSCACHE_OVERLAY_FIELD_RS2_SECONDARY_TEXTURE) ||
        overlay->rs2_secondary_texture != 65535;
    bool scale_ok = !RSCache_PresenceHas(&overlay->present, RSCACHE_OVERLAY_FIELD_RS2_SCALE) ||
                    (overlay->rs2_scale & 3) == 0;
    bool water_scale_ok =
        !RSCache_PresenceHas(&overlay->present, RSCACHE_OVERLAY_FIELD_RS2_WATER_SCALE) ||
        (overlay->rs2_water_scale & 3) == 0;
    return !overlay_states_any(overlay, k_osrs_fields, sizeof(k_osrs_fields) / sizeof(k_osrs_fields[0])) &&
           texture_ok && secondary_ok && scale_ok && water_scale_ok;
}
