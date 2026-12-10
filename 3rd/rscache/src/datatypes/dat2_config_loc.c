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
 * Flag word <-> form. The RSCACHE_CONFIG_LOC_DECODE_* words are what callers
 * outside the library still hold (the client's dat1 loader and loc scan,
 * cachepack's cp_loc, opcode_codec's per-opcode path, tests): each word a
 * profile could be given names exactly one layout. Nothing inside a decode or
 * encode body tests a flag; this table is the only place the words meet the
 * forms.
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
    { RSCACHE_CONFIG_LOC_DECODE_RS2 | RSCACHE_CONFIG_LOC_DECODE_RS2_530, &loc_rs2_v1 },
    { RSCACHE_CONFIG_LOC_DECODE_RS2 | RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS, &loc_rs2_v2 },
    { RSCACHE_CONFIG_LOC_DECODE_RS2 | RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS |
          RSCACHE_CONFIG_LOC_DECODE_LARGE_MODEL_IDS,
      &loc_rs2_v3 },
};

#define LOC_FLAG_FORM_COUNT ((int)(sizeof(k_loc_flag_forms) / sizeof(k_loc_flag_forms[0])))

/* The form a flag word names. A word no layout has (LARGE_MODEL_IDS on an
 * OldSchool stream, KRONOS with the 220 payloads, ...) is a caller's bug: no
 * revision produces it and there is no form to decode it with. */
static const struct RSCache_OpForm*
loc_form_for_flags(int flags)
{
    for( int i = 0; i < LOC_FLAG_FORM_COUNT; i++ )
    {
        if( k_loc_flag_forms[i].flags == flags )
            return k_loc_flag_forms[i].form;
    }
    fprintf(stderr, "RSCache_Dat2ConfigLoc: no loc form for flags 0x%x\n", (unsigned)flags);
    assert(!"no loc form for these RSCACHE_CONFIG_LOC_DECODE_* flags");
    return NULL;
}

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

/* Empirical (TORIRS_LOC_SCAN exact-consumption over the jan2026 OSRS cache,
 * 60601/60601 files): OSRS >= 220 payload shapes apply, model ids stay plain
 * u16 (LARGE_MODEL_IDS made 15k files misalign — OSRS locs do not big-smart).
 * The loc group "revision" in modern caches is a unix timestamp; any value
 * past this threshold is a modern OSRS cache. */
#define REV_LOC_OSRS_220_ARCHIVE_REV 2000

/*
 * LEGACY-PROFILE BRIDGE -- delete when a NULL `cache->rev` is refused.
 *
 * A profile built by hand (RSCache_ProfileZero plus fields, or
 * RSCache_ProfileForIdentity of an identity no revision table lists) has no
 * revision table, so its flag word is derived the way the pre-forms
 * RSCache_Dat2ConfigLocFlags / RSCache_Dat2ConfigLocCodecVersion derived it,
 * verbatim: container, the OldSchool 220 gate (game revision, else the loc
 * group's archive revision), the Kronos quirk, the codec (a `cache.codec[]`
 * pin, else RS2 for an RS2 dat2 cache), and the 237 / 242 gates. The word then
 * names the form (loc_form_for_flags). Reached only when `cache->rev` is NULL.
 */
static int
loc_legacy_profile_flags(const struct RSCache* cache)
{
    assert(cache);
    int flags = RSCache_IsDat1(cache) ? RSCACHE_CONFIG_LOC_DECODE_DAT
                                      : RSCACHE_CONFIG_LOC_DECODE_DAT2;

    /* Default false when the cache is unidentified: this is the pre-220 payload
     * shape, and an unidentified cache with no archive revision is far more
     * likely to be an old one than a modern one (a modern cache always carries a
     * timestamp revision, which the threshold below catches). */
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_LOC, 220, REV_LOC_OSRS_220_ARCHIVE_REV, false) )
        flags |= RSCACHE_CONFIG_LOC_DECODE_OSRS_220;

    /* The Kronos client omits a byte its stock contemporaries write. Not
     * revision ordered, so only an explicit profile can say so. */
    if( RSCache_HasQuirk(cache, RSCACHE_QUIRK_KRONOS) )
        flags |= RSCACHE_CONFIG_LOC_DECODE_KRONOS;

    /* The codec decides the stream shape. An explicit pin from the revision
     * module wins -- that is the point of the pin. */
    int codec = RSCache_CodecVersionOr(
        cache,
        RSCACHE_TYPE_LOC,
        RSCache_IsRs2Dat2(cache) ? RSCACHE_CODEC_LOC_RS2 : RSCACHE_CODEC_LOC_OSRS);
    if( codec == RSCACHE_CODEC_LOC_RS2 || codec == RSCACHE_CODEC_LOC_RS2_727 ||
        codec == RSCACHE_CODEC_LOC_RS2_530 )
        flags |= RSCACHE_CONFIG_LOC_DECODE_RS2;

    if( codec == RSCACHE_CODEC_LOC_RS2_530 )
        flags |= RSCACHE_CONFIG_LOC_DECODE_RS2_530;

    if( codec == RSCACHE_CODEC_LOC_RS2 || codec == RSCACHE_CODEC_LOC_RS2_727 )
        flags |= RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS;

    /* ObjectDefinition.method7965 in the supplied 727 client reads the nested
     * opcode-1 model ids, opcode-24 animation, opcode-77/92 transforms and
     * opcode-106 animation alternatives with readBigSmart(). */
    if( codec == RSCACHE_CODEC_LOC_RS2_727 )
        flags |= RSCACHE_CONFIG_LOC_DECODE_LARGE_MODEL_IDS;

    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_LOC, 237, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
    {
        flags |= RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS;
        flags |= RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS;
    }
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_LOC, 242, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_LOC_DECODE_REV242_MULTI24;

    return flags;
}

