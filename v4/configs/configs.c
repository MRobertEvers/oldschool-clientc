/* The module, and its answers. Its records are read by read_dat1.c and read_dat2.c. */
#include "cfgstore/cfgstore.h"
#include "configs/configs_internal.h"
#include "datatypes/dat2_config_sequence.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>

struct Configs*
Configs_New(struct CacheProvider* provider)
{
    struct Configs* const c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*c));

    assert(c);
    assert(provider);
    c->provider = provider;
    c->is_dat1 = CacheProvider_Profile(provider)->epoch != RSCACHE_EPOCH_DAT2;
    return c;
}

static void
free_sequence(struct ConfigsSeq* seq)
{
    if( !seq )
        return;
    RSCache_Dat2ConfigSequenceFree(seq->record);
    ToriMem_Free(ToriMem_Assets(), seq);
}

void
Configs_Free(struct Configs* c)
{
    if( !c )
        return;
    for( int i = 0; c->seqs && i <= c->seq_count; i++ )
        free_sequence(c->seqs[i]);
    ToriMem_Free(ToriMem_Assets(), c->seqs);
    Dat1Records_Free(&c->dat1);
    ToriMem_Free(ToriMem_Assets(), c);
}

/* ---- what the records are read from ---- */

static void
make_sequence_table(
    struct Configs* c,
    int count)
{
    assert(count >= 0);
    assert(!c->seqs && "it is given once");
    c->seq_count = count;
    c->seqs = ToriMem_Calloc(ToriMem_Assets(), (size_t)count + 1, sizeof(*c->seqs));
    assert(c->seqs);
}

void
Configs_SetGroupCache(
    struct Configs* c,
    struct Dat2GroupCache* groups)
{
    assert(c);
    assert(groups);
    assert(!c->is_dat1);
    c->groups = groups;
    make_sequence_table(c, Dat2Records_CountSequences(c));
}

void
Configs_SetDat1Files(
    struct Configs* c,
    struct ConfigsDat1Files const* files)
{
    assert(c);
    assert(files);
    assert(files->config_archive);
    assert(files->loc_index);
    assert(files->sequences);
    assert(files->spotanims);
    assert(files->interfaces);
    assert(c->is_dat1);
    c->dat1.files = *files;
    make_sequence_table(c, Dat1Records_CountSequences(c));
    Dat1Components_ReadInterfaces(c);
}

void
Configs_SetTables(
    struct Configs* c,
    struct ConfigsTables const* tables)
{
    assert(c);
    assert(tables);
    assert(tables->hitsplats);
    assert(tables->healthbars);
    assert(tables->soundscapes);
    assert(tables->boats);
    c->tables = *tables;
}

/* ---- a record ----
 * Read when it is asked for the first time, and kept by v3's provider. */

bool
Configs_HasRecord(
    struct Configs* c,
    int kind,
    int id)
{
    assert(c);
    assert(c->seqs && "asked before the startup's end");
    assert(id >= 0);
    return c->is_dat1 ? Dat1Records_HasRecord(c, kind, id) : Dat2Records_HasRecord(c, kind, id);
}

struct ToriRS_Npctype const*
Configs_Npc(
    struct Configs* c,
    int id)
{
    struct ToriRS_Npctype* npc = CacheProvider_NpctypeGet(Configs_Provider(c), id);

    if( npc )
        return npc;
    npc = c->is_dat1 ? Dat1Records_Npc(c, id) : Dat2Records_Npc(c, id);
    CacheProvider_NpctypeAdd(c->provider, id, npc);
    return npc;
}

struct ToriRS_Objtype const*
Configs_Obj(
    struct Configs* c,
    int id)
{
    struct ToriRS_Objtype* obj = CacheProvider_ObjtypeGet(Configs_Provider(c), id);

    if( obj )
        return obj;
    obj = c->is_dat1 ? Dat1Records_Obj(c, id) : Dat2Records_Obj(c, id);
    CacheProvider_ObjtypeAdd(c->provider, id, obj);
    /* The provider gives it the name when both are there. */
    if( obj->cert_template > 0 && obj->cert_link >= 0 )
        (void)Configs_Obj(c, obj->cert_link);
    if( obj->placeholder_template >= 0 && obj->placeholder_link >= 0 )
        (void)Configs_Obj(c, obj->placeholder_link);
    /* It does not know whose name a bought form has (a bond that was traded for); the store
     * does. */
    if( obj->bought_template >= 0 )
        snprintf(obj->name, sizeof(obj->name), "%s", CfgStore_ObjName(Configs_RecordStore(c), id));
    return CacheProvider_ObjtypeGet(c->provider, id);
}

struct ToriRS_Location const*
Configs_Loc(
    struct Configs* c,
    int id)
{
    struct ToriRS_Location* loc = CacheProvider_LocationGet(Configs_Provider(c), id);

    if( loc )
        return loc;
    loc = c->is_dat1 ? Dat1Records_Loc(c, id) : Dat2Records_Loc(c, id);
    CacheProvider_LocationAdd(c->provider, id, loc);
    return loc;
}

struct ToriRS_Spotanimtype const*
Configs_Spotanim(
    struct Configs* c,
    int id)
{
    struct ToriRS_Spotanimtype* spotanim = CacheProvider_SpotanimtypeGet(Configs_Provider(c), id);

    if( spotanim )
        return spotanim;
    spotanim = c->is_dat1 ? Dat1Records_Spotanim(c, id) : Dat2Records_Spotanim(c, id);
    CacheProvider_SpotanimtypeAdd(c->provider, id, spotanim);
    return spotanim;
}

