#ifndef V4_CONFIGS_H
#define V4_CONFIGS_H

/*
 * The types of the cache: npcs, objs, locs, sequences and the rest. Whoever computes with one (a
 * packet with an npc's size, a script with an obj's name) asks, and is answered at once: after
 * startup nothing here waits. Models and sprites are only named here; Scene loads them.
 *
 * As in the real client the config groups stay unpacked, and a record is decoded when first asked
 * for, and kept. Measured (cache 243): 10 MB, and 0.6 us for a first ask; all decoded at startup is
 * 140 MB more. A wider CfgStore would take 5 MB for the 10, but whoever builds a model needs the
 * whole record all the same.
 *
 * AN ID THE CACHE HAS NOT is answered with the type of defaults, as the reference does (its
 * constructors take no bytes for an answer: rev-239 class405, class393). So NULL is never answered,
 * and "none" (-1) is the caller's to test: it is no id. (An npc or a loc without a name has "", as
 * in v3, not "null".)
 *
 * A record stays where it is, except a loc's, which goes when the provider is trimmed between two
 * maps (CacheProvider_TrimDerivedCaches, CacheLimits.locs). So keep the id, not the pointer.
 *
 * IT LOADS NOTHING. GameCore opens the cache, reads what the records are in, and hands that over
 * (game/cache_reader.h); all of it stays GameCore's, and outlives Configs.
 */

#include "world/world_seq_table.h"

#include <stdbool.h>

struct CacheProvider;
struct CfgStore;
struct Configs;
struct Dat2GroupCache;
struct IfStore;
struct RSCache_Dat1ConfigSeqList;
struct RSCache_Dat1ConfigSpotanimList;
struct RSCache_Dat2ConfigFrameSound;
struct RSCache_Dat2ConfigSequence;
struct RSCache_FileListDat;
struct RSCache_FileListDatIndexed;
struct RS_Healthbars;
struct RS_Hitsplats;
struct RS_Soundscapes;
struct ToriRS_GroupTypes;
struct ToriRS_ComponentPack;
struct ToriRS_Idk;
struct ToriRS_Location;
struct ToriRS_Npctype;
struct ToriRS_Objtype;
struct ToriRS_Spotanimtype;
struct ToriRS_VarClanTypes;
struct WevConfigTable;

/* `provider`: where decoded records are kept, v3's. How its cache is to be read is said in it
 * (CacheProvider_SetProfile), and so whether that is one of 2004. */
struct Configs*
Configs_New(struct CacheProvider* provider);
void
Configs_Free(struct Configs* c); /* NULL is fine */

/* ---- what the records are read from: each once, before the first question ---- */

/* An Old School cache's: all groups of types are in it, unpacked, and one that is made anew while
 * the client plays takes the old one's place there. */
void
Configs_SetGroupCache(
    struct Configs* c,
    struct Dat2GroupCache* groups);

/* Of a cache of 2004. */
struct ConfigsDat1Files
{
    struct RSCache_FileListDat* config_archive;
    struct RSCache_FileListDatIndexed const* loc_index;
    struct RSCache_Dat1ConfigSeqList const* sequences;
    struct RSCache_Dat1ConfigSpotanimList const* spotanims;
    struct IfStore const* interfaces;
};
void
Configs_SetDat1Files(
    struct Configs* c,
    struct ConfigsDat1Files const* files);
/* There a sequence does not always say how long its frames are seen: then the frame says it. */
void
Configs_SetFrameLength(
    struct Configs* c,
    int frame,
    int length);

/* Whole tables, each as v3 has it. Of a cache of 2004: empty. */
struct ConfigsTables
{
    struct RS_Hitsplats const* hitsplats;
    struct RS_Healthbars const* healthbars;
    struct RS_Soundscapes const* soundscapes;
    struct WevConfigTable const* boats;
};
void
Configs_SetTables(
    struct Configs* c,
    struct ConfigsTables const* tables);

/* ---- after startup; id >= 0 ---- */

/* Whether the cache has this record. `kind`: RSCACHE_DAT2_CONFIG_KIND_NPC and the like. Without
 * it Configs_Npc and the others return the defaults. */
bool
Configs_HasRecord(
    struct Configs* c,
    int kind,
    int id);

struct ToriRS_Npctype const*
Configs_Npc(
    struct Configs* c,
    int id);
/* A note, a placeholder or a bought form has the name of what it stands for. */
struct ToriRS_Objtype const*
Configs_Obj(
    struct Configs* c,
    int id);
struct ToriRS_Location const*
Configs_Loc(
    struct Configs* c,
    int id);
struct ToriRS_Spotanimtype const*
Configs_Spotanim(
    struct Configs* c,
    int id);
struct ToriRS_Idk const*
Configs_Idk(
    struct Configs* c,
    int id);

struct ConfigsSeq
{
    /* What World steps it by: World_SeqTableSet. */
    struct World_SeqInfo info;
    /* What sounds at frame info.sound_frames[i]. */
    struct RSCache_Dat2ConfigFrameSound const* sounds;
    /* The obj in that hand meanwhile: -1 what is worn, below 256 none. */
    int held_left;
    int held_right;
    int vertical_offset;
    struct RSCache_Dat2ConfigSequence* record; /* has the arrays */
};
struct ConfigsSeq const*
Configs_Seq(
    struct Configs* c,
    int id);

/* An interface with all its components, as the cache has it. NULL: there is none. */
struct ToriRS_ComponentPack const*
Configs_FindComponentPack(
    struct Configs* c,
    int group);
/* It is not here, and there may be one in the cache. GameCore reads it and gives it: then it is
 * Configs'. One of 2004 gets the numbers that it has here, and its texts are escaped. */
bool
Configs_LacksComponents(
    struct Configs* c,
    int group);
void
Configs_SetComponents(
    struct Configs* c,
    int group,
    struct ToriRS_ComponentPack* read);
/* The client's id (interface << 16; index) of the component that a packet names. Servers of 2004
 * number all components in one row. -1: there is none. */
int
Configs_TranslateComponentId(
    struct Configs* c,
    int number);

/* The interface of 2004 that has a component with this client code (v3's enum RS_ClientCodeId):
 * one that the client itself fills. It looks at each component, so only on a click. -1: none. */
int
Configs_FindInterfaceWithClientCode(
    struct Configs const* c,
    int code);

/* v3's store of enums, structs, params, inventories, db rows and map elements. NULL: a cache of
 * 2004 has none of them. */
struct CfgStore const*
Configs_RecordStore(struct Configs const* c);
struct RS_Hitsplats const*
Configs_Hitsplats(struct Configs const* c);
struct RS_Healthbars const*
Configs_Healthbars(struct Configs const* c);
struct RS_Soundscapes const*
Configs_Soundscapes(struct Configs const* c);
struct WevConfigTable const*
Configs_BoatTypes(struct Configs const* c);
struct ToriRS_VarClanTypes const*
Configs_VarClanTypes(struct Configs const* c);
struct ToriRS_GroupTypes const*
Configs_GroupTypes(struct Configs const* c);

/* `provider`, as it was given: for v3's loaders. */
struct CacheProvider*
Configs_Provider(struct Configs* c);

#endif
