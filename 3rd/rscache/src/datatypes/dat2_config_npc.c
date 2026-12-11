#include "dat2_config_npc.h"
#include "../rscache_alloc.h"

#include "dat2_entity_ops.h"

#include "../forms/npc/npc_forms.h"
#include "../forms/parts/opstream.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The decoders and the encoder are canonical forms now: src/forms/npc/
 * (npc_osrs_v1..v9, npc_rs2_v1..v2 over the parts in npc_parts.c), run by the
 * opcode-stream driver (src/forms/parts/opstream.h). What stays here is the
 * public API, forwarding to the form the profile's revision names
 * (`cache->rev->npc.npc`), and the record's lifetime.
 *
 * The era flags word survives as a NAME for a form, because callers outside
 * this area still speak it (src/opcode_codec.c's per-opcode protocol, the map
 * editor, tools/dump_stats, cachepack): RSCache_Dat2ConfigNpcFlags,
 * RSCache_Dat2ConfigNpcDecodeOp and RSCache_Dat2ConfigNpcFinish translate it
 * through the table below. Nothing inside the library branches on a flag bit.
 */

/* Flags word <-> form, and the form's post-decode fix-up for the per-opcode
 * path (the whole-record path runs the form's own `finish`). The flags column
 * is exactly what the pre-forms RSCache_Dat2ConfigNpcFlags could return. */
static const struct
{
    unsigned flags;
    const struct RSCache_OpForm* form;
    void (*fixup)(struct RSCache_Dat2ConfigNpc* npc);
} k_npc_flag_forms[] = {
    { 0u, &npc_osrs_v1, NULL },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS, &npc_osrs_v2, NULL },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT,
      &npc_osrs_v3,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT |
          RSCACHE_CONFIG_NPC_DECODE_REV233_OP111,
      &npc_osrs_v4,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT |
          RSCACHE_CONFIG_NPC_DECODE_REV233_OP111 | RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS,
      &npc_osrs_v5,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT |
          RSCACHE_CONFIG_NPC_DECODE_REV233_OP111 | RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS |
          RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP,
      &npc_osrs_v6,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT |
          RSCACHE_CONFIG_NPC_DECODE_REV233_OP111 | RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS |
          RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP | RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS,
      &npc_osrs_v7,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT |
          RSCACHE_CONFIG_NPC_DECODE_REV233_OP111 | RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS |
          RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP | RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS |
          RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS,
      &npc_osrs_v8,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS | RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT |
          RSCACHE_CONFIG_NPC_DECODE_REV233_OP111 | RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS |
          RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP | RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS |
          RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS |
          RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_NPC_DECODE_REV241_RECOLOR_ALL,
      &npc_osrs_v9,
      npc_footprint_default },
    { RSCACHE_CONFIG_NPC_DECODE_RS2, &npc_rs2_v1, NULL },
    { RSCACHE_CONFIG_NPC_DECODE_RS2_BUILD669, &npc_rs2_v2, NULL },
};

#define NPC_FLAG_FORM_COUNT ((int)(sizeof(k_npc_flag_forms) / sizeof(k_npc_flag_forms[0])))

static int
npc_flag_form_index(unsigned flags)
{
    for( int i = 0; i < NPC_FLAG_FORM_COUNT; i++ )
    {
        if( k_npc_flag_forms[i].flags == flags )
            return i;
    }
    /* Not a word RSCache_Dat2ConfigNpcFlags returns: the caller built one. */
    assert(!"npc flags word names no npc form");
    return 0;
}

static unsigned
npc_flags_for_form(const struct RSCache_OpForm* form)
{
    for( int i = 0; i < NPC_FLAG_FORM_COUNT; i++ )
    {
        if( k_npc_flag_forms[i].form == form )
            return k_npc_flag_forms[i].flags;
    }
    /* A revision's `npc.npc` slot names a form with no flags word. */
    assert(!"npc form has no flags word");
    return 0u;
}

/**
 * The RS2 build at which npc model ids became varuint.
 *
 * From rsmv's `src/opcodes/npcs.jsonc`, which gates opcode 0x01 and 0x3C on
 * `buildnr >= 669`. Everything else that separates the two RS2 npc streams
 * moves at the same time, so one threshold selects the whole layout.
 */
#define REV_NPC_RS2_VARUINT_MODELS 669

/*
 * LEGACY-PROFILE BRIDGE -- delete when a NULL `cache->rev` is refused.
 *
 * A profile built by hand (RSCache_ProfileZero plus fields) has no revision
 * table, so its form is derived the way the pre-forms code derived its flags
 * word, verbatim: the codec (RS2 dat2 at build 669+, or a `cache.codec[]` pin
 * to RSCACHE_CODEC_NPC_RS2_BUILD669) picks the build-669 stream; anything not
 * OldSchool takes the RS2 opcode set (incl. dat1 and unset-game profiles: the
 * D16 trap is comparing an RS2 revision against OldSchool thresholds); an
 * OldSchool profile climbs the 210 .. 241 ladder, the head-icon gate
 * defaulting to the modern shape when nothing identifies the cache. A pin to
 * RSCACHE_CODEC_NPC_OSRS / _RS2 never changed anything (only the build-669 id
 * was ever tested), and still does not.
 */
