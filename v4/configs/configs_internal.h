#ifndef V4_CONFIGS_INTERNAL_H
#define V4_CONFIGS_INTERNAL_H

/* configs/ alone. */
#include "configs/configs.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_soundscape.h"
#include "world/wev.h"

struct Configs
{
    struct ToriRS_TaskQueue* loads;
    struct TaskWorkers* workers;
    struct CacheMounts mounts; /* its build cache alone: the disk is the platform's */
    struct CacheProvider* provider;

    /* By id, made when asked for; seq_count is the cache's last id + 1, and one more is there. */
    struct ConfigsSeq** seqs;
    int seq_count;

    struct RS_Hitsplats hitsplats;
    struct RS_Healthbars healthbars;
    struct RS_Soundscapes soundscapes;
    struct WevConfigTable boats;

    int percent;
};

#endif
