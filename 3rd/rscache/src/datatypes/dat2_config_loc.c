#include "dat2_config_loc.h"
#include "../rscache_alloc.h"
#include "../rscache_rev.h"

#include "../forms/loc/loc_forms.h"
#include "dat2_entity_ops.h"

#include "../rsbuffer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The decoder and the encoder are canonical forms now: src/forms/loc/
 * (loc_jag_v1, loc_osrs_v1..v4, loc_osrs_kronos_v1, loc_rs2_v1..v3 over the
 * parts in loc_parts.c), run by the opcode-stream driver
 * (src/forms/parts/opstream.h). What stays here is the public API, forwarding
 * to the form the profile's revision names (`cache->rev->loc.loc`), and the
 * record's lifetime.
 */

/*
 * Form -> flag word. The RSCACHE_CONFIG_LOC_DECODE_* words are what
 * RSCache_Dat2ConfigLocFlags answers for the one caller outside the library
 * that still reads them, cachepack's cp_loc (which tests bits as features of
 * the layout), and tests. Nothing inside a decode or encode body tests a
 * flag; this table is the only place the words meet the forms.
 */
static const struct
{
    int flags;
    const struct RSCache_OpForm* form;
} k_loc_flag_forms[] = {
    { RSCACHE_CONFIG_LOC_DECODE_DAT, &loc_jag_v1 },
    { RSCACHE_CONFIG_LOC_DECODE_DAT2, &loc_osrs_v1 },
    { RSCACHE_CONFIG_LOC_DECODE_KRONOS, &loc_osrs_kronos_v1 },
    { RSCACHE_CONFIG_LOC_DECODE_OSRS_220, &loc_osrs_v2 },
    { RSCACHE_CONFIG_LOC_DECODE_OSRS_220 | RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS,
      &loc_osrs_v3 },
    { RSCACHE_CONFIG_LOC_DECODE_OSRS_220 | RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_LOC_DECODE_REV242_MULTI24,
      &loc_osrs_v4 },
    { RSCACHE_CONFIG_LOC_DECODE_OSRS_220 | RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_LOC_DECODE_REV242_MULTI24 |
          RSCACHE_CONFIG_LOC_DECODE_WIDE_LOC_IDS,
      &loc_osrs_wide_v2 },
    { RSCACHE_CONFIG_LOC_DECODE_OSRS_220 | RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_LOC_DECODE_REV242_MULTI24 |
          RSCACHE_CONFIG_LOC_DECODE_WIDE_PARAM_KEYS,
      &loc_osrs_param_v1 },
    { RSCACHE_CONFIG_LOC_DECODE_OSRS_220 | RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_LOC_DECODE_REV242_MULTI24 |
          RSCACHE_CONFIG_LOC_DECODE_WIDE_LOC_IDS | RSCACHE_CONFIG_LOC_DECODE_WIDE_PARAM_KEYS,
      &loc_osrs_wide_param_v2 },
    { RSCACHE_CONFIG_LOC_DECODE_RS2 | RSCACHE_CONFIG_LOC_DECODE_RS2_530, &loc_rs2_v1 },
    { RSCACHE_CONFIG_LOC_DECODE_RS2 | RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS, &loc_rs2_v2 },
    { RSCACHE_CONFIG_LOC_DECODE_RS2 | RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS |
          RSCACHE_CONFIG_LOC_DECODE_LARGE_MODEL_IDS,
      &loc_rs2_v3 },
};

#define LOC_FLAG_FORM_COUNT ((int)(sizeof(k_loc_flag_forms) / sizeof(k_loc_flag_forms[0])))

static int
loc_flags_for_form(const struct RSCache_OpForm* form)
{
    for( int i = 0; i < LOC_FLAG_FORM_COUNT; i++ )
    {
        if( k_loc_flag_forms[i].form == form )
            return k_loc_flag_forms[i].flags;
    }
    /* A revision's `loc.loc` slot names a form with no flag word. */
    assert(!"loc form has no flag word");
    return RSCACHE_CONFIG_LOC_DECODE_DAT2;
}

/* The form a profile's locs are laid out in: its revision's slot. */
static const struct RSCache_OpForm*
loc_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->loc.loc;
    assert(form);
    assert(form->record_size == sizeof(struct RSCache_Dat2ConfigLoc));
    return form;
}

int
RSCache_Dat2ConfigLocFlags(const struct RSCache* cache)
{
    assert(cache);
    return loc_flags_for_form(loc_form_for_profile(cache));
}

struct RSCache_Dat2ConfigLoc*
RSCache_Dat2ConfigLocNewDecodeProfile(
    const struct RSCache* cache,
    char* buffer,
    int buffer_size)
{
    assert(cache);
    struct RSCache_Dat2ConfigLoc* loc = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigLoc));
    assert(loc);
    memset(loc, 0, sizeof(struct RSCache_Dat2ConfigLoc));

    struct RSCache_Buffer reader;
    RSCache_BufferInit(&reader, (uint8_t*)buffer, (uint32_t)buffer_size);
    /* The form applies the defaults (its record_init), sets `_consumed` and
     * runs the fix-ups (its finish). */
    RSCache_OpStreamDecode(loc_form_for_profile(cache), loc, &reader);

    return loc;
}

void
RSCache_Dat2ConfigLocFree(struct RSCache_Dat2ConfigLoc* loc)
{
    if( !loc )
        return;

    RSCache_Dat2ConfigLocFreeInplace(loc);

    RSCACHE_FREE(loc);
}