static unsigned
npc_legacy_profile_flags(const struct RSCache* cache)
{
    assert(cache);

    int codec = RSCACHE_CODEC_NPC_OSRS;
    if( RSCache_IsRs2Dat2(cache) )
    {
        codec = RSCache_RevisionAtLeastRs2(
                    cache,
                    RSCACHE_TYPE_NPC,
                    REV_NPC_RS2_VARUINT_MODELS,
                    RSCACHE_GROUP_REVISION_UNKNOWN,
                    false)
                    ? RSCACHE_CODEC_NPC_RS2_BUILD669
                    : RSCACHE_CODEC_NPC_RS2;
    }
    if( RSCache_CodecVersionOr(cache, RSCACHE_TYPE_NPC, codec) == RSCACHE_CODEC_NPC_RS2_BUILD669 )
        return RSCACHE_CONFIG_NPC_DECODE_RS2_BUILD669;

    if( !RSCache_IsOsrs(cache) )
        return RSCACHE_CONFIG_NPC_DECODE_RS2;

    unsigned flags = 0;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 210, RSCACHE_NPC_ARCHIVE_REV_210, true) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 231, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 233, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV233_OP111;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 234, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 235, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 236, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 237, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
    {
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS;
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS;
    }
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 241, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV241_RECOLOR_ALL;

    return flags;
}

/* The form a profile's npc records are laid out in: its revision's slot, or
 * the legacy bridge when the profile has no revision. */
static const struct RSCache_OpForm*
npc_form_for_profile(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
    {
        const struct RSCache_OpForm* form = cache->rev->npc.npc;
        assert(form);
        assert(form->record_size == sizeof(struct RSCache_Dat2ConfigNpc));
        return form;
    }
    return k_npc_flag_forms[npc_flag_form_index(npc_legacy_profile_flags(cache))].form;
}

int
RSCache_Dat2ConfigNpcFlags(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
        return (int)npc_flags_for_form(npc_form_for_profile(cache));
    return (int)npc_legacy_profile_flags(cache);
}

uint32_t
RSCache_Dat2ConfigNpcEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigNpc* npc,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(cache);
    assert(npc);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    /* The form's encode_check refuses out-of-range movement sounds / volume
     * (returns 0 having written nothing), as the encoder always did. */
    return RSCache_OpStreamEncode(npc_form_for_profile(cache), npc, &buffer);
}

void
RSCache_Dat2ConfigNpcInit(struct RSCache_Dat2ConfigNpc* npc)
{
    assert(npc);
    npc_set_defaults(npc);
}

void
RSCache_Dat2ConfigNpcFinish(
    struct RSCache_Dat2ConfigNpc* npc,
    unsigned flags)
{
    assert(npc);
    void (*fixup)(struct RSCache_Dat2ConfigNpc*) = k_npc_flag_forms[npc_flag_form_index(flags)].fixup;
    if( fixup )
        fixup(npc);
}

bool
RSCache_Dat2ConfigNpcDecodeOp(
    struct RSCache_Dat2ConfigNpc* npc,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    assert(npc);
    assert(buffer);
    const struct RSCache_OpForm* form = k_npc_flag_forms[npc_flag_form_index(flags)].form;

    struct RSCache_OpState state;
    RSCache_OpStateInit(&state, form);
    if( !RSCache_OpFormRow(form, opcode) )
    {
        /* The driver leaves an unlisted code to the caller's loop; this entry
         * point always answered it the way the whole-record decode does
         * (`_consumed` just past the code, the debug line on request). */
        state.code = opcode;
        state.code_offset = buffer->position ? buffer->position - 1 : 0;
        form->unknown(npc, buffer, &state);
        return false;
    }
    return RSCache_OpStreamDecodeOp(form, npc, opcode, buffer, &state);
}

struct RSCache_Dat2ConfigNpc*
RSCache_Dat2ConfigNpcNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    assert(cache);
    assert(data);
    struct RSCache_Dat2ConfigNpc* npc = RSCACHE_CALLOC(1, sizeof(struct RSCache_Dat2ConfigNpc));
    assert(npc);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)(data), (uint32_t)(data_size));
    /* The form applies the defaults (record_init), sets `_consumed` and runs
     * the post-decode fix-ups (finish). */
    RSCache_OpStreamDecode(npc_form_for_profile(cache), npc, &buffer);
    return npc;
}

