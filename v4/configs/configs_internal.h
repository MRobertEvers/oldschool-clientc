#ifndef V4_CONFIGS_INTERNAL_H
#define V4_CONFIGS_INTERNAL_H

/* configs/ alone. */
#include "configs/configs.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat2/dat2_buildcache.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_soundscape.h"
#include "world/wev.h"

struct RSCache_Dat2ConfigSequence;
struct RSCache_FileListDatIndexed;

struct Configs;

/* A record as it is read out of the cache, by the cache's format: read_dat1.c, of 2004, and
 * read_dat2.c, Old School. Each reads what is in memory already. An id that the cache has not is a
 * record that states nothing: it reads as the defaults. What they return is the caller's.
 *
 * `kind` RSCACHE_DAT2_CONFIG_KIND_NPC and the like, whatever the format. An old sequence is made
 * into a new one, which can say all that it says. */
bool
Dat1Records_Has(
    struct Configs* c,
    int kind,
    int id);
struct ToriRS_Npctype*
Dat1Records_Npc(
    struct Configs* c,
    int id);
struct ToriRS_Objtype*
Dat1Records_Obj(
    struct Configs* c,
    int id);
struct ToriRS_Location*
Dat1Records_Loc(
    struct Configs* c,
    int id);
struct ToriRS_Spotanimtype*
Dat1Records_Spotanim(
    struct Configs* c,
    int id);
struct ToriRS_Idk*
Dat1Records_Idk(
    struct Configs* c,
    int id);
struct RSCache_Dat2ConfigSequence*
Dat1Records_Sequence(
    struct Configs* c,
    int id);
bool
Dat2Records_Has(
    struct Configs* c,
    int kind,
    int id);
struct ToriRS_Npctype*
Dat2Records_Npc(
    struct Configs* c,
    int id);
struct ToriRS_Objtype*
Dat2Records_Obj(
    struct Configs* c,
    int id);
struct ToriRS_Location*
Dat2Records_Loc(
    struct Configs* c,
    int id);
struct ToriRS_Spotanimtype*
Dat2Records_Spotanim(
    struct Configs* c,
    int id);
struct ToriRS_Idk*
Dat2Records_Idk(
    struct Configs* c,
    int id);
struct RSCache_Dat2ConfigSequence*
Dat2Records_Sequence(
    struct Configs* c,
    int id);

enum
{
    DAT1_PICTURE_WORDS = 64
};

/* components_dat1.c */
struct Dat1Components
{
    uint16_t* roots; /* by a component's place: the place of its interface; 0xffff: there is none */
    int count;
    /* What a sprite's number stands for, from DAT1_SPRITE_ID_BASE on. "": nothing of ours. */
    struct
    {
        char words[DAT1_PICTURE_WORDS];
    }* pictures;
    int picture_cap;
};

/* v3's provider with a way of its own to load a sprite: in place of its table. */
struct Dat1Provider
{
    struct CacheProviderVTable vtable; /* first */
    struct Configs* configs;
};

/* Of a cache of 2004 alone. */
struct Dat1Records
{
    /* Where each record begins in its file. NULL: not read yet. */
    struct RSCache_FileListDatIndexed* npcs;
    struct RSCache_FileListDatIndexed* objs;
    struct Dat1Components components;
    struct Dat1Provider provider;
};

struct Configs
{
    bool is_dat1; /* of 2004. Said when the startup's Task is made */
    struct Dat1Records dat1;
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

/* The Tasks that read all that the records are read from, by format. `provider` is open. */
struct ToriRS_Task*
CreateTask_Dat2ConfigsStartup(struct Configs* c);
struct ToriRS_Task*
CreateTask_Dat1ConfigsStartup(struct Configs* c);
/* There are so many sequences: `seqs` is made. */
void
Configs_MakeSequenceTable(
    struct Configs* c,
    int count);
void
Dat1Records_Free(struct Dat1Records* records);
void
Dat1Provider_Take(struct Configs* c);
/* Once the archive of interfaces is read. */
void
Dat1Components_Read(struct Configs* c);
struct ToriRS_ComponentPack const*
Dat1Components_Find(
    struct Configs* c,
    int group);
int
Dat1Components_NumberOf(
    struct Configs* c,
    int place);
void
Dat1Components_Free(struct Dat1Components* all);

#endif
