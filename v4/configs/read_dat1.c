/* The records of a cache of 2004 (dat1): one file for each kind, in the archive "config". Some
 * files have an index; the others v3 decodes whole. */
#include "configs/configs_internal.h"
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
#include "mem/torirs_mem.h"
#include <rscache_alloc.h>

#include <assert.h>
#include <filelist.h>
#include <string.h>

void
Dat1Records_Free(struct Dat1Records* records)
{
    ToriMem_Free(ToriMem_Assets(), records->npcs.offsets);
    ToriMem_Free(ToriMem_Assets(), records->objs.offsets);
    for( int i = 0; records->idks && i < records->idks->idks_count; i++ )
        RSCache_Dat1ConfigIdkFree(records->idks->idks[i]);
    if( records->idks )
        RSCACHE_FREE(records->idks->idks);
    RSCACHE_FREE(records->idks);
    ToriMem_Free(ToriMem_Assets(), records->frame_lengths);
    Dat1Components_Free(&records->components);
}

struct RecordBytes
{
    char* bytes;
    int size;
};

/* Of one that the cache has not: nothing is stated. */
static char g_empty_record[1] = { 0 };

static int
find_file(
    struct Configs const* c,
    char const* name)
{
    int const at = RSCache_FileListDatFindFileByName(c->dat1.files.config_archive, name);

    assert(at >= 0);
    return at;
}

/* The index has the number of records, and the size of each. */
static void
read_record_offsets(
    struct Configs const* c,
    struct Dat1RecordFile* file,
    char const* data,
    char const* index)
{
    struct RSCache_FileListDat* const files = c->dat1.files.config_archive;
    int const at = find_file(c, data);
    uint8_t const* sizes = (uint8_t const*)files->files[find_file(c, index)];
    int offset = 2;

    file->bytes = files->files[at];
    file->size = files->file_sizes[at];
    file->count = sizes[0] << 8 | sizes[1];
    file->offsets =
        ToriMem_Alloc(ToriMem_Assets(), ((size_t)file->count + 1) * sizeof(*file->offsets));
    assert(file->offsets);
    for( int i = 0; i < file->count; i++ )
    {
        sizes += 2;
        file->offsets[i] = offset;
        offset += sizes[0] << 8 | sizes[1];
    }
}

/* `data` and `index`: the names of the file and its index. */
static struct RecordBytes
find_record(
    struct Configs* c,
    struct Dat1RecordFile* file,
    char const* data,
    char const* index,
    int id)
{
    if( !file->offsets )
        read_record_offsets(c, file, data, index);
    if( id >= file->count )
        return (struct RecordBytes){ g_empty_record, sizeof(g_empty_record) };
    return (struct RecordBytes){ file->bytes + file->offsets[id], file->size - file->offsets[id] };
}

static struct RecordBytes
find_npc_record(
    struct Configs* c,
    int id)
{
    return find_record(c, &c->dat1.npcs, "npc.dat", "npc.idx", id);
}

static struct RecordBytes
find_obj_record(
    struct Configs* c,
    int id)
{
    return find_record(c, &c->dat1.objs, "obj.dat", "obj.idx", id);
}

static struct RSCache_Dat1ConfigIdkList const*
decode_idk_list(struct Configs* c)
{
    struct Dat1Records* const all = &c->dat1;

    if( !all->idks )
    {
        int const at = find_file(c, "idk.dat");

        all->idks = RSCache_Dat1ConfigIdkListNewDecode(
            all->files.config_archive->files[at], all->files.config_archive->file_sizes[at]);
        assert(all->idks);
    }
    return all->idks;
}

int
Dat1Records_CountSequences(struct Configs const* c)
{
    return c->dat1.files.sequences->seqs_count;
}

