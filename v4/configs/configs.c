/* The module, and its answers. configs_startup.c fills it. */
#include "cfgstore/cfgstore.h"
#include "configs/configs_internal.h"
#include "datatypes/dat2_config_sequence.h"
#include "engine/torirs_idk_from_rscache.h"
#include "engine/torirs_location_from_rscache.h"
#include "engine/torirs_npctype_from_rscache.h"
#include "engine/torirs_objtype_from_rscache.h"
#include "engine/torirs_spotanimtype_from_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>

struct Configs*
Configs_New(
    struct ToriRS_TaskQueue* loads,
    struct TaskWorkers* workers)
{
    struct Configs* const c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*c));

    assert(c);
    assert(loads);
    assert(workers);
    c->loads = loads;
    c->workers = workers;
    RS_Hitsplats_Init(&c->hitsplats);
    RS_Healthbars_Init(&c->healthbars);
    RS_Soundscapes_Init(&c->soundscapes);
    WevConfigTable_Init(&c->boats);
    return c;
}

static void
free_seq(struct ConfigsSeq* seq)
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
        free_seq(c->seqs[i]);
    ToriMem_Free(ToriMem_Assets(), c->seqs);
    WevConfigTable_Free(&c->boats);
    RS_Soundscapes_Free(&c->soundscapes);
    RS_Healthbars_Free(&c->healthbars);
    RS_Hitsplats_Free(&c->hitsplats);
    CacheMounts_CloseBuildCaches(&c->mounts);
    ToriMem_Free(ToriMem_Assets(), c);
}

/* ---- a record ---- */

struct Record
{
    char* bytes;
    int size;
};

/* The cache of groups keeps them: all there are take 14 MB in 243, and it lets none go before
 * 24. */
static struct Dat2Group const*
group_of(
    struct Configs* c,
    int kind)
{
    struct Dat2Group const* group;

    assert(c);
    assert(c->percent == 100 && "asked before the startup's end");
    group = Dat2GroupCache_Get(c->mounts.dat2_bc->group_cache, RSCACHE_DAT2_TABLE_CONFIGS, kind);
    assert(group);
    return group;
}

bool
Configs_Has(
    struct Configs* c,
    int kind,
    int id)
{
    assert(id >= 0);
    return Dat2Group_IndexOf(group_of(c, kind), id) >= 0;
}

/* An id that the cache has not is a record that states nothing: it decodes to the defaults. */
static struct Record
record_of(
    struct Configs* c,
    int kind,
    int id)
{
    static char nothing[1] = { 0 };
    struct Dat2Group const* const group = group_of(c, kind);
    int const at = Dat2Group_IndexOf(group, id);

    assert(id >= 0);
    if( at < 0 )
        return (struct Record){ nothing, 1 };
    return (struct Record){ Dat2Group_Member(group, at), Dat2Group_MemberSize(group, at) };
}

struct ToriRS_Npctype const*
Configs_Npc(
    struct Configs* c,
    int id)
{
    struct ToriRS_Npctype* npc = CacheProvider_NpctypeGet(Configs_Provider(c), id);
    struct RSCache_Dat2ConfigNpc* decoded;
    struct Record from;

    if( npc )
        return npc;
    from = record_of(c, RSCACHE_DAT2_CONFIG_KIND_NPC, id);
    decoded = RSCache_Dat2ConfigNpcNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    assert(decoded);
    npc = ToriRS_NpctypeFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigNpcFree(decoded);
    CacheProvider_NpctypeAdd(c->provider, id, npc);
    return npc;
}

struct ToriRS_Objtype const*
Configs_Obj(
    struct Configs* c,
    int id)
{
    struct ToriRS_Objtype* obj = CacheProvider_ObjtypeGet(Configs_Provider(c), id);
    struct RSCache_Dat2ConfigObj* decoded;
    struct Record from;

    if( obj )
        return obj;
    from = record_of(c, RSCACHE_DAT2_CONFIG_KIND_OBJECT, id);
    decoded = RSCache_Dat2ConfigObjNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    assert(decoded);
    decoded->_id = id;
    obj = ToriRS_ObjtypeFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigObjFree(decoded);
    CacheProvider_ObjtypeAdd(c->provider, id, obj);
    /* The provider gives it the name when both are there. */
    if( obj->cert_template > 0 && obj->cert_link >= 0 )
        (void)Configs_Obj(c, obj->cert_link);
    if( obj->placeholder_template >= 0 && obj->placeholder_link >= 0 )
        (void)Configs_Obj(c, obj->placeholder_link);
    /* It does not know whose name a bought form has (a bond that was traded for); the store
     * does. */
    if( obj->bought_template >= 0 )
        snprintf(obj->name, sizeof(obj->name), "%s", CfgStore_ObjName(Configs_Store(c), id));
    return CacheProvider_ObjtypeGet(c->provider, id);
}

