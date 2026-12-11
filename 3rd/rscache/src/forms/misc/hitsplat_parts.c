/*
 * Handlers for the hitsplat forms (hitsplat_forms.h).
 *
 * Every get records its code in `opcodes[]` once it succeeds, so the encoder
 * can replay the record's own order: hitsplat records do not share one
 * (`5,8,9` / `5,8,11,9` / `8,5,9` / `9,18` all occur). That replay is one
 * put on the first row writing the whole record (parts README, "Encode
 * order" 4: an encode-only PUT row, first); every ROW is decode-only.
 */

#include "hitsplat_forms.h"

#include "../../rscache_presence.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

static void
hitsplat_set_defaults(struct RSCache_Dat2ConfigHitsplat* entry)
{
    assert(entry);
    /* H1: every field, so a reused record keeps nothing of the last one -- the
     * recorded opcode order (which the encoder replays), the text, the
     * variants. The record owns no memory; only `id`, which the caller
     * assigns, survives. Then nothing stated until an opcode says so, and the
     * reference constructor's pre-loop values (`class420(class617)`); -1
     * sprites because sprite 0 exists. */
    int const id = entry->id;
    memset(entry, 0, sizeof(*entry));
    entry->id = id;
    RSCache_PresenceReset(&entry->present);
    entry->sprite_id = -1;
    entry->font_id = -1;
    entry->text_colour = 0xFFFFFF;
    entry->icon_sprite_id = -1;
    entry->left_sprite_id = -1;
    entry->right_sprite_id = -1;
    entry->fade_after = -1;
    entry->duration = 70;
    entry->slot_policy = -1;
    entry->variant_fallback = -1;
}

static void
hitsplat_osrs_init(void* record)
{
    hitsplat_set_defaults((struct RSCache_Dat2ConfigHitsplat*)record);
}

static void
hitsplat_note_opcode(
    struct RSCache_Dat2ConfigHitsplat* entry,
    int opcode)
{
    if( entry->opcode_count < RSCACHE_HITSPLAT_MAX_OPCODES )
        entry->opcodes[entry->opcode_count++] = (uint8_t)opcode;
}

/* A scalar read into one int member; the code is recorded for the replay. */
#define HITSPLAT_SCALAR_GET(NAME, MEMBER, READ)                                                    \
    static bool NAME(void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)   \
    {                                                                                              \
        struct RSCache_Dat2ConfigHitsplat* entry = record;                                         \
        entry->MEMBER = READ(buffer);                                                              \
        hitsplat_note_opcode(entry, state->code);                                                  \
        return true;                                                                               \
    }

HITSPLAT_SCALAR_GET(hitsplat_font_get, font_id, g2_12)
/* The one width with no measured sibling -- see the header. */
HITSPLAT_SCALAR_GET(hitsplat_text_colour_get, text_colour, g3_123)
HITSPLAT_SCALAR_GET(hitsplat_icon_sprite_get, icon_sprite_id, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_left_sprite_get, left_sprite_id, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_sprite_get, sprite_id, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_right_sprite_get, right_sprite_id, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_drift_x_get, drift_x, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_duration_get, duration, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_drift_up_get, drift_up, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_slot_policy_get, slot_policy, g1)
HITSPLAT_SCALAR_GET(hitsplat_text_offset_y_get, text_offset_y, g2_12)
HITSPLAT_SCALAR_GET(hitsplat_fade_after_get, fade_after, g2_12)

#undef HITSPLAT_SCALAR_GET

/* 11: fade_after = 0, no operand. 14 sets the same field with a u16; the
 * two are kept apart for the encoder. */
static bool
hitsplat_fade_flag_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigHitsplat* entry = record;
    (void)buffer;
    entry->fade_after = 0;
    hitsplat_note_opcode(entry, state->code);
    return true;
}

/* A payload that runs off the end of the record: a truncation, latched as a
 * short read (the driver ends the record SHORT_READ and rewinds it). */
static bool
hitsplat_ran_out(struct RSCache_Buffer* buffer)
{
    buffer->short_read = true;
    return false;
}

/* 8: a marker byte, then a NUL-terminated string. Refused when it would not
 * fit `text` (a truncation would not re-encode) or runs off the record. */
static bool
hitsplat_text_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigHitsplat* entry = record;
    /* D1: running off the record is a truncation -- a short read, which the
     * driver rewinds -- not a malformed payload. */
    if( buffer->position >= buffer->size )
        return hitsplat_ran_out(buffer);
    entry->text_marker = (uint8_t)g1(buffer);

    int out = 0;
    for( ;; )
    {
        if( buffer->position >= buffer->size )
            return hitsplat_ran_out(buffer);
        int c = g1(buffer);
        if( c == 0 )
            break;
        if( out < RSCACHE_HITSPLAT_MAX_TEXT - 1 )
            entry->text[out++] = (char)c;
        else
            return false;
    }
    entry->text[out] = '\0';
    hitsplat_note_opcode(entry, state->code);
    return true;
}

