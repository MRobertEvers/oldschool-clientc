/* The records of a cache of 2004 (dat1): one file for each kind, in the archive "config". Some
 * files have an index; the others v3 decodes whole. */
#include "configs/configs_internal.h"
#include "datatypes/dat1_anim_frame.h"
#include "datatypes/dat1_config_idk.h"
#include "datatypes/dat1_config_npc.h"
#include "datatypes/dat1_config_obj.h"
#include "datatypes/dat1_config_seq.h"
#include "datatypes/dat1_config_spotanim.h"
#include "datatypes/dat2_config_sequence.h"
#include "engine/torirs_idk_from_rscache.h"
#include "engine/torirs_location_from_rscache.h"
#include "engine/torirs_npctype_from_rscache.h"
#include "engine/torirs_objtype_from_rscache.h"
#include "engine/torirs_spotanimtype_from_rscache.h"
#include <rscache_alloc.h>

#include <assert.h>
#include <filelist.h>
#include <string.h>

void
Dat1Records_Free(struct Dat1Records* records)
{
    RSCache_FileListDatIndexedFree(records->npcs);
    RSCache_FileListDatIndexedFree(records->objs);
    Dat1Components_Free(&records->components);
}

struct Record
{
    char* bytes;
    int size;
};

/* Of one that the cache has not: nothing is stated. */
static char g_nothing[1] = { 0 };

/* `data` and `index`: the names of the file and its index. */
static struct Record
record_of(
    struct Configs* c,
    struct RSCache_FileListDatIndexed** records,
    char const* data,
    char const* index,
    int id)
{
    struct RSCache_FileListDat* const files = dat1_buildcache_get_config_jagfile(c->mounts.dat1_bc);
    struct RSCache_FileListDatIndexed const* in;

    if( !*records )
    {
        int const at = RSCache_FileListDatFindFileByName(files, data);
        int const index_at = RSCache_FileListDatFindFileByName(files, index);

        assert(at >= 0);
        assert(index_at >= 0);
        *records = RSCache_FileListDatIndexedNewFromDecode(
            files->files[index_at],
            files->file_sizes[index_at],
            files->files[at],
            files->file_sizes[at]);
        assert(*records);
    }
    in = *records;
    if( id >= in->offset_count )
        return (struct Record){ g_nothing, sizeof(g_nothing) };
    return (struct Record){ in->data + in->offsets[id], in->data_size - in->offsets[id] };
}

static struct Record
npc_record(
    struct Configs* c,
    int id)
{
    return record_of(c, &c->dat1.npcs, "npc.dat", "npc.idx", id);
}

static struct Record
obj_record(
    struct Configs* c,
    int id)
{
    return record_of(c, &c->dat1.objs, "obj.dat", "obj.idx", id);
}

static struct RSCache_FileListDatIndexed const*
locs_of(struct Configs* c)
{
    struct RSCache_FileListDatIndexed const* const locs =
        dat1_buildcache_get_loc_index(c->mounts.dat1_bc);

    assert(locs);
    return locs;
}

bool
Dat1Records_Has(
    struct Configs* c,
    int kind,
    int id)
{
    switch( kind )
    {
    case RSCACHE_DAT2_CONFIG_KIND_NPC:
        return npc_record(c, id).bytes != g_nothing;
    case RSCACHE_DAT2_CONFIG_KIND_OBJECT:
        return obj_record(c, id).bytes != g_nothing;
    case RSCACHE_DAT2_CONFIG_KIND_LOCS:
        return id < locs_of(c)->offset_count;
    case RSCACHE_DAT2_CONFIG_KIND_SEQUENCE:
        return id < c->seq_count;
    case RSCACHE_DAT2_CONFIG_KIND_SPOTANIM:
        return id < dat1_buildcache_get_spotanim_list(c->mounts.dat1_bc)->spotanims_count;
    case RSCACHE_DAT2_CONFIG_KIND_IDENTKIT:
        return dat1_buildcache_idk_has(c->mounts.dat1_bc, id);
    default:
        return false; /* no other kind is there */
    }
}

struct ToriRS_Npctype*
Dat1Records_Npc(
    struct Configs* c,
    int id)
{
    struct Record const from = npc_record(c, id);
    struct RSCache_Buffer buffer;
    struct RSCache_Dat1ConfigNpc* decoded;
    struct ToriRS_Npctype* made;

    RSCache_BufferInit(&buffer, (uint8_t*)from.bytes, (uint32_t)from.size);
    decoded = RSCache_Dat1ConfigNpcDecodeOne(&buffer);
    assert(decoded);
    made = ToriRS_NpctypeFromRSCacheDat1(id, decoded);
    RSCache_Dat1ConfigNpcFree(decoded);
    return made;
}

struct ToriRS_Objtype*
Dat1Records_Obj(
    struct Configs* c,
    int id)
{
    struct Record const from = obj_record(c, id);
    struct RSCache_Dat1ConfigObj* const decoded =
        RSCache_Dat1ConfigObjDecodeOne(from.bytes, from.size);
    struct ToriRS_Objtype* made;

    assert(decoded);
    made = ToriRS_ObjtypeFromRSCacheDat1(id, decoded);
    RSCache_Dat1ConfigObjFree(decoded);
    return made;
}