bool
Dat1Records_HasRecord(
    struct Configs* c,
    int kind,
    int id)
{
    switch( kind )
    {
    case RSCACHE_DAT2_CONFIG_KIND_NPC:
        return find_npc_record(c, id).bytes != g_empty_record;
    case RSCACHE_DAT2_CONFIG_KIND_OBJECT:
        return find_obj_record(c, id).bytes != g_empty_record;
    case RSCACHE_DAT2_CONFIG_KIND_LOCS:
        return id < c->dat1.files.loc_index->offset_count;
    case RSCACHE_DAT2_CONFIG_KIND_SEQUENCE:
        return id < c->seq_count;
    case RSCACHE_DAT2_CONFIG_KIND_SPOTANIM:
        return id < c->dat1.files.spotanims->spotanims_count;
    case RSCACHE_DAT2_CONFIG_KIND_IDENTKIT:
        return id < decode_idk_list(c)->idks_count;
    default:
        return false; /* no other kind is there */
    }
}

struct ToriRS_Npctype*
Dat1Records_Npc(
    struct Configs* c,
    int id)
{
    struct RecordBytes const from = find_npc_record(c, id);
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
    struct RecordBytes const from = find_obj_record(c, id);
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
    struct RSCache_FileListDatIndexed const* const locs = c->dat1.files.loc_index;
    bool const is_there = id < locs->offset_count;
    struct RSCache_Dat2ConfigLoc decoded;
    struct ToriRS_Location* made;

    memset(&decoded, 0, sizeof(decoded));
    RSCache_Dat2ConfigLocDecodeInplace(
        CacheProvider_Profile(c->provider),
        &decoded,
        is_there ? locs->data + locs->offsets[id] : g_empty_record,
        is_there ? locs->data_size - locs->offsets[id] : (int)sizeof(g_empty_record));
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
    struct RSCache_Dat1ConfigSpotanimList const* const all = c->dat1.files.spotanims;
    struct RSCache_Dat1ConfigSpotanim nothing;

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
    struct RSCache_Dat1ConfigIdkList const* const all = decode_idk_list(c);
    struct RSCache_Dat1ConfigIdk nothing;

    if( id < all->idks_count )
        return ToriRS_IdkFromRSCacheDat1(id, all->idks[id]);
    memset(&nothing, 0, sizeof(nothing));
    RSCache_Dat1ConfigIdkInit(&nothing);
    return ToriRS_IdkFromRSCacheDat1(id, &nothing);
}

void
Configs_SetFrameLength(
    struct Configs* c,
    int frame,
    int length)
{
    struct Dat1Records* all;

    assert(c);
    assert(frame >= 0);
    assert(length >= 0);
    assert(length <= UINT8_MAX && "it is one byte in the cache");
    all = &c->dat1;
    if( frame >= all->frame_cap )
    {
        int const cap = frame + 1 + frame / 2;

        all->frame_lengths = ToriMem_Realloc(ToriMem_Assets(), all->frame_lengths, (size_t)cap);
        assert(all->frame_lengths);
        memset(all->frame_lengths + all->frame_cap, 0, (size_t)(cap - all->frame_cap));
        all->frame_cap = cap;
    }
    all->frame_lengths[frame] = (uint8_t)length;
}

/* How long a frame is seen: as the sequence says, else as the frame itself says. */
static int
find_frame_duration(
    struct Configs const* c,
    struct RSCache_Dat1ConfigSeq const* seq,
    int at)
{
    int const frame = seq->frames[at];

    if( seq->delay && seq->delay[at] > 0 )
        return seq->delay[at];
    return frame >= 0 && frame < c->dat1.frame_cap ? c->dat1.frame_lengths[frame] : 0;
}

/* A list of numbers that ends with 9999999. */
static int*
copy_terminated_list(int const* from)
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
    struct RSCache_Dat1ConfigSeqList const* const all = c->dat1.files.sequences;
    struct RSCache_Dat2ConfigSequence* const to = RSCACHE_CALLOC(1, sizeof(*to));
    struct RSCache_Dat1ConfigSeq const* from;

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
            to->frame_lengths[i] = find_frame_duration(c, from, i);
        }
    }
    if( from->walkmerge )
        to->interleave_leave = copy_terminated_list(from->walkmerge);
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