/* 17 / 18: varbit, varp (18 adds a fallback), each a u16 with 65535 = -1, then
 * a count and count+1 ids. The later of the two codes wins, fallback
 * included, so the get states the presence bits itself. */
static bool
hitsplat_variants_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigHitsplat* entry = record;
    int const opcode = state->code;
    int const wide = (opcode == 18) ? 3 : 2;

    if( buffer->size - buffer->position < (uint32_t)(wide * 2) )
        return hitsplat_ran_out(buffer);

    int a = g2_12(buffer);
    int b = g2_12(buffer);
    int c = (opcode == 18) ? g2_12(buffer) : 65535;

    entry->variant_varbit = (a == 65535) ? -1 : a;
    entry->variant_varp = (b == 65535) ? -1 : b;
    entry->variant_fallback = (c == 65535) ? -1 : c;

    if( buffer->position >= buffer->size )
        return hitsplat_ran_out(buffer);
    int count = g1(buffer);
    if( count + 1 > RSCACHE_HITSPLAT_MAX_VARIANTS )
        return false;
    if( buffer->size - buffer->position < (uint32_t)((count + 1) * 2) )
        return hitsplat_ran_out(buffer);

    for( int i = 0; i <= count; i++ )
    {
        int v = g2_12(buffer);
        entry->variants[i] = (v == 65535) ? -1 : v;
    }
    entry->variant_count = count + 1;
    RSCache_PresenceSet(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANTS);
    if( opcode == 18 )
        RSCache_PresenceSet(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANT_FALLBACK);
    else
        RSCache_PresenceClear(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANT_FALLBACK);
    hitsplat_note_opcode(entry, opcode);
    return true;
}

/** The field `opcode` states, or -1 for an opcode this type does not have. */
static int
hitsplat_field_for_opcode(int opcode)
{
    static const int8_t k_fields[19] = {
        [0] = -1,
        [1] = RSCACHE_HITSPLAT_FIELD_FONT,
        [2] = RSCACHE_HITSPLAT_FIELD_TEXT_COLOUR,
        [3] = RSCACHE_HITSPLAT_FIELD_ICON_SPRITE,
        [4] = RSCACHE_HITSPLAT_FIELD_LEFT_SPRITE,
        [5] = RSCACHE_HITSPLAT_FIELD_SPRITE,
        [6] = RSCACHE_HITSPLAT_FIELD_RIGHT_SPRITE,
        [7] = RSCACHE_HITSPLAT_FIELD_DRIFT_X,
        [8] = RSCACHE_HITSPLAT_FIELD_TEXT,
        [9] = RSCACHE_HITSPLAT_FIELD_DURATION,
        [10] = RSCACHE_HITSPLAT_FIELD_DRIFT_UP,
        [11] = RSCACHE_HITSPLAT_FIELD_FADE_FLAG,
        [12] = RSCACHE_HITSPLAT_FIELD_SLOT_POLICY,
        [13] = RSCACHE_HITSPLAT_FIELD_TEXT_OFFSET_Y,
        [14] = RSCACHE_HITSPLAT_FIELD_FADE_AFTER,
        [15] = -1,
        [16] = -1,
        /* One selector; which code carries it is VARIANT_FALLBACK's presence. */
        [17] = RSCACHE_HITSPLAT_FIELD_VARIANTS,
        [18] = RSCACHE_HITSPLAT_FIELD_VARIANTS,
    };
    if( opcode < 0 || opcode > 18 )
        return -1;
    return k_fields[opcode];
}

