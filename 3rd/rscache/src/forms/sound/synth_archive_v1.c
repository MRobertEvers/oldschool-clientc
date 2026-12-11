/*
 * synth_archive_v1 — one effect record filling the whole span: a dat2 sound
 * effect archive (or its group's file 0), and any lone record a caller hands
 * around (the task worker ships effects to a thread this way, whatever cache
 * they came from).
 */

#include "synth_parts.h"

#include "../../rscache_alloc.h"

#include <assert.h>
#include <string.h>

static struct RSCache_SoundEffect*
synth_archive_v1_effect_decode(
    const struct RSCache_SynthForm* form,
    char* data,
    int data_size)
{
    struct RSCache_SoundEffect* effect;
    struct RSCache_Buffer buffer;

    assert(form);
    if( data_size <= 0 )
        return NULL;
    assert(data);

    effect = RSCACHE_MALLOC(sizeof(*effect));
    assert(effect);
    memset(effect, 0, sizeof(*effect));
    effect->id = -1;

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    if( !synth_effect_get(form, effect, &buffer) )
    {
        RSCache_SoundEffectFree(effect);
        return NULL;
    }
    effect->_consumed = (int)buffer.position;
    return effect;
}

static uint32_t
synth_archive_v1_effect_encode(
    const struct RSCache_SynthForm* form,
    const struct RSCache_SoundEffect* effect,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;

    assert(form);
    assert(effect);
    assert(out);
    if( out_capacity < synth_effect_bound(effect) )
        return 0;
    RSCache_BufferInit(&buffer, out, out_capacity);
    synth_effect_put(form, effect, &buffer);
    return RSCache_BufferLength(&buffer);
}

const struct RSCache_SynthPack RSCACHE_SYNTH_ARCHIVE_V1 = {
    .name = "synth_archive_v1",
    .effect_decode = synth_archive_v1_effect_decode,
    .effect_encode = synth_archive_v1_effect_encode,
};