struct ToriRS_Location const*
Configs_Loc(
    struct Configs* c,
    int id)
{
    struct ToriRS_Location* loc = CacheProvider_LocationGet(Configs_Provider(c), id);
    struct RSCache_Dat2ConfigLoc* decoded;
    struct Record from;

    if( loc )
        return loc;
    from = record_of(c, RSCACHE_DAT2_CONFIG_KIND_LOCS, id);
    decoded = RSCache_Dat2ConfigLocNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    assert(decoded);
    decoded->_id = id;
    loc = ToriRS_LocationFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigLocFree(decoded);
    CacheProvider_LocationAdd(c->provider, id, loc);
    return loc;
}

struct ToriRS_Spotanimtype const*
Configs_Spotanim(
    struct Configs* c,
    int id)
{
    struct ToriRS_Spotanimtype* spotanim = CacheProvider_SpotanimtypeGet(Configs_Provider(c), id);
    struct RSCache_Dat2ConfigSpotanim* decoded;
    struct Record from;

    if( spotanim )
        return spotanim;
    from = record_of(c, RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, id);
    decoded = RSCache_Dat2ConfigSpotanimNewDecodeProfile(
        CacheProvider_Profile(c->provider), from.bytes, from.size);
    assert(decoded);
    spotanim = ToriRS_SpotanimtypeFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigSpotanimFree(decoded);
    CacheProvider_SpotanimtypeAdd(c->provider, id, spotanim);
    return spotanim;
}

struct ToriRS_Idk const*
Configs_Idk(
    struct Configs* c,
    int id)
{
    struct ToriRS_Idk* idk = CacheProvider_IdkGet(Configs_Provider(c), id);
    struct RSCache_Dat2ConfigIdk* decoded;
    struct Record from;

    if( idk )
        return idk;
    from = record_of(c, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, id);
    decoded = RSCache_Dat2ConfigIdkNewDecode(from.bytes, from.size);
    assert(decoded);
    decoded->_id = id;
    idk = ToriRS_IdkFromRSCacheDat2(id, decoded);
    RSCache_Dat2ConfigIdkFree(decoded);
    CacheProvider_IdkAdd(c->provider, id, idk);
    return idk;
}

/* As v3 has it of an animation whose frames are here (task_sequence_decode.c finish and
 * make_skeletal, world_seq_source_toridraw.c). */
static struct ConfigsSeq*
make_seq(
    struct Record from,
    struct RSCache const* cache)
{
    struct ConfigsSeq* const seq = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*seq));
    struct RSCache_Dat2ConfigSequence* const s =
        RSCache_Dat2ConfigSequenceNewDecodeProfile(cache, from.bytes, from.size);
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
        *at = make_seq(
            record_of(c, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, id),
            CacheProvider_Profile(c->provider));
    return *at;
}

/* ---- whole tables ---- */

int
Configs_StartupPercent(struct Configs const* c)
{
    assert(c);
    return c->percent;
}
struct CacheProvider*
Configs_Provider(struct Configs* c)
{
    assert(c);
    assert(c->provider);
    return c->provider;
}
struct CfgStore const*
Configs_Store(struct Configs const* c)
{
    assert(c);
    return CacheProvider_CfgStore(c->provider);
}
struct RS_Hitsplats const*
Configs_Hitsplats(struct Configs const* c)
{
    assert(c);
    return &c->hitsplats;
}
struct RS_Healthbars const*
Configs_Healthbars(struct Configs const* c)
{
    assert(c);
    return &c->healthbars;
}
struct RS_Soundscapes const*
Configs_Soundscapes(struct Configs const* c)
{
    assert(c);
    return &c->soundscapes;
}
struct WevConfigTable const*
Configs_Boats(struct Configs const* c)
{
    assert(c);
    return &c->boats;
}
struct ToriRS_VarClanTypes const*
Configs_VarClans(struct Configs const* c)
{
    assert(c);
    return &c->provider->varclan_types;
}
struct ToriRS_GroupTypes const*
Configs_Groups(struct Configs const* c)
{
    assert(c);
    return &c->provider->group_types;
}