struct ToriRS_Idk const*
Configs_Idk(
    struct Configs* c,
    int id)
{
    struct ToriRS_Idk* idk = CacheProvider_IdkGet(Configs_Provider(c), id);

    if( idk )
        return idk;
    idk = c->is_dat1 ? Dat1Records_Idk(c, id) : Dat2Records_Idk(c, id);
    CacheProvider_IdkAdd(c->provider, id, idk);
    return idk;
}

/* As v3 has it of an animation whose frames are here (task_sequence_decode.c finish and
 * make_skeletal, world_seq_source_toridraw.c). */
static struct ConfigsSeq*
new_sequence(struct RSCache_Dat2ConfigSequence* s)
{
    struct ConfigsSeq* const seq = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*seq));
    struct World_SeqInfo* info;
    int unstated;

    assert(seq);
    assert(s);
    seq->record = s;
    info = &seq->info;
    if( s->frame_count > 0 )
    {
        info->frame_count = s->frame_count;
        for( int i = 0; i < s->frame_count; i++ )
            if( s->frame_lengths[i] < 1 )
                s->frame_lengths[i] = 1;
        info->frame_delays = s->frame_lengths;
    }
    else if( s->anim_maya_id > 0 && s->anim_maya_end > s->anim_maya_start )
        info->frame_count = s->anim_maya_end - s->anim_maya_start; /* skeletal: a cycle each */
    info->frame_step = s->frame_step;
    info->max_loops = s->max_loops > 0 ? s->max_loops : 99;
    info->priority = s->forced_priority;
    info->duplicate_behavior = s->reply_mode;
    /* Neither move rule stated: it merges with the walk if it says how, else it holds it. */
    unstated = s->interleave_leave || s->anim_maya_masks ? 2 : 0;
    info->preanim_move = s->precedence_animating == -1 ? unstated : s->precedence_animating;
    info->postanim_move = s->priority == -1 ? unstated : s->priority;
    info->stretches = s->stretches;
    if( s->frame_sounds.count > 0 )
    {
        info->sound_frames = s->frame_sounds.frames;
        info->sound_frame_count = s->frame_sounds.count;
        seq->sounds = s->frame_sounds.sounds;
    }
    /* A few records say "what is worn" as 65535. */
    seq->held_left = s->left_hand_item == 65535 ? -1 : s->left_hand_item;
    seq->held_right = s->right_hand_item == 65535 ? -1 : s->right_hand_item;
    seq->vertical_offset = s->vertical_offset;
    return seq;
}

struct ConfigsSeq const*
Configs_Seq(
    struct Configs* c,
    int id)
{
    struct ConfigsSeq** at;

    assert(c);
    assert(c->seqs && "asked before the startup's end");
    assert(id >= 0);
    /* The last is the defaults, for every id past the cache's. */
    at = &c->seqs[id < c->seq_count ? id : c->seq_count];
    if( !*at )
        *at = new_sequence(c->is_dat1 ? Dat1Records_Sequence(c, id) : Dat2Records_Sequence(c, id));
    return *at;
}

struct ToriRS_ComponentPack const*
Configs_FindComponentPack(
    struct Configs* c,
    int group)
{
    assert(c);
    return CacheProvider_ComponentPackGet(c->provider, group);
}

bool
Configs_LacksComponents(
    struct Configs* c,
    int group)
{
    assert(c);
    assert(group >= 0);
    return !CacheProvider_ComponentPackGet(c->provider, group) &&
           (!c->is_dat1 || Dat1Components_IsInterface(c, group));
}

void
Configs_SetComponents(
    struct Configs* c,
    int group,
    struct ToriRS_ComponentPack* read)
{
    assert(read);
    assert(Configs_LacksComponents(c, group) && "it is given once");
    if( c->is_dat1 )
        Dat1Components_ConvertInterface(c, read);
    CacheProvider_ComponentPackAdd(c->provider, group, read);
}

int
Configs_TranslateComponentId(
    struct Configs* c,
    int number)
{
    assert(c);
    return c->is_dat1 ? Dat1Components_FindId(c, number) : number;
}

/* ---- whole tables ---- */

struct CacheProvider*
Configs_Provider(struct Configs* c)
{
    assert(c);
    return c->provider;
}
struct CfgStore const*
Configs_RecordStore(struct Configs const* c)
{
    assert(c);
    return CacheProvider_CfgStore(c->provider);
}
struct RS_Hitsplats const*
Configs_Hitsplats(struct Configs const* c)
{
    assert(c);
    assert(c->tables.hitsplats && "asked before the startup's end");
    return c->tables.hitsplats;
}
struct RS_Healthbars const*
Configs_Healthbars(struct Configs const* c)
{
    assert(c);
    assert(c->tables.healthbars && "asked before the startup's end");
    return c->tables.healthbars;
}
struct RS_Soundscapes const*
Configs_Soundscapes(struct Configs const* c)
{
    assert(c);
    assert(c->tables.soundscapes && "asked before the startup's end");
    return c->tables.soundscapes;
}
struct WevConfigTable const*
Configs_BoatTypes(struct Configs const* c)
{
    assert(c);
    assert(c->tables.boats && "asked before the startup's end");
    return c->tables.boats;
}
struct ToriRS_VarClanTypes const*
Configs_VarClanTypes(struct Configs const* c)
{
    assert(c);
    return &c->provider->varclan_types;
}
struct ToriRS_GroupTypes const*
Configs_GroupTypes(struct Configs const* c)
{
    assert(c);
    return &c->provider->group_types;
}
