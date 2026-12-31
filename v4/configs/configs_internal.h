#ifndef V4_CONFIGS_INTERNAL_H
#define V4_CONFIGS_INTERNAL_H

/* configs/ alone. */
#include "configs/configs.h"
#include "engine/cache_provider.h"

/* A record as it is read out of the cache, by the cache's format: read_dat1.c, of 2004, and
 * read_dat2.c, Old School. Each reads what is in memory already. An id that the cache has not is a
 * record that states nothing: it reads as the defaults. What they return is the caller's.
 *
 * `kind` RSCACHE_DAT2_CONFIG_KIND_NPC and the like, whatever the format. An old sequence is made
 * into a new one, which can say all that it says. */
bool
Dat1Records_HasRecord(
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
Dat2Records_HasRecord(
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

/* components_dat1.c */
struct Dat1Components
{
    uint16_t* roots; /* by a component's place: the place of its interface; 0xffff: there is none */
    int count;
};

/* A file of records in the config archive, and where each of them begins in it. */
struct Dat1RecordFile
{
    int* offsets; /* NULL: not read yet */
    int count;
    char* bytes; /* the archive's */
    int size;
};

/* Of a cache of 2004 alone. */
struct Dat1Records
{
    struct ConfigsDat1Files files;
    struct Dat1RecordFile npcs;
    struct Dat1RecordFile objs;
    struct RSCache_Dat1ConfigIdkList* idks; /* the file has no index */
    uint8_t* frame_lengths;                 /* by frame */
    int frame_cap;
    struct Dat1Components components;
};

struct Configs
{
    struct CacheProvider* provider;
    bool is_dat1; /* the cache is of 2004 */
    struct Dat1Records dat1;
    struct Dat2GroupCache* groups; /* of an Old School cache */

    /* By id, made when asked for; seq_count is the cache's last id + 1, and one more is there. */
    struct ConfigsSeq** seqs;
    int seq_count;

    struct ConfigsTables tables;
};

/* The last sequence's id + 1. */
int
Dat1Records_CountSequences(struct Configs const* c);
int
Dat2Records_CountSequences(struct Configs const* c);
void
Dat1Records_Free(struct Dat1Records* records);
/* Finds the interface of each component. Called once the archive of interfaces is read. */
void
Dat1Components_ReadInterfaces(struct Configs* c);
/* One under which others are: a component has no interface of its own. */
bool
Dat1Components_IsInterface(
    struct Configs const* c,
    int place);
/* As it was decoded, into what everybody here expects: its numbers, and `<` in its texts. */
void
Dat1Components_ConvertInterface(
    struct Configs* c,
    struct ToriRS_ComponentPack* read);

/* The component's id (interface << 16; index) for its index in the cache of 2004. -1: none. */
int
Dat1Components_FindId(
    struct Configs* c,
    int place);
void
Dat1Components_Free(struct Dat1Components* all);

#endif
