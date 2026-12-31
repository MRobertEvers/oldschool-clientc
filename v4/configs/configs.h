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
 * maps (CacheProvider_TrimDerivedCaches, ConfigsKeep.locs). So keep the id, not the pointer.
 */

#include "world/world_seq_table.h"

#include <stdbool.h>

struct CacheProvider;
struct CfgStore;
struct Configs;
struct RSCache;
struct RSCache_Dat2ConfigFrameSound;
struct RSCache_Dat2ConfigSequence;
struct RS_Healthbars;
struct RS_Hitsplats;
struct RS_Soundscapes;
struct TaskWorkers;
struct ToriRS_GroupTypes;
struct ToriRS_ComponentPack;
struct ToriRS_Idk;
struct ToriRS_Location;
struct ToriRS_Npctype;
struct ToriRS_Objtype;
struct ToriRS_Spotanimtype;
struct ToriRS_Task;
struct ToriRS_TaskQueue;
struct ToriRS_VarClanTypes;
struct WevConfigTable;

/* The scheduler's (GameCoreScheduler_Queue, _Workers), for v3's loaders. Freed before the
 * scheduler, after GameCoreScheduler_Clear. */
struct Configs*
Configs_New(
    struct ToriRS_TaskQueue* loads,
    struct TaskWorkers* workers);
void
Configs_Free(struct Configs* c); /* NULL is fine */

/* How many of each stay in memory that nobody uses now. */
struct ConfigsKeep
{
    int models;
    int sprites;
    int map_squares;
    int locs; /* their types */
};

/* Reads every type. `cache` is copied, `keep` read here and now. */
struct ToriRS_Task*
CreateTask_ConfigsStartup(
    struct Configs* c,
    struct RSCache const* cache,
    struct ConfigsKeep keep);
/* 0..100; the words beside it are the revision's [string:loading_config]. */
int
Configs_StartupPercent(struct Configs const* c);

/* ---- after startup; id >= 0 ---- */

/* `kind`: RSCACHE_DAT2_CONFIG_KIND_NPC and the like. False: what is answered for it is the type of
 * defaults. */
bool
Configs_Has(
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

/* An interface as the cache has it, with its hooks or its conditions. NULL: there is none. */
struct ToriRS_ComponentPack const*
Configs_Components(
    struct Configs* c,
    int group);
/* Here a component's number is its interface << 16 | its place there. That is what a server of
 * today says too; one of 2004 counts all of them in one row. -1: there is none by `number`. */
int
Configs_ComponentNumber(
    struct Configs* c,
    int number);

/* The interface of 2004 in which the client itself writes what `code` says (v3's enum
 * RS_ClientCodeId). It looks at each component: for a click. -1: none. */
int
Configs_FindInterfaceFor(
    struct Configs const* c,
    int code);

/* NULL: this cache has none of them, it is of 2004. Enums, structs, params, invs, db rows, map
 * elements, and what scripts ask of objs and npcs. */
struct CfgStore const*
Configs_Store(struct Configs const* c);
struct RS_Hitsplats const*
Configs_Hitsplats(struct Configs const* c);
struct RS_Healthbars const*
Configs_Healthbars(struct Configs const* c);
struct RS_Soundscapes const*
Configs_Soundscapes(struct Configs const* c);
struct WevConfigTable const*
Configs_Boats(struct Configs const* c);
struct ToriRS_VarClanTypes const*
Configs_VarClans(struct Configs const* c);
struct ToriRS_GroupTypes const*
Configs_Groups(struct Configs const* c);

/* v3's, with the types above in it: for Scene's loaders. */
struct CacheProvider*
Configs_Provider(struct Configs* c);

#endif
