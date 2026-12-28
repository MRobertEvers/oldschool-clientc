/*
 * The provider's seam with the sealed tasks its audio loads await: a sound
 * that has a deadline. A file of its own so that the provider
 * (cache_provider.c) names no runtime, and a worker program links it without.
 */
#include "task/workers/task_workers.h"
#include "task/kinds/task_sound_render.h"
#include "engine/cache_provider.h"

#include <assert.h>

bool
CacheProvider_SoundRenderFinish(
    struct CacheProvider* provider,
    int sound_id)
{
    assert(provider);
    if( CacheProvider_SoundHas(provider, sound_id) )
        return true;
    assert(provider->coop);
    return CoopBridge_FinishNow(provider->coop, COOP_KIND_SOUND_RENDER, CoopSoundRender_Share(sound_id)) &&
           CacheProvider_SoundHas(provider, sound_id);
}