/* The opcodes are the later caches', less those that came after: so v3 has one decoder. */
struct ToriRS_Location*
Dat1Records_Loc(
    struct Configs* c,
    int id)
{
    struct RSCache_FileListDatIndexed const* const locs = locs_of(c);
    bool const is_there = id < locs->offset_count;
    struct RSCache_Dat2ConfigLoc decoded;
    struct ToriRS_Location* made;

    memset(&decoded, 0, sizeof(decoded));
    RSCache_Dat2ConfigLocDecodeInplace(
        CacheProvider_Profile(c->provider),
        &decoded,
        is_there ? locs->data + locs->offsets[id] : g_nothing,
        is_there ? locs->data_size - locs->offsets[id] : (int)sizeof(g_nothing));
    decoded._id = id;
    made = ToriRS_LocationFromRSCacheDat2(id, &decoded);
    RSCache_Dat2ConfigLocFreeInplace(&decoded);
    return made;
}

struct ToriRS_Spotanimtype*
Dat1Records_Spotanim(
    struct Configs* c,
    int id)
{
    struct RSCache_Dat1ConfigSpotanimList const* const all =
        dat1_buildcache_get_spotanim_list(c->mounts.dat1_bc);
    struct RSCache_Dat1ConfigSpotanim nothing;

    assert(all);
    if( id < all->spotanims_count )
        return ToriRS_SpotanimtypeFromRSCacheDat1(id, &all->spotanims[id]);
    memset(&nothing, 0, sizeof(nothing));
    RSCache_Dat1ConfigSpotanimInit(&nothing);
    return ToriRS_SpotanimtypeFromRSCacheDat1(id, &nothing);
}

struct ToriRS_Idk*
Dat1Records_Idk(
    struct Configs* c,
    int id)
{
    struct RSCache_Dat1ConfigIdk nothing;

    if( dat1_buildcache_idk_has(c->mounts.dat1_bc, id) )
        return ToriRS_IdkFromRSCacheDat1(id, dat1_buildcache_idk_get(c->mounts.dat1_bc, id));
    memset(&nothing, 0, sizeof(nothing));
    RSCache_Dat1ConfigIdkInit(&nothing);
    return ToriRS_IdkFromRSCacheDat1(id, &nothing);
}

/* How long a frame is seen: as the sequence says, else as the frame itself says. */
static int
frame_length(
    struct Configs* c,
    struct RSCache_Dat1ConfigSeq const* seq,
    int at)
{
    struct RSCache_Dat1AnimFrame const* frame;

    if( seq->delay && seq->delay[at] > 0 )
        return seq->delay[at];
    frame = dat1_buildcache_anim_frame_get(c->mounts.dat1_bc, seq->frames[at]);
    return frame ? frame->delay : 0;
}

/* A list of numbers that ends with 9999999. */
static int*
copy_ended_list(int const* from)
{
    int count = 1;
    int* to;

    while( from[count - 1] != 9999999 )
        count++;
    to = RSCACHE_MALLOC((size_t)count * sizeof(*to));
    assert(to);
    memcpy(to, from, (size_t)count * sizeof(*to));
    return to;
}

struct RSCache_Dat2ConfigSequence*
Dat1Records_Sequence(
    struct Configs* c,
    int id)
{
    struct RSCache_Dat1ConfigSeqList const* const all =
        dat1_buildcache_get_seq_list(c->mounts.dat1_bc);
    struct RSCache_Dat2ConfigSequence* const to = RSCACHE_CALLOC(1, sizeof(*to));
    struct RSCache_Dat1ConfigSeq const* from;

    assert(all);
    assert(to);
    RSCache_Dat2ConfigSequenceSetDefaults(to);
    to->id = id;
    if( id >= all->seqs_count )
        return to;
    from = &all->seqs[id];
    to->frame_count = from->frames ? from->frame_count : 0;
    if( to->frame_count > 0 )
    {
        to->frame_ids = RSCACHE_MALLOC((size_t)to->frame_count * sizeof(int));
        to->frame_lengths = RSCACHE_MALLOC((size_t)to->frame_count * sizeof(int));
        assert(to->frame_ids);
        assert(to->frame_lengths);
        for( int i = 0; i < to->frame_count; i++ )
        {
            to->frame_ids[i] = from->frames[i];
            to->frame_lengths[i] = frame_length(c, from, i);
        }
    }
    if( from->walkmerge )
        to->interleave_leave = copy_ended_list(from->walkmerge);
    to->frame_step = from->loops;
    to->stretches = from->stretches;
    to->forced_priority = from->priority;
    to->left_hand_item = from->replaceheldleft;
    to->right_hand_item = from->replaceheldright;
    to->max_loops = from->maxloops;
    to->precedence_animating = from->preanim_move;
    to->priority = from->postanim_move;
    to->reply_mode = from->duplicate_behavior;
    return to;
}
