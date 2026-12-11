#include "dat2_config_idk.h"
#include "../rscache_alloc.h"

#include "../forms/misc/idk_forms.h"
#include "../forms/parts/opstream.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"
#include "dat2_configs.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct RSCache_Dat2ConfigIdk*
RSCache_Dat2ConfigIdkNewDecode(
    char* buffer,
    int buffer_size)
{
    struct RSCache_Dat2ConfigIdk* idk = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigIdk));
    assert(idk);

    RSCache_Dat2ConfigIdkDecodeInplace(idk, buffer, buffer_size);
    return idk;
}

void
RSCache_Dat2ConfigIdkFreeInplace(struct RSCache_Dat2ConfigIdk* idk)
{
    /* A deallocator: NULL is a no-op. */
    if( !idk )
        return;
    RSCACHE_FREE(idk->model_ids);
    RSCACHE_FREE(idk->recolors_from);
    RSCACHE_FREE(idk->recolors_to);
    RSCACHE_FREE(idk->retextures_from);
    RSCACHE_FREE(idk->retextures_to);
    idk->model_ids = NULL;
    idk->recolors_from = NULL;
    idk->recolors_to = NULL;
    idk->retextures_from = NULL;
    idk->retextures_to = NULL;
}

void
RSCache_Dat2ConfigIdkFree(struct RSCache_Dat2ConfigIdk* idk)
{
    if( !idk )
        return;
    /* The arrays too: this freed only the struct, so every identkit the
     * client's build cache dropped leaked its model and recolour lists. */
    RSCache_Dat2ConfigIdkFreeInplace(idk);
    RSCACHE_FREE(idk);
}

void
RSCache_Dat2ConfigIdkInit(struct RSCache_Dat2ConfigIdk* idk)
{
    idk_set_defaults(idk);
}

static const struct RSCache_OpForm*
idk_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->misc.idk;
    assert(form);
    return form;
}

static uint32_t
idk_encode_with(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigIdk* idk,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(idk);
    assert(out);
    assert(out_capacity >= RSCache_Dat2ConfigIdkEncodeBound(idk));

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(form, idk, &buffer);
}

uint32_t
RSCache_Dat2ConfigIdkEncode(
    const struct RSCache_Dat2ConfigIdk* idk,
    uint8_t* out,
    uint32_t out_capacity)
{
    return idk_encode_with(&idk_osrs_v1, idk, out, out_capacity);
}

uint32_t
RSCache_Dat2ConfigIdkEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigIdk* idk,
    uint8_t* out,
    uint32_t out_capacity)
{
    return idk_encode_with(idk_form_for_profile(cache), idk, out, out_capacity);
}

bool
RSCache_Dat2ConfigIdkDecodeOp(
    struct RSCache_Dat2ConfigIdk* idk,
    int opcode,
    struct RSCache_Buffer* buffer)
{
    /* No era-dependent opcode in this type: every identkit form decodes the
     * same codes, and an unknown one stops (its width is unknown). */
    struct RSCache_OpState state;
    assert(idk);
    assert(buffer);
    RSCache_OpStateInit(&state, &idk_osrs_v1);
    return RSCache_OpStreamDecodeOp(&idk_osrs_v1, idk, opcode, buffer, &state);
}

void
RSCache_Dat2ConfigIdkDecodeInplace(
    struct RSCache_Dat2ConfigIdk* idk,
    char* buffer,
    int buffer_size)
{
    struct RSCache_Buffer rsbuf;

    RSCache_BufferInit(&rsbuf, (uint8_t*)buffer, (uint32_t)(buffer_size));
    /* The form inits the record and sets `_consumed`. */
    RSCache_OpStreamDecode(&idk_osrs_v1, idk, &rsbuf);
}

uint32_t
RSCache_Dat2ConfigIdkEncodeBound(const struct RSCache_Dat2ConfigIdk* idk)
{
    /* Opcodes 1/3 are tiny; the variable parts are the model list, the recolour
     * and retexture pairs, and the ten if-model slots. Worst case g4 per model. */
    uint32_t need = 64u;

    assert(idk);
    need += (uint32_t)idk->model_ids_count * 4u + 2u;
    need += (uint32_t)idk->recolor_count * 4u + 2u;
    need += (uint32_t)idk->retexture_count * 4u + 2u;
    need += 10u * 5u;
    return need;
}