void
RSCache_Dat2ConfigNpcFreeInplace(struct RSCache_Dat2ConfigNpc* npc)
{
    if( !npc )
        return;

    RSCACHE_FREE(npc->name);
    RSCACHE_FREE(npc->desc);
    RSCACHE_FREE(npc->models);
    RSCACHE_FREE(npc->recolor_to_find);
    RSCACHE_FREE(npc->recolor_to_replace);
    RSCACHE_FREE(npc->retexture_to_find);
    RSCACHE_FREE(npc->retexture_to_replace);
    RSCACHE_FREE(npc->chathead_models);
    RSCACHE_FREE(npc->head_icon_archive_ids);
    RSCACHE_FREE(npc->head_icon_sprite_index);
    RSCACHE_FREE(npc->actions[0]);
    RSCACHE_FREE(npc->actions[1]);
    RSCACHE_FREE(npc->actions[2]);
    RSCACHE_FREE(npc->actions[3]);
    RSCACHE_FREE(npc->actions[4]);
    for( int i = 0; i < 5; i++ )
        RSCACHE_FREE(npc->hidden_actions[i]);
    RSCACHE_FREE(npc->configs);
    RSCache_EntityOpsFreeInplace(&npc->entity_ops);
    for( int i = 0; i < npc->params.count; i++ )
        RSCACHE_FREE(npc->params.values[i]);
    RSCACHE_FREE(npc->params.keys);
    RSCACHE_FREE(npc->params.values);
    RSCACHE_FREE(npc->params.kinds);
}

void
RSCache_Dat2ConfigNpcFree(struct RSCache_Dat2ConfigNpc* npc)
{
    if( !npc )
        return;
    RSCache_Dat2ConfigNpcFreeInplace(npc);
    RSCACHE_FREE(npc);
}

