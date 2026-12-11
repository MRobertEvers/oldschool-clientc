#include "dat2_config_obj.h"
#include "../rscache_alloc.h"

#include "dat2_entity_ops.h"

#include "../forms/obj/obj_forms.h"
#include "../forms/parts/opstream.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The decoders and the encoder are canonical forms now: src/forms/obj/
 * (obj_osrs_v1..v5, obj_rs2_v1..v3 over the parts in obj_parts.c), run by the
 * opcode-stream driver (src/forms/parts/opstream.h). What stays here is the
 * public API, forwarding to the form the profile's revision names
 * (`cache->rev->obj.obj`, which decodes and encodes), and the record's
 * lifetime.
 *
 * The flag words (RSCACHE_CONFIG_OBJ_DECODE_*) and codec ids
 * (RSCACHE_CODEC_OBJ_*) survive only as NAMES OF FORMS for callers outside the
 * library -- opcode_codec.c's `flags_for`/`decode_op`, cachepack (which tests
 * the bits for "does this era have opcode 15/251/200"), dump_stats, tests.
 * Nothing below branches on a bit: a flag word is looked up whole in
 * k_obj_forms[].
 */

#define OBJ_FLAGS_REV237                                                                           \
    (RSCACHE_CONFIG_OBJ_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_OBJ_DECODE_REV237_INT_MODEL_IDS)
#define OBJ_FLAGS_REV238 (OBJ_FLAGS_REV237 | RSCACHE_CONFIG_OBJ_DECODE_REV238_UNTRADEABLE)
#define OBJ_FLAGS_REV239 (OBJ_FLAGS_REV238 | RSCACHE_CONFIG_OBJ_DECODE_REV239_STACKABLE2)
#define OBJ_FLAGS_REV241 (OBJ_FLAGS_REV239 | RSCACHE_CONFIG_OBJ_DECODE_REV241_OP251)

/*
 * Every flag word RSCache_Dat2ConfigObjFlags can answer, with the codec id it
 * answers beside it and the form a record is decoded and encoded with. The RS2
 * words used to encode the OldSchool base layout (no RS2 obj encoder existed:
 * EXCEPTIONS.md B23, bug O3); each RS2 form now writes its own layout.
 */
static const struct
{
    int flags;
    int codec;
    const struct RSCache_OpForm* form;
} k_obj_forms[] = {
    { 0, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v1 },
    { OBJ_FLAGS_REV237, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v2 },
    { OBJ_FLAGS_REV238, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v3 },
    { OBJ_FLAGS_REV239, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v4 },
    { OBJ_FLAGS_REV241, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v5 },
    { RSCACHE_CONFIG_OBJ_DECODE_RS2_530, RSCACHE_CODEC_OBJ_RS2_530, &obj_rs2_v1 },
    { RSCACHE_CONFIG_OBJ_DECODE_RS2_634, RSCACHE_CODEC_OBJ_RS2_634, &obj_rs2_v2 },
    { RSCACHE_CONFIG_OBJ_DECODE_RS2_BUILD670, RSCACHE_CODEC_OBJ_RS2_BUILD670, &obj_rs2_v3 },
};

#define OBJ_FORM_COUNT ((int)(sizeof(k_obj_forms) / sizeof(k_obj_forms[0])))

/* A flag word -> its entry. Every word a caller holds came from
 * RSCache_Dat2ConfigObjFlags; any other is a contract violation. */
static int
obj_entry_for_flags(int flags)
{
    for( int i = 0; i < OBJ_FORM_COUNT; i++ )
    {
        if( k_obj_forms[i].flags == flags )
            return i;
    }
    assert(!"not a flag word RSCache_Dat2ConfigObjFlags answers");
    return 0;
}

/* A revision's slot -> its entry. */
static int
obj_entry_for_slots(const struct RSCache_ObjSlots* slots)
{
    assert(slots->obj);
    for( int i = 0; i < OBJ_FORM_COUNT; i++ )
    {
        if( k_obj_forms[i].form == slots->obj )
            return i;
    }
    assert(!"obj slot names a form with no flag word");
    return 0;
}

/* The k_obj_forms[] entry a profile reads and writes objs with: its
 * revision's slots. */
static int
obj_entry_for_profile(const struct RSCache* cache)
{
    return obj_entry_for_slots(&RSCache_ProfileRev(cache)->obj);
}

int
RSCache_Dat2ConfigObjCodecVersion(const struct RSCache* cache)
{
    assert(cache);
    return k_obj_forms[obj_entry_for_profile(cache)].codec;
}

int
RSCache_Dat2ConfigObjFlags(const struct RSCache* cache)
{
    assert(cache);
    return k_obj_forms[obj_entry_for_profile(cache)].flags;
}

static uint32_t
obj_encode_with(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigObj* object,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;

    assert(object);
    assert(out);
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(form, object, &buffer);
}

uint32_t
RSCache_Dat2ConfigObjEncode(
    const struct RSCache_Dat2ConfigObj* object,
    uint8_t* out,
    uint32_t out_capacity)
{
    return obj_encode_with(&obj_osrs_v1, object, out, out_capacity);
}

uint32_t
RSCache_Dat2ConfigObjEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigObj* object,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(cache);
    return obj_encode_with(
        k_obj_forms[obj_entry_for_profile(cache)].form, object, out, out_capacity);
}

void
RSCache_Dat2ConfigObjInit(struct RSCache_Dat2ConfigObj* object)
{
    assert(object);
    obj_set_defaults(object);
}

