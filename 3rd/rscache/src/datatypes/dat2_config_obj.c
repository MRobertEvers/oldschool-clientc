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
 * public API, forwarding to the forms the profile's revision names
 * (`cache->rev->obj.obj` to decode, `.obj_encode` to encode), and the record's
 * lifetime.
 *
 * The flag words (RSCACHE_CONFIG_OBJ_DECODE_*) and codec ids
 * (RSCACHE_CODEC_OBJ_*) survive only as NAMES OF FORMS for callers outside the
 * library -- opcode_codec.c's `flags_for`/`decode_op`, cachepack (which tests
 * the bits for "does this era have opcode 15/251/200"), dump_stats, tests.
 * Nothing below branches on a bit: a flag word is looked up whole in
 * k_obj_forms[].
 */

/**
 * The RS2 build at which obj model ids became varuint.
 *
 * From rsmv's `src/opcodes/typedef.jsonc`: `item_modelid` is
 * `{">=670":"varuint", ">=0":"ushort"}`. Read only by the legacy bridge.
 */
#define REV_OBJ_RS2_VARUINT_MODELS 670

#define OBJ_FLAGS_REV237                                                                           \
    (RSCACHE_CONFIG_OBJ_DECODE_REV237_ENTITY_OPS | RSCACHE_CONFIG_OBJ_DECODE_REV237_INT_MODEL_IDS)
#define OBJ_FLAGS_REV238 (OBJ_FLAGS_REV237 | RSCACHE_CONFIG_OBJ_DECODE_REV238_UNTRADEABLE)
#define OBJ_FLAGS_REV239 (OBJ_FLAGS_REV238 | RSCACHE_CONFIG_OBJ_DECODE_REV239_STACKABLE2)
#define OBJ_FLAGS_REV241 (OBJ_FLAGS_REV239 | RSCACHE_CONFIG_OBJ_DECODE_REV241_OP251)

/*
 * Every flag word RSCache_Dat2ConfigObjFlags can answer, with the codec id it
 * answers beside it, the form a record is decoded with and the form one is
 * encoded with. The RS2 words encode the OldSchool base layout: the pre-forms
 * encoder tested only the four OldSchool bits (EXCEPTIONS.md B23).
 */