void
RSCache_Dat2ConfigNpcPrint(const struct RSCache_Dat2ConfigNpc* npc)
{
    printf("NPC Type Information:\n");
    printf("====================\n");

    // Print name
    printf("Name: %s\n", npc->name ? npc->name : "NULL");

    // Print models
    printf("Models (%d): ", npc->models_count);
    if( npc->models )
    {
        for( int i = 0; i < npc->models_count; i++ )
        {
            printf("%d ", npc->models[i]);
        }
    }
    printf("\n");

    // Print chathead_models
    printf("Chathead Models (%d): ", npc->chathead_models_count);
    if( npc->chathead_models )
    {
        for( int i = 0; i < npc->chathead_models_count; i++ )
        {
            printf("%d ", npc->chathead_models[i]);
        }
    }
    printf("\n");

    // Print animations
    printf("Animations:\n");
    printf("  Standing: %d\n", npc->standing_animation);
    printf("  Walking: %d\n", npc->walking_animation);
    printf("  Idle Rotate Left: %d\n", npc->idle_rotate_left_animation);
    printf("  Idle Rotate Right: %d\n", npc->idle_rotate_right_animation);
    printf("  Rotate 180: %d\n", npc->rotate180_animation);
    printf("  Rotate Left: %d\n", npc->rotate_left_animation);
    printf("  Rotate Right: %d\n", npc->rotate_right_animation);
    printf("  Run: %d\n", npc->run_animation);
    printf("  Run Rotate 180: %d\n", npc->run_rotate180_animation);
    printf("  Run Rotate Left: %d\n", npc->run_rotate_left_animation);
    printf("  Run Rotate Right: %d\n", npc->run_rotate_right_animation);
    printf("  Crawl: %d\n", npc->crawl_animation);
    printf("  Crawl Rotate 180: %d\n", npc->crawl_rotate180_animation);
    printf("  Crawl Rotate Left: %d\n", npc->crawl_rotate_left_animation);
    printf("  Crawl Rotate Right: %d\n", npc->crawl_rotate_right_animation);

    // Print actions
    printf("Actions:\n");
    for( int i = 0; i < 5; i++ )
    {
        printf("  Action %d: %s\n", i + 30, npc->actions[i] ? npc->actions[i] : "NULL");
    }

    // Print recoloring info
    printf("Recoloring (%d pairs):\n", npc->recolor_count);
    if( npc->recolor_to_find && npc->recolor_to_replace )
    {
        for( int i = 0; i < npc->recolor_count; i++ )
        {
            printf("  %d -> %d\n", npc->recolor_to_find[i], npc->recolor_to_replace[i]);
        }
    }

    // Print retexturing info
    printf("Retexturing (%d pairs):\n", npc->retexture_count);
    if( npc->retexture_to_find && npc->retexture_to_replace )
    {
        for( int i = 0; i < npc->retexture_count; i++ )
        {
            printf("  %d -> %d\n", npc->retexture_to_find[i], npc->retexture_to_replace[i]);
        }
    }

    // Print other properties
    printf("Properties:\n");
    printf("  Size: %d\n", npc->size);
    printf("  Combat Level: %d\n", npc->combat_level);
    printf("  Width Scale: %d\n", npc->width_scale);
    printf("  Height Scale: %d\n", npc->height_scale);
    printf("  Ambient: %d\n", npc->ambient);
    printf("  Contrast: %d\n", npc->contrast);

    // Print flags
    printf("Flags:\n");
    printf("  Is Minimap Visible: %s\n", npc->is_minimap_visible ? "true" : "false");
    printf("  Has Render Priority: %s\n", npc->has_render_priority ? "true" : "false");
    printf("  Is Interactable: %s\n", npc->is_interactable ? "true" : "false");
    printf("  Rotation Flag: %s\n", npc->rotation_flag ? "true" : "false");
    printf("  Is Pet: %s\n", npc->is_pet ? "true" : "false");
    printf("  Low Priority Follower Ops: %s\n", npc->low_priority_follower_ops ? "true" : "false");

    // Print special integers
    printf("Special Integers:\n");
    printf("  Rotation Speed: %d\n", npc->rotation_speed);
    printf("  Height: %d\n", npc->height);
    printf("  Category: %d\n", npc->category);
    printf("  Stats:\n");
    printf("    Stat 0: %d\n", npc->stats[0]);
    printf("    Stat 1: %d\n", npc->stats[1]);
    printf("    Stat 2: %d\n", npc->stats[2]);
    printf("    Stat 3: %d\n", npc->stats[3]);
    printf("    Stat 4: %d\n", npc->stats[4]);
    printf("    Stat 5: %d\n", npc->stats[5]);

    // Print configs
    printf("Configs (%d elements): ", npc->configs_count);
    if( npc->configs )
    {
        for( int i = 0; i < npc->configs_count; i++ )
        {
            printf("%d ", npc->configs[i]);
        }
    }
    printf("\n");

    // Print params
    printf("Params (%d entries):\n", npc->params.count);
    for( int i = 0; i < npc->params.count; i++ )
    {
        printf("  Key: %d, Value: ", npc->params.keys[i]);
        if( npc->params.kinds[i] == RSCACHE_PARAM_STRING )
        {
            printf("\"%s\" (string)\n", (char*)npc->params.values[i]);
        }
        else if( npc->params.kinds[i] == RSCACHE_PARAM_LONG )
        {
            printf("%lld (long)\n", (long long)*(int64_t*)npc->params.values[i]);
        }
        else
        {
            printf("%d (integer)\n", *(int*)npc->params.values[i]);
        }
    }
    printf("\n");
}
uint32_t
RSCache_Dat2ConfigNpcEncodeBound(const struct RSCache_Dat2ConfigNpc* npc)
{
    /*
     * A ceiling, not an exact size, and deliberately so: this type has 98 opcodes
     * and several are era-gated, so an exact figure would have to reproduce the
     * encoder's whole branch structure and would go stale the next time an opcode
     * is added. Instead the scalar opcodes get one flat allowance large enough for
     * all of them, and every *variable-length* part is measured from the record.
     *
     * The flat part: 98 opcodes at worst 1 byte of code plus 8 of payload is under
     * 900, so 2048 is roughly a 2x margin and still trivial next to a record.
     *
     * Adequacy is not taken on trust — `test_opcode_codec` writes a canary past
     * the bound and checks it on every npc in the cache, so a record that outgrew
     * this would fail the suite rather than corrupt the heap.
     */
    uint32_t need = 2048u;
    int i;

    assert(npc);

    /* Model id arrays: worst case g4 per entry, plus a count byte and opcode. */
    need += (uint32_t)npc->models_count * 4u + 2u;
    need += (uint32_t)npc->chathead_models_count * 4u + 2u;
    /* Recolour and retexture pairs: two u16 each. */
    need += (uint32_t)npc->recolor_count * 4u + 2u;
    need += (uint32_t)npc->retexture_count * 4u + 2u;
    /* Head icons: a u16 pair per entry in the widest shape. */
    need += (uint32_t)npc->head_icon_count * 6u + 2u;
    /* The varp/varbit config list: a u16 per entry, plus its header. */
    need += (uint32_t)npc->configs_count * 2u + 8u;

    if( npc->name )
        need += (uint32_t)strlen(npc->name) + 2u;
    if( npc->desc )
        need += (uint32_t)strlen(npc->desc) + 2u;
    for( i = 0; i < 5; i++ )
    {
        if( npc->actions[i] )
            need += (uint32_t)strlen(npc->actions[i]) + 2u;
        if( npc->hidden_actions[i] )
            need += (uint32_t)strlen(npc->hidden_actions[i]) + 2u;
    }

    need += RSCache_EntityOpsBound(&npc->entity_ops);
    need += 1u + RSCache_BufferParamsBound(&npc->params);
    return need;
}