static void
obj_decode_with(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigObj* object,
    char* data,
    int data_size)
{
    struct RSCache_Buffer buffer;

    assert(object);
    RSCache_BufferInit(&buffer, (uint8_t*)(data), (uint32_t)(data_size));
    /* The form inits the record (its record_init) and sets `_consumed`. */
    RSCache_OpStreamDecode(form, object, &buffer);
}

struct RSCache_Dat2ConfigObj*
RSCache_Dat2ConfigObjNewDecode(
    char* buffer,
    int buffer_size)
{
    struct RSCache_Dat2ConfigObj* object = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigObj));
    assert(object);
    /* No Init here: the decode inits, and a second Init's memset dropped the
     * first one's "null" name -- 5 bytes leaked per obj decoded. */
    obj_decode_with(&obj_osrs_v1, object, buffer, buffer_size);
    return object;
}

struct RSCache_Dat2ConfigObj*
RSCache_Dat2ConfigObjNewDecodeProfile(
    const struct RSCache* cache,
    char* buffer,
    int buffer_size)
{
    struct RSCache_Dat2ConfigObj* object;

    assert(cache);
    object = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigObj));
    assert(object);
    /* The decode inits (see RSCache_Dat2ConfigObjNewDecode). */
    obj_decode_with(
        k_obj_forms[obj_entry_for_profile(cache)].form, object, buffer, buffer_size);
    return object;
}

void
RSCache_Dat2ConfigObjDecodeInplace(
    struct RSCache_Dat2ConfigObj* object,
    char* data,
    int data_size)
{
    obj_decode_with(&obj_osrs_v1, object, data, data_size);
}

bool
RSCache_Dat2ConfigObjDecodeOp(
    struct RSCache_Dat2ConfigObj* object,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    const struct RSCache_OpForm* form = k_obj_forms[obj_entry_for_flags((int)flags)].form;
    struct RSCache_OpState state;

    assert(object);
    assert(buffer);
    RSCache_OpStateInit(&state, form);
    return RSCache_OpStreamDecodeOp(form, object, opcode, buffer, &state);
}

void
RSCache_Dat2ConfigObjFreeInplace(struct RSCache_Dat2ConfigObj* object)
{
    int i;

    if( !object )
        return;

    RSCACHE_FREE(object->name);
    RSCACHE_FREE(object->examine);
    RSCACHE_FREE(object->recolors_from);
    RSCACHE_FREE(object->recolors_to);
    RSCACHE_FREE(object->retextures_from);
    RSCACHE_FREE(object->retextures_to);
    RSCACHE_FREE(object->op161);
    for( i = 0; i < 5; i++ )
    {
        RSCACHE_FREE(object->actions[i]);
        RSCACHE_FREE(object->hidden_actions[i]);
        RSCACHE_FREE(object->if_actions[i]);
        if( object->sub_actions[i] )
        {
            for( int j = 0; j < 20; j++ )
                RSCACHE_FREE(object->sub_actions[i][j]);
            RSCACHE_FREE(object->sub_actions[i]);
        }
    }
    RSCache_EntityOpsFreeInplace(&object->entity_ops);
    obj_params_release(&object->params);
    obj_raw_release(&object->raw_ops);
}

void
RSCache_Dat2ConfigObjFree(struct RSCache_Dat2ConfigObj* object)
{
    if( !object )
        return;
    RSCache_Dat2ConfigObjFreeInplace(object);
    RSCACHE_FREE(object);
}

uint32_t
RSCache_Dat2ConfigObjEncodeBound(const struct RSCache_Dat2ConfigObj* object)
{
    /*
     * Same shape as the npc and loc bounds: one flat allowance covering all 82
     * scalar opcodes, then every variable-length part measured from the record.
     * Checked against a canary on every obj in the cache by `test_opcode_codec`.
     */
    uint32_t need = 2048u;
    int i;

    assert(object);

    need += (uint32_t)object->recolor_count * 4u + 2u;
    need += (uint32_t)object->retexture_count * 4u + 2u;
    /* Opcode 161's list: its code, a u16 count and u16 ids. The pre-fix bound
     * left it out, so a long list wrote past the bound. */
    need += 3u + (uint32_t)(object->op161_count > 0 ? object->op161_count : 0) * 2u;

    if( object->name )
        need += (uint32_t)strlen(object->name) + 2u;
    if( object->examine )
        need += (uint32_t)strlen(object->examine) + 2u;
    for( i = 0; i < 5; i++ )
    {
        if( object->actions[i] )
            need += (uint32_t)strlen(object->actions[i]) + 2u;
        if( object->hidden_actions[i] )
            need += (uint32_t)strlen(object->hidden_actions[i]) + 2u;
        if( object->if_actions[i] )
            need += (uint32_t)strlen(object->if_actions[i]) + 2u;
        need += 3u; /* opcode 43, its op index and terminator, even when empty */
        if( object->sub_actions[i] )
        {
            for( int sub = 0; sub < 20; sub++ )
            {
                if( object->sub_actions[i][sub] )
                    need += (uint32_t)strlen(object->sub_actions[i][sub]) + 4u;
            }
        }
    }

    need += RSCache_EntityOpsBound(&object->entity_ops);
    need += 1u + RSCache_BufferParamsBound(&object->params);
    /* The kept payloads: each a code byte and its bytes. */
    for( i = 0; i < object->raw_ops.count; i++ )
        need += 1u + (uint32_t)(object->raw_ops.ops[i].size > 0 ? object->raw_ops.ops[i].size : 0);
    return need;
}