static const struct
{
    int flags;
    int codec;
    const struct RSCache_OpForm* decode;
    const struct RSCache_OpForm* encode;
} k_obj_forms[] = {
    { 0, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v1, &obj_osrs_v1 },
    { OBJ_FLAGS_REV237, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v2, &obj_osrs_v2 },
    { OBJ_FLAGS_REV238, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v3, &obj_osrs_v3 },
    { OBJ_FLAGS_REV239, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v4, &obj_osrs_v4 },
    { OBJ_FLAGS_REV241, RSCACHE_CODEC_OBJ_DEFAULT, &obj_osrs_v5, &obj_osrs_v5 },
    { RSCACHE_CONFIG_OBJ_DECODE_RS2_530, RSCACHE_CODEC_OBJ_RS2_530, &obj_rs2_v1, &obj_osrs_v1 },
    { RSCACHE_CONFIG_OBJ_DECODE_RS2_634, RSCACHE_CODEC_OBJ_RS2_634, &obj_rs2_v2, &obj_osrs_v1 },
    { RSCACHE_CONFIG_OBJ_DECODE_RS2_BUILD670,
      RSCACHE_CODEC_OBJ_RS2_BUILD670,
      &obj_rs2_v3,
      &obj_osrs_v1 },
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

/* A revision's two slots -> their entry. */
static int
obj_entry_for_slots(const struct RSCache_ObjSlots* slots)
{
    assert(slots->obj);
    assert(slots->obj_encode);
    for( int i = 0; i < OBJ_FORM_COUNT; i++ )
    {
        if( k_obj_forms[i].decode == slots->obj && k_obj_forms[i].encode == slots->obj_encode )
            return i;
    }
    assert(!"obj slots name a decode/encode pair with no flag word");
    return 0;
}

/*
 * LEGACY-PROFILE BRIDGE -- delete when a NULL `cache->rev` is refused.
 *
 * A profile built by hand (RSCache_ProfileZero plus fields) has no revision
 * table, so its obj codec and flag word are derived the way the pre-forms code
 * derived them, verbatim: an RS2 dat2 cache at build 670+ is the varuint
 * codec, any `cache.codec[]` pin wins, a pinned RS2 codec is its own flag
 * word, and an OldSchool cache gains a bit per era from 237 to 241. Anything
 * else (dat1, unset game) is flags 0.
 */
struct ObjLegacyProfile
{
    int codec;
    int flags;
};

static struct ObjLegacyProfile
obj_legacy_profile(const struct RSCache* cache)
{
    struct ObjLegacyProfile out;
    int derived = RSCACHE_CODEC_OBJ_DEFAULT;

    assert(cache);
    if( RSCache_IsRs2Dat2(cache) &&
        RSCache_RevisionAtLeastRs2(
            cache,
            RSCACHE_TYPE_OBJ,
            REV_OBJ_RS2_VARUINT_MODELS,
            RSCACHE_GROUP_REVISION_UNKNOWN,
            false) )
        derived = RSCACHE_CODEC_OBJ_RS2_BUILD670;
    /* An explicit pin from the revision module wins. */
    out.codec = RSCache_CodecVersionOr(cache, RSCACHE_TYPE_OBJ, derived);
    out.flags = 0;

    if( out.codec == RSCACHE_CODEC_OBJ_RS2_BUILD670 )
        out.flags = RSCACHE_CONFIG_OBJ_DECODE_RS2_BUILD670;
    else if( out.codec == RSCACHE_CODEC_OBJ_RS2_634 )
        out.flags = RSCACHE_CONFIG_OBJ_DECODE_RS2_634;
    else if( out.codec == RSCACHE_CODEC_OBJ_RS2_530 )
        out.flags = RSCACHE_CONFIG_OBJ_DECODE_RS2_530;
    else if( RSCache_IsOsrs(cache) )
    {
        if( RSCache_RevisionAtLeastOsrs(
                cache, RSCACHE_TYPE_OBJ, 237, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        {
            out.flags |= RSCACHE_CONFIG_OBJ_DECODE_REV237_ENTITY_OPS;
            out.flags |= RSCACHE_CONFIG_OBJ_DECODE_REV237_INT_MODEL_IDS;
        }
        if( RSCache_RevisionAtLeastOsrs(
                cache, RSCACHE_TYPE_OBJ, 238, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
            out.flags |= RSCACHE_CONFIG_OBJ_DECODE_REV238_UNTRADEABLE;
        if( RSCache_RevisionAtLeastOsrs(
                cache, RSCACHE_TYPE_OBJ, 239, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
            out.flags |= RSCACHE_CONFIG_OBJ_DECODE_REV239_STACKABLE2;
        if( RSCache_RevisionAtLeastOsrs(
                cache, RSCACHE_TYPE_OBJ, 241, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
            out.flags |= RSCACHE_CONFIG_OBJ_DECODE_REV241_OP251;
    }
    return out;
}

/* The k_obj_forms[] entry a profile reads and writes objs with: its
 * revision's slots, or the legacy bridge when the profile has no revision. */
static int
obj_entry_for_profile(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
        return obj_entry_for_slots(&cache->rev->obj);
    return obj_entry_for_flags(obj_legacy_profile(cache).flags);
}

int
RSCache_Dat2ConfigObjCodecVersion(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
        return k_obj_forms[obj_entry_for_profile(cache)].codec;
    return obj_legacy_profile(cache).codec;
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
        k_obj_forms[obj_entry_for_profile(cache)].encode, object, out, out_capacity);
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
        k_obj_forms[obj_entry_for_profile(cache)].decode, object, buffer, buffer_size);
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
    const struct RSCache_OpForm* form = k_obj_forms[obj_entry_for_flags((int)flags)].decode;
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
    for( i = 0; i < object->params.count; i++ )
        RSCACHE_FREE(object->params.values[i]);
    RSCACHE_FREE(object->params.keys);
    RSCACHE_FREE(object->params.values);
    RSCACHE_FREE(object->params.kinds);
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
    return need;
}