/** Write the opcode that states `field`, with its operand. */
static void
hitsplat_write_field(
    struct RSCache_Buffer* buffer,
    const struct RSCache_Dat2ConfigHitsplat* entry,
    int field)
{
    switch( field )
    {
    case RSCACHE_HITSPLAT_FIELD_FONT:
        p1(buffer, 1);
        p2_12(buffer, entry->font_id);
        break;
    case RSCACHE_HITSPLAT_FIELD_TEXT_COLOUR:
        p1(buffer, 2);
        p3_123(buffer, entry->text_colour);
        break;
    case RSCACHE_HITSPLAT_FIELD_ICON_SPRITE:
        p1(buffer, 3);
        p2_12(buffer, entry->icon_sprite_id);
        break;
    case RSCACHE_HITSPLAT_FIELD_LEFT_SPRITE:
        p1(buffer, 4);
        p2_12(buffer, entry->left_sprite_id);
        break;
    case RSCACHE_HITSPLAT_FIELD_SPRITE:
        p1(buffer, 5);
        p2_12(buffer, entry->sprite_id);
        break;
    case RSCACHE_HITSPLAT_FIELD_RIGHT_SPRITE:
        p1(buffer, 6);
        p2_12(buffer, entry->right_sprite_id);
        break;
    case RSCACHE_HITSPLAT_FIELD_DRIFT_X:
        p1(buffer, 7);
        p2_12(buffer, entry->drift_x);
        break;
    case RSCACHE_HITSPLAT_FIELD_TEXT:
        p1(buffer, 8);
        p1(buffer, entry->text_marker);
        /* hitsplat_encode_check refused a text with no NUL in the array (H2). */
        for( int i = 0; entry->text[i] != '\0'; i++ )
            p1(buffer, (uint8_t)entry->text[i]);
        p1(buffer, 0);
        break;
    case RSCACHE_HITSPLAT_FIELD_DURATION:
        p1(buffer, 9);
        p2_12(buffer, entry->duration);
        break;
    case RSCACHE_HITSPLAT_FIELD_DRIFT_UP:
        p1(buffer, 10);
        p2_12(buffer, entry->drift_up);
        break;
    case RSCACHE_HITSPLAT_FIELD_FADE_FLAG:
        p1(buffer, 11);
        break;
    case RSCACHE_HITSPLAT_FIELD_SLOT_POLICY:
        p1(buffer, 12);
        p1(buffer, entry->slot_policy);
        break;
    case RSCACHE_HITSPLAT_FIELD_TEXT_OFFSET_Y:
        p1(buffer, 13);
        p2_12(buffer, entry->text_offset_y);
        break;
    case RSCACHE_HITSPLAT_FIELD_FADE_AFTER:
        p1(buffer, 14);
        p2_12(buffer, entry->fade_after);
        break;
    case RSCACHE_HITSPLAT_FIELD_VARIANTS:
    {
        bool const has_fallback =
            RSCache_PresenceHas(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANT_FALLBACK);
        /* hitsplat_encode_check refused a count outside 1..MAX. */
        p1(buffer, has_fallback ? 18 : 17);
        p2_12(buffer, entry->variant_varbit < 0 ? 65535 : entry->variant_varbit);
        p2_12(buffer, entry->variant_varp < 0 ? 65535 : entry->variant_varp);
        if( has_fallback )
            p2_12(buffer, entry->variant_fallback < 0 ? 65535 : entry->variant_fallback);
        p1(buffer, entry->variant_count - 1);
        for( int i = 0; i < entry->variant_count; i++ )
            p2_12(buffer, entry->variants[i] < 0 ? 65535 : entry->variants[i]);
        break;
    }
    default:
        assert(!"hitsplat: no opcode states this field");
        break;
    }
}

/*
 * The whole record (the encode-only PUT row): replay the recorded order, each
 * stated field once; then any stated field the order does not name (a
 * hand-built record has no order at all), ascending, so a field cannot be
 * stated and still go unwritten.
 */
static void
hitsplat_record_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigHitsplat* entry = record;
    struct RSCache_Presence written;
    (void)row;
    RSCache_PresenceReset(&written);
    for( int i = 0; i < entry->opcode_count && i < RSCACHE_HITSPLAT_MAX_OPCODES; i++ )
    {
        int const field = hitsplat_field_for_opcode(entry->opcodes[i]);
        if( field < 0 || !RSCache_PresenceHas(&entry->present, field) ||
            RSCache_PresenceHas(&written, field) )
            continue;
        hitsplat_write_field(buffer, entry, field);
        RSCache_PresenceSet(&written, field);
    }
    for( int field = 0; field < RSCACHE_HITSPLAT_FIELD_COUNT; field++ )
    {
        if( field == RSCACHE_HITSPLAT_FIELD_VARIANT_FALLBACK )
            continue; /* written inside VARIANTS */
        if( !RSCache_PresenceHas(&entry->present, field) || RSCache_PresenceHas(&written, field) )
            continue;
        hitsplat_write_field(buffer, entry, field);
        RSCache_PresenceSet(&written, field);
    }
}

/*
 * What the layout cannot carry, refused before anything is written (the
 * driver's encode_check):
 *   - H2: a text with no NUL in `text` -- the writer would run off the array.
 *     A NUL anywhere in it leaves at most RSCACHE_HITSPLAT_MAX_TEXT - 1
 *     characters, the most the decoder takes back;
 *   - a stated selector whose count is outside 1..RSCACHE_HITSPLAT_MAX_VARIANTS
 *     (the wire count is one less than the ids that follow, so there is always
 *     at least one; the decoder refuses more than the array holds).
 * A field outside its wire width is refused by the driver's fits probe (D3).
 */
static bool
hitsplat_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigHitsplat* entry = record;
    if( RSCache_PresenceHas(&entry->present, RSCACHE_HITSPLAT_FIELD_TEXT) &&
        memchr(entry->text, '\0', RSCACHE_HITSPLAT_MAX_TEXT) == NULL )
        return false;
    if( RSCache_PresenceHas(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANTS) &&
        (entry->variant_count < 1 || entry->variant_count > RSCACHE_HITSPLAT_MAX_VARIANTS) )
        return false;
    return true;
}