/* The form a profile's locs are laid out in: its revision's slot, or the
 * legacy bridge when the profile has no revision. */
static const struct RSCache_OpForm*
loc_form_for_profile(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
    {
        const struct RSCache_OpForm* form = cache->rev->loc.loc;
        assert(form);
        assert(form->record_size == sizeof(struct RSCache_Dat2ConfigLoc));
        return form;
    }
    return loc_form_for_flags(loc_legacy_profile_flags(cache));
}

int
RSCache_Dat2ConfigLocFlags(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
        return loc_flags_for_form(loc_form_for_profile(cache));
    return loc_legacy_profile_flags(cache);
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

    RSCACHE_FREE(loc->model_table.shapes);
    if( loc->model_table.models )
    {
        for( int i = 0; i < loc->model_table.count; i++ )
        {
            RSCACHE_FREE(loc->model_table.models[i]);
        }
        RSCACHE_FREE(loc->model_table.models);
    }

    RSCACHE_FREE(loc->model_table.lengths);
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

    if( loc->params.values )
    {
        for( int i = 0; i < loc->params.count; i++ )
            RSCACHE_FREE(loc->params.values[i]);
        RSCACHE_FREE(loc->params.values);
    }
    RSCACHE_FREE(loc->params.keys);
    RSCACHE_FREE(loc->params.kinds);
}

void
RSCache_Dat2ConfigLocDecodeInplace(
    struct RSCache_Dat2ConfigLoc* loc,
    char* data,
    int data_size,
    int flags)
{
    assert(loc);
    struct RSCache_Buffer reader;
    RSCache_BufferInit(&reader, (uint8_t*)data, (uint32_t)data_size);
    RSCache_OpStreamDecode(loc_form_for_flags(flags), loc, &reader);
}

void
RSCache_Dat2ConfigLocInit(struct RSCache_Dat2ConfigLoc* loc)
{
    assert(loc);
    loc_set_defaults(loc);
}

uint32_t
RSCache_Dat2ConfigLocEncodeFlags(
    const struct RSCache_Dat2ConfigLoc* loc,
    int flags,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(loc);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(loc_form_for_flags(flags), loc, &buffer);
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
 * One opcode of a loc record, through the form `flags` names: the per-opcode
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
    unsigned flags)
{
    assert(loc);
    assert(buffer);
    const struct RSCache_OpForm* form = loc_form_for_flags((int)flags);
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
RSCache_Dat2ConfigLocFinish(
    struct RSCache_Dat2ConfigLoc* loc,
    unsigned flags)
{
    (void)flags;
    assert(loc);
    loc_finish_fixups(loc);
}

uint32_t
RSCache_Dat2ConfigLocEncodeBound(const struct RSCache_Dat2ConfigLoc* loc)
{
    /*
     * A ceiling, on the same principle as the npc bound: one flat allowance
     * covering every scalar opcode, then each variable-length part measured from
     * the record. 100 opcodes at worst 1 code byte plus 8 of payload is under 900,
     * so 2048 leaves better than a 2x margin.
     *
     * `test_opcode_codec` writes a canary past this bound and checks it on every
     * loc in the cache, so an inadequate figure fails the suite rather than
     * corrupting the heap.
     */
    uint32_t need = 2048u;
    int i;

    assert(loc);

    /* Opcode 1/5/6/7 carry one model list per shape; worst case g4 per id, plus a
     * shape byte and per-list count. */
    need += (uint32_t)loc->model_table.count * 8u + 4u;
    {
        const struct RSCache_Dat2ConfigLocModelTable* table = &loc->low_detail_model_table;
        need += 3u + (uint32_t)table->count * 2u;
        for( int j = 0; j < table->count; j++ )
            need += (uint32_t)table->lengths[j] * 5u;
    }
    if( loc->model_table.lengths )
    {
        for( i = 0; i < loc->model_table.count; i++ )
            need += (uint32_t)loc->model_table.lengths[i] * 4u + 2u;
    }
    need += (uint32_t)loc->recolor_count * 4u + 2u;
    need += (uint32_t)loc->retexture_count * 4u + 2u;
    need += (uint32_t)loc->transform_count * 2u + 8u;
    need += (uint32_t)loc->ambient_sound_id_count * 2u + 4u;
    need += (uint32_t)loc->random_seq_id_count * 4u + 4u;
    need += (uint32_t)loc->campaign_id_count * 2u + 4u;

    if( loc->name )
        need += (uint32_t)strlen(loc->name) + 2u;
    if( loc->desc )
        need += (uint32_t)strlen(loc->desc) + 2u;
    for( i = 0; i < 10; i++ )
    {
        if( loc->actions[i] )
            need += (uint32_t)strlen(loc->actions[i]) + 2u;
        if( loc->hidden_actions[i] )
            need += (uint32_t)strlen(loc->hidden_actions[i]) + 2u;
        else
            need += 8u; /* "Hidden" */
    }

    need += RSCache_EntityOpsBound(&loc->entity_ops);
    need += 1u + RSCache_BufferParamsBound(&loc->params);
    return need;
}