void
RSCache_Dat2ConfigLocFreeInplace(struct RSCache_Dat2ConfigLoc* loc)
{
    if( !loc )
        return;

    for( int i = 0; i < 10; i++ )
    {
        RSCACHE_FREE(loc->actions[i]);
        RSCACHE_FREE(loc->hidden_actions[i]);
    }
    RSCACHE_FREE(loc->name);
    RSCACHE_FREE(loc->desc);

    loc_release_model_table(loc);
    loc_free_low_detail_table(loc);

    RSCACHE_FREE(loc->recolors_from);
    RSCACHE_FREE(loc->recolors_to);
    RSCACHE_FREE(loc->retextures_from);
    RSCACHE_FREE(loc->retextures_to);
    RSCACHE_FREE(loc->transforms);
    RSCACHE_FREE(loc->ambient_sound_ids);
    RSCACHE_FREE(loc->random_seq_ids);
    RSCACHE_FREE(loc->random_seq_delays);
    RSCACHE_FREE(loc->campaign_ids);

    RSCache_EntityOpsFreeInplace(&loc->entity_ops);

    loc_params_free(&loc->params);
    loc_raw_ops_free(loc);
}

void
RSCache_Dat2ConfigLocDecodeInplace(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigLoc* loc,
    char* data,
    int data_size)
{
    assert(cache);
    assert(loc);
    struct RSCache_Buffer reader;
    RSCache_BufferInit(&reader, (uint8_t*)data, (uint32_t)data_size);
    RSCache_OpStreamDecode(loc_form_for_profile(cache), loc, &reader);
}

void
RSCache_Dat2ConfigLocInit(struct RSCache_Dat2ConfigLoc* loc)
{
    assert(loc);
    loc_set_defaults(loc);
}

uint32_t
RSCache_Dat2ConfigLocEncode(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigLoc* loc,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(cache);
    assert(loc);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(loc_form_for_profile(cache), loc, &buffer);
}

/*
 * One opcode of a loc record, through the form the profile's revision names: the per-opcode
 * entry point (opcode_codec.c's loc row). The presence bookkeeping is the
 * form's, as in a whole-record decode; a code the form does not list is
 * reported exactly as a whole-record decode reports it (the form's `unknown`
 * hook, which logs and declines) and returns false.
 */
bool
RSCache_Dat2ConfigLocDecodeOp(
    struct RSCache_Dat2ConfigLoc* loc,
    int opcode,
    struct RSCache_Buffer* buffer,
    const struct RSCache* cache)
{
    assert(loc);
    assert(buffer);
    assert(cache);
    const struct RSCache_OpForm* form = loc_form_for_profile(cache);
    struct RSCache_OpState state;
    RSCache_OpStateInit(&state, form);

    if( !RSCache_OpFormRow(form, opcode) )
    {
        state.code = opcode;
        state.code_offset = buffer->position ? buffer->position - 1 : 0;
        return form->unknown(loc, buffer, &state);
    }
    return RSCache_OpStreamDecodeOp(form, loc, opcode, buffer, &state);
}

void
RSCache_Dat2ConfigLocFinish(struct RSCache_Dat2ConfigLoc* loc)
{
    assert(loc);
    loc_finish_fixups(loc);
}

/* What one model table can take in any layout: the opcode and count, a shape
 * and length byte per entry, and per model a 4-byte id and a shape byte (the
 * OldSchool shaped spelling, the widest). */
static uint32_t
loc_table_bound(const struct RSCache_Dat2ConfigLocModelTable* table)
{
    uint32_t need = 3u;
    if( table->count <= 0 )
        return need;
    need += (uint32_t)table->count * 2u;
    for( int i = 0; i < table->count; i++ )
    {
        int group = table->lengths ? table->lengths[i] : 1;
        if( group > 0 )
            need += (uint32_t)group * 5u;
    }
    return need;
}

static uint32_t
loc_text_bound(const char* text)
{
    return text ? (uint32_t)strlen(text) + 2u : 2u;
}

uint32_t
RSCache_Dat2ConfigLocEncodeBound(const struct RSCache_Dat2ConfigLoc* loc)
{
    /*
     * A ceiling no layout's encode exceeds (test_loc_fixes sweeps every form
     * against it): a flat allowance for the fixed-size opcodes -- fewer than
     * 120 opcodes, none over 1 code byte plus 8 of payload -- then every
     * variable part measured from the record at its widest spelling.
     */
    assert(loc);
    uint32_t need = 2048u;

    need += loc_table_bound(&loc->model_table);
    need += loc_table_bound(&loc->low_detail_model_table);

    need += loc_text_bound(loc->name);
    need += loc_text_bound(loc->desc);
    for( int i = 0; i < 10; i++ )
    {
        /* A slot can go out through 30 + i and 150 + i; a hidden one in the
         * spelling the stream used, or "Hidden". */
        const char* text = loc->actions[i] ? loc->actions[i] : loc->hidden_actions[i];
        need += 2u * (text ? loc_text_bound(text) : 8u);
    }

    if( loc->recolor_count > 0 )
        need += (uint32_t)loc->recolor_count * 4u;
    if( loc->retexture_count > 0 )
        need += (uint32_t)loc->retexture_count * 4u;
    if( loc->transform_count > 0 )
        need += (uint32_t)loc->transform_count * 4u;
    if( loc->ambient_sound_id_count > 0 )
        need += (uint32_t)loc->ambient_sound_id_count * 2u;
    if( loc->random_seq_id_count > 0 )
        need += (uint32_t)loc->random_seq_id_count * 5u;
    if( loc->campaign_id_count > 0 )
        need += (uint32_t)loc->campaign_id_count * 2u;

    for( int i = 0; i < loc->raw_op_count; i++ )
        need += 1u + (uint32_t)loc->raw_ops[i].size;

    need += RSCache_EntityOpsBound(&loc->entity_ops, RSCACHE_VAR_ID_I32);
    need += 1u + RSCache_BufferParamsBound(&loc->params, RSCACHE_PARAM_KEY_U32);
    return need;
}
