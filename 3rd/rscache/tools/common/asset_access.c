#include "asset_access.h"
#include "tool_posix_compat.h" /* tool_mkdir, and the POSIX bits MinGW lacks */

#include "datatypes/maps.h"
#include "xtea_config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
tool_bytes_free(struct Tool_Bytes* b)
{
    if( !b )
        return;
    free(b->data);
    b->data = NULL;
    b->size = 0;
}

int
tool_dat2_create(const char* cache_dir)
{
    /* Must match SECTOR_SIZE in src/dat2disk.c: the reserved sector 0 this
     * writes is the one RSCache_Dat2DiskWriteArchive writes on a fresh file,
     * and a short one would leave the first real archive overlapping it. */
    enum
    {
        TOOL_DAT2_SECTOR_SIZE = 520
    };
    char path[1024];
    FILE* f;
    uint8_t reserved[TOOL_DAT2_SECTOR_SIZE];

    assert(cache_dir);
    tool_mkdir(cache_dir);

    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", cache_dir);

    /* Already a cache here: leave it alone. An existing .dat2 is either a real
     * cache or a previous run's, and truncating it would turn "pack into this
     * directory" into "silently discard what was there". */
    f = fopen(path, "rb");
    if( f )
    {
        fclose(f);
        return 1;
    }

    f = fopen(path, "wb");
    if( !f )
    {
        fprintf(stderr, "Failed to create dat2 cache: %s\n", path);
        return 0;
    }

    memset(reserved, 0, sizeof(reserved));
    if( fwrite(reserved, 1, sizeof(reserved), f) != sizeof(reserved) )
    {
        fprintf(stderr, "Failed to write the reserved sector: %s\n", path);
        fclose(f);
        return 0;
    }

    fclose(f);
    return 1;
}

int
tool_dat2_open(
    const char* cache_dir,
    const struct RSCache* profile,
    struct Tool_Dat2Cache* out)
{
    assert(cache_dir && profile && out);
    memset(out, 0, sizeof(*out));
    out->profile = *profile;
    out->disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !out->disk )
    {
        fprintf(stderr, "Failed to open dat2 cache: %s\n", cache_dir);
        return 0;
    }
    RSCache_Dat2DiskSetProfile(out->disk, &out->profile);
    /* A revision whose map locs are XTEA-keyed (OldSchool before 237) cannot
     * read or write them without the cache's keys, which ship beside it as
     * xteas.json. Without the file those squares stay unreadable, as before. */
    if( RSCache_MapLocsEncrypted(&out->profile) )
    {
        char keys[1100];

        snprintf(keys, sizeof(keys), "%s/xteas.json", cache_dir);
        if( RSCache_XteaConfigLoadKeys(keys) > 0 )
            printf("Loaded the map keys in %s\n", keys);
    }
    return 1;
}

void
tool_dat2_close(struct Tool_Dat2Cache* c)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !c )
        return;
    if( c->disk )
        RSCache_Dat2DiskFree(c->disk);
    memset(c, 0, sizeof(*c));
}

int
tool_dat1_open(
    const char* cache_dir,
    const struct RSCache* profile,
    struct Tool_Dat1Cache* out)
{
    assert(cache_dir && profile && out);
    memset(out, 0, sizeof(*out));
    out->profile = *profile;
    out->disk = RSCache_Dat1DiskNewFromDirectory(cache_dir);
    if( !out->disk )
    {
        fprintf(stderr, "Failed to open dat1 cache: %s\n", cache_dir);
        return 0;
    }

    struct RSCache_Dat1DiskArchive* archive = RSCache_Dat1DiskArchiveNewLoad(
        out->disk, RSCACHE_DAT1_DISK_TABLE_CONFIGS, RSCACHE_DAT1_CONFIG_CONFIGS);
    if( archive )
    {
        out->configs = RSCache_FileListDatNewFromDecode(archive->data, archive->data_size);
        RSCache_Dat1DiskArchiveFree(archive);
    }
    return 1;
}

void
tool_dat1_close(struct Tool_Dat1Cache* c)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !c )
        return;
    if( c->configs )
        RSCache_FileListDatFree(c->configs);
    if( c->disk )
        RSCache_Dat1DiskFree(c->disk);
    memset(c, 0, sizeof(*c));
}

static int
file_global_id(
    const struct RSCache_RecordAddress* addr,
    int archive_id,
    int file_id)
{
    if( addr->group_shift == 0 )
        return file_id;
    return (archive_id << addr->group_shift) + file_id;
}

struct RSCache_Dat2ConfigNpc*
tool_dat2_npc_load(
    struct Tool_Dat2Cache* c,
    int npc_id)
{
    return tool_dat2_npc_load_checked(c, npc_id, NULL);
}

struct RSCache_Dat2ConfigNpc*
tool_dat2_npc_load_checked(
    struct Tool_Dat2Cache* c,
    int npc_id,
    int* out_exact)
{
    assert(c && c->disk);
    if( out_exact )
        *out_exact = 0;
    struct RSCache_RecordAddress addr =
        RSCache_RecordAddressFor(&c->profile, RSCACHE_TYPE_NPC);
    int table;
    int archive_id;

    if( addr.group_shift == 0 )
    {
        table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
        archive_id = RSCACHE_DAT2_CONFIG_KIND_NPC;
    }
    else
    {
        table = RSCache_Dat2DiskTableId(c->disk, addr.table);
        archive_id = npc_id >> addr.group_shift;
    }

    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, table, archive_id);
    if( !archive )
        return NULL;
    if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache local = c->profile;

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_Dat2ConfigNpc* npc = NULL;
    for( int i = 0; i < files->file_count; i++ )
    {
        if( files->file_sizes[i] <= 0 )
            continue;
        int file_id = (archive->file_ids && i < archive->file_count) ? archive->file_ids[i] : i;
        int id = file_global_id(&addr, archive->archive_id, file_id);
        if( id != npc_id )
            continue;
        npc = RSCache_Dat2ConfigNpcNewDecodeProfile(
            &local, files->files[i], files->file_sizes[i]);
        if( npc && out_exact )
            *out_exact = npc->_consumed == files->file_sizes[i];
        break;
    }

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    return npc;
}

/** One group's npcs, decoded at that group's own revision. Returns 0 if the
 *  visitor asked to stop. */
static int
walk_npc_group(
    struct Tool_Dat2Cache* c,
    const struct RSCache_RecordAddress* addr,
    struct RSCache_Dat2DiskArchive* archive,
    Tool_Dat2NpcVisitor visit,
    void* user)
{
    struct RSCache local = c->profile;

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
        return 1;

    int keep_going = 1;
    for( int i = 0; i < files->file_count && keep_going; i++ )
    {
        if( files->file_sizes[i] <= 0 )
            continue;
        int file_id = (archive->file_ids && i < archive->file_count) ? archive->file_ids[i] : i;
        int id = file_global_id(addr, archive->archive_id, file_id);
        struct RSCache_Dat2ConfigNpc* npc =
            RSCache_Dat2ConfigNpcNewDecodeProfile(&local, files->files[i], files->file_sizes[i]);
        if( !npc )
            continue;
        keep_going = visit(id, npc, user);
        RSCache_Dat2ConfigNpcFree(npc);
    }

    RSCache_FileListFree(files);
    return keep_going;
}

int
tool_dat2_npc_walk_all(
    struct Tool_Dat2Cache* c,
    Tool_Dat2NpcVisitor visit,
    void* user)
{
    assert(c);
    assert(c->disk);
    assert(visit);

    struct RSCache_RecordAddress addr =
        RSCache_RecordAddressFor(&c->profile, RSCACHE_TYPE_NPC);

    if( addr.group_shift == 0 )
    {
        int table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(c->disk, table, RSCACHE_DAT2_CONFIG_KIND_NPC);
        if( !archive )
            return 0;
        int ok = RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) &&
                 archive->file_count > 0;
        if( ok )
            walk_npc_group(c, &addr, archive, visit, user);
        RSCache_Dat2DiskArchiveFree(archive);
        return ok;
    }

    int table_id = RSCache_Dat2DiskTableId(c->disk, addr.table);
    struct RSCache_ReferenceTable* table =
        table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT ? NULL : c->disk->tables[table_id];
    if( !table )
        return 0;

    for( int i = 0; i < table->id_count; i++ )
    {
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(c->disk, table_id, table->ids[i]);
        if( !archive )
            continue;
        int keep_going = 1;
        if( RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) && archive->file_count > 0 )
            keep_going = walk_npc_group(c, &addr, archive, visit, user);
        RSCache_Dat2DiskArchiveFree(archive);
        if( !keep_going )
            break;
    }
    return 1;
}

struct RSCache_Dat1ConfigNpc*
tool_dat1_npc_load(
    struct Tool_Dat1Cache* c,
    int npc_id)
{
    assert(c && c->configs);
    int data_idx = RSCache_FileListDatFindFileByName(c->configs, "npc.dat");
    int index_idx = RSCache_FileListDatFindFileByName(c->configs, "npc.idx");
    if( data_idx < 0 || index_idx < 0 )
        return NULL;

    struct RSCache_FileListDatIndexed* indexed = RSCache_FileListDatIndexedNewFromDecode(
        c->configs->files[index_idx],
        c->configs->file_sizes[index_idx],
        c->configs->files[data_idx],
        c->configs->file_sizes[data_idx]);
    if( !indexed || npc_id < 0 || npc_id >= indexed->offset_count )
    {
        if( indexed )
            RSCache_FileListDatIndexedFree(indexed);
        return NULL;
    }

    int offset = indexed->offsets[npc_id];
    int next = (npc_id + 1 < indexed->offset_count) ? indexed->offsets[npc_id + 1]
                                                    : indexed->data_size;
    if( offset < 0 || next < offset || next > indexed->data_size )
    {
        RSCache_FileListDatIndexedFree(indexed);
        return NULL;
    }

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(
        &buffer, (uint8_t*)indexed->data + offset, (uint32_t)(next - offset));
    struct RSCache_Dat1ConfigNpc* npc = RSCache_Dat1ConfigNpcDecodeOne(&buffer);
    RSCache_FileListDatIndexedFree(indexed);
    return npc;
}

struct RSCache_Dat2ConfigSequence*
tool_dat2_seq_load(
    struct Tool_Dat2Cache* c,
    int seq_id)
{
    assert(c && c->disk);
    struct RSCache_RecordAddress addr =
        RSCache_RecordAddressFor(&c->profile, RSCACHE_TYPE_SEQUENCE);
    int table;
    int archive_id;

    if( addr.group_shift == 0 )
    {
        table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
        archive_id = RSCACHE_DAT2_CONFIG_KIND_SEQUENCE;
    }
    else
    {
        table = RSCache_Dat2DiskTableId(c->disk, addr.table);
        archive_id = seq_id >> addr.group_shift;
    }

    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, table, archive_id);
    if( !archive )
        return NULL;
    if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache local = c->profile;

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_Dat2ConfigSequence* seq = NULL;
    for( int i = 0; i < files->file_count; i++ )
    {
        if( files->file_sizes[i] <= 0 )
            continue;
        int file_id = (archive->file_ids && i < archive->file_count) ? archive->file_ids[i] : i;
        int id = file_global_id(&addr, archive->archive_id, file_id);
        if( id != seq_id )
            continue;
        seq = RSCache_Dat2ConfigSequenceNewDecodeProfile(
            &local, files->files[i], files->file_sizes[i]);
        if( seq )
            seq->id = id;
        break;
    }

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    return seq;
}

static int
load_seq_group(
    struct Tool_Dat2Cache* c,
    const struct RSCache_RecordAddress* addr,
    struct RSCache_Dat2DiskArchive* archive,
    struct RSCache_Dat2ConfigSequence*** seqs,
    int** ids,
    int* count,
    int* capacity)
{
    struct RSCache local = c->profile;

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
        return 0;

    for( int i = 0; i < files->file_count; i++ )
    {
        if( files->file_sizes[i] <= 0 )
            continue;
        int file_id = (archive->file_ids && i < archive->file_count) ? archive->file_ids[i] : i;
        int id = file_global_id(addr, archive->archive_id, file_id);
        struct RSCache_Dat2ConfigSequence* seq =
            RSCache_Dat2ConfigSequenceNewDecodeProfile(
                &local, files->files[i], files->file_sizes[i]);
        if( !seq )
            continue;
        seq->id = id;

        if( *count >= *capacity )
        {
            int new_cap = *capacity == 0 ? 256 : (*capacity) * 2;
            struct RSCache_Dat2ConfigSequence** ns =
                realloc(*seqs, (size_t)new_cap * sizeof(*ns));
            int* ni = realloc(*ids, (size_t)new_cap * sizeof(*ni));
            if( !ns || !ni )
            {
                RSCache_Dat2ConfigSequenceFree(seq);
                free(ns);
                free(ni);
                RSCache_FileListFree(files);
                return 0;
            }
            *seqs = ns;
            *ids = ni;
            *capacity = new_cap;
        }
        (*seqs)[*count] = seq;
        (*ids)[*count] = id;
        (*count)++;
    }

    RSCache_FileListFree(files);
    return 1;
}

int
tool_dat2_seq_load_all(
    struct Tool_Dat2Cache* c,
    struct RSCache_Dat2ConfigSequence*** out_seqs,
    int** out_ids,
    int* out_count)
{
    assert(c && out_seqs && out_ids && out_count);
    *out_seqs = NULL;
    *out_ids = NULL;
    *out_count = 0;

    struct RSCache_RecordAddress addr =
        RSCache_RecordAddressFor(&c->profile, RSCACHE_TYPE_SEQUENCE);
    int capacity = 0;
    int count = 0;
    struct RSCache_Dat2ConfigSequence** seqs = NULL;
    int* ids = NULL;

    if( addr.group_shift == 0 )
    {
        int table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
        struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(
            c->disk, table, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE);
        if( !archive )
            return 0;
        if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            return 0;
        }
        int ok = load_seq_group(c, &addr, archive, &seqs, &ids, &count, &capacity);
        RSCache_Dat2DiskArchiveFree(archive);
        if( !ok )
        {
            for( int i = 0; i < count; i++ )
                RSCache_Dat2ConfigSequenceFree(seqs[i]);
            free(seqs);
            free(ids);
            return 0;
        }
    }
    else
    {
        int table_id = RSCache_Dat2DiskTableId(c->disk, addr.table);
        struct RSCache_ReferenceTable* table =
            table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT ? NULL : c->disk->tables[table_id];
        if( !table )
            return 0;
        for( int i = 0; i < table->id_count; i++ )
        {
            int archive_id = table->ids[i];
            struct RSCache_Dat2DiskArchive* archive =
                RSCache_Dat2DiskArchiveNewLoad(c->disk, table_id, archive_id);
            if( !archive )
                continue;
            if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) ||
                archive->file_count <= 0 )
            {
                RSCache_Dat2DiskArchiveFree(archive);
                continue;
            }
            int ok = load_seq_group(c, &addr, archive, &seqs, &ids, &count, &capacity);
            RSCache_Dat2DiskArchiveFree(archive);
            if( !ok )
            {
                for( int j = 0; j < count; j++ )
                    RSCache_Dat2ConfigSequenceFree(seqs[j]);
                free(seqs);
                free(ids);
                return 0;
            }
        }
    }

    *out_seqs = seqs;
    *out_ids = ids;
    *out_count = count;
    return 1;
}

struct RSCache_Dat1ConfigSeqList*
tool_dat1_seq_list_load(struct Tool_Dat1Cache* c)
{
    assert(c && c->configs);
    int idx = RSCache_FileListDatFindFileByName(c->configs, "seq.dat");
    if( idx < 0 )
        return NULL;
    return RSCache_Dat1ConfigSeqListNewDecode(
        c->configs->files[idx], c->configs->file_sizes[idx]);
}

struct RSCache_Dat2ConfigBas*
tool_dat2_bas_load(
    struct Tool_Dat2Cache* c,
    int bas_id)
{
    assert(c && c->disk);
    /* BasType lives in config group 32 on RS2. OSRS uses the same numeric id for
     * hitsplat, so only call this when the profile is RS2 dat2. */
    int table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, table, RSCACHE_DAT2_CONFIG_KIND_BAS);
    if( !archive )
        return NULL;
    if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_Dat2ConfigBas* bas = NULL;
    for( int i = 0; i < files->file_count; i++ )
    {
        if( files->file_sizes[i] <= 0 )
            continue;
        int file_id = (archive->file_ids && i < archive->file_count) ? archive->file_ids[i] : i;
        if( file_id != bas_id )
            continue;
        bas = RSCache_Dat2ConfigBasNewDecodeProfile(
            &c->profile, files->files[i], files->file_sizes[i]);
        break;
    }

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    return bas;
}

int
tool_archive_file_position(
    const struct RSCache_Dat2DiskArchive* archive,
    int file_id)
{
    assert(archive);
    if( archive->file_ids )
    {
        for( int i = 0; i < archive->file_count; i++ )
        {
            if( archive->file_ids[i] == file_id )
                return i;
        }
        return -1;
    }
    if( file_id >= 0 && file_id < archive->file_count )
        return file_id;
    return -1;
}

int
tool_dat2_seq_framemap_id(
    struct Tool_Dat2Cache* c,
    const struct RSCache_Dat2ConfigSequence* seq,
    int verbose)
{
    assert(c && seq);
    if( !seq->frame_ids || seq->frame_count <= 0 )
        return -1;

    int frame_id = seq->frame_ids[0];
    int archive_id = (frame_id >> 16) & 0xFFFF;
    int file_id = frame_id & 0xFFFF;
    int anim_table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_ANIMATIONS);

    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, anim_table, archive_id);
    if( !archive )
    {
        if( verbose )
            fprintf(stderr, "warn: failed to load anim archive %d\n", archive_id);
        return -1;
    }
    if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
    {
        if( verbose )
            fprintf(stderr, "warn: anim archive %d has no metadata\n", archive_id);
        RSCache_Dat2DiskArchiveFree(archive);
        return -1;
    }

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return -1;
    }

    int pos = tool_archive_file_position(archive, file_id);
    int framemap_id = -1;
    if( pos >= 0 && pos < files->file_count && files->file_sizes[pos] > 0 )
    {
        framemap_id = RSCache_Dat2FrameFramemapIdFromFileProfile(
            &c->profile, files->files[pos], files->file_sizes[pos]);
    }
    else if( verbose )
    {
        fprintf(
            stderr,
            "warn: seq %d frame file %d not in archive %d\n",
            seq->id,
            file_id,
            archive_id);
    }

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    return framemap_id;
}

struct RSCache_Dat2Framemap*
tool_dat2_framemap_load(
    struct Tool_Dat2Cache* c,
    int framemap_id)
{
    assert(c);
    return RSCache_PorcelainDat2FramemapNewFromCache(c->disk, framemap_id);
}

struct RSCache_Dat2AnimMaya*
tool_dat2_animaya_load(
    struct Tool_Dat2Cache* c,
    int anim_maya_id)
{
    assert(c && c->disk);
    if( anim_maya_id <= 0 )
        return NULL;

    int table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_ANIMAYAS);
    if( table == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return NULL;

    int archive_id = (anim_maya_id >> 16) & 0xFFFF;
    int file_id = anim_maya_id & 0xFFFF;

    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, table, archive_id);
    if( !archive )
        return NULL;
    if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_Dat2AnimMaya* maya = NULL;
    int pos = tool_archive_file_position(archive, file_id);
    if( pos >= 0 && pos < files->file_count && files->file_sizes[pos] > 0 )
        maya = RSCache_Dat2AnimMayaNewDecode(
            anim_maya_id, files->files[pos], files->file_sizes[pos]);

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    return maya;
}

struct RSCache_Dat2SkeletalBase*
tool_dat2_skeletal_base_load(
    struct Tool_Dat2Cache* c,
    int base_id)
{
    assert(c && c->disk);
    if( base_id < 0 )
        return NULL;

    struct RSCache_Dat2Framemap* fm = tool_dat2_framemap_load(c, base_id);
    if( !fm )
        return NULL;

    struct RSCache_Dat2SkeletalBase* base = RSCache_Dat2SkeletalBaseNewFromFramemap(fm);
    RSCache_Dat2FramemapFree(fm);
    return base;
}

int
tool_dat2_seq_rig_id(
    struct Tool_Dat2Cache* c,
    const struct RSCache_Dat2ConfigSequence* seq,
    int* out_is_skeletal)
{
    assert(c && seq);
    if( out_is_skeletal )
        *out_is_skeletal = 0;

    if( seq->frame_ids && seq->frame_count > 0 )
        return tool_dat2_seq_framemap_id(c, seq, 0);

    if( seq->anim_maya_id <= 0 )
        return -1;

    struct RSCache_Dat2AnimMaya* maya = tool_dat2_animaya_load(c, seq->anim_maya_id);
    if( !maya )
        return -1;

    int base_id = maya->base_id;
    RSCache_Dat2AnimMayaFree(maya);

    if( base_id < 0 )
        return -1;
    if( out_is_skeletal )
        *out_is_skeletal = 1;
    return base_id;
}

struct RSCache_Dat2Frame*
tool_dat2_frame_load(
    struct Tool_Dat2Cache* c,
    struct RSCache_Dat2Framemap* framemap,
    int packed_frame_id)
{
    assert(c && c->disk);

    int archive_id = (packed_frame_id >> 16) & 0xFFFF;
    int file_id = packed_frame_id & 0xFFFF;
    int anim_table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_ANIMATIONS);

    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, anim_table, archive_id);
    if( !archive )
        return NULL;
    if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    struct RSCache_Dat2Frame* frame = NULL;
    int pos = tool_archive_file_position(archive, file_id);
    if( pos >= 0 && pos < files->file_count && files->file_sizes[pos] > 0 )
        frame = RSCache_Dat2FrameNewDecodeProfile(
            &c->profile, packed_frame_id, framemap, files->files[pos], files->file_sizes[pos]);

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    return frame;
}

struct RSCache_Model*
tool_dat2_model_load(
    struct Tool_Dat2Cache* c,
    int model_id)
{
    assert(c);
    int table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_MODELS);
    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, table, model_id);
    if( !archive )
        return NULL;
    struct RSCache_Model* model = RSCache_ModelNewDecodeProfile(
        &c->profile, (const uint8_t*)archive->data, archive->data_size);
    RSCache_Dat2DiskArchiveFree(archive);
    return model;
}

struct RSCache_Model*
tool_dat1_model_load(
    struct Tool_Dat1Cache* c,
    int model_id)
{
    assert(c);
    struct RSCache_Dat1DiskArchive* archive = RSCache_Dat1DiskArchiveNewLoad(
        c->disk, RSCACHE_DAT1_DISK_TABLE_MODELS, model_id);
    if( !archive )
        return NULL;
    struct RSCache_Model* model = RSCache_ModelNewDecodeProfile(
        &c->profile, (const uint8_t*)archive->data, archive->data_size);
    RSCache_Dat1DiskArchiveFree(archive);
    return model;
}

int
tool_dat2_archive_bytes(
    struct Tool_Dat2Cache* c,
    int table_id,
    int archive_id,
    struct Tool_Bytes* out)
{
    assert(c && out);
    memset(out, 0, sizeof(*out));
    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(c->disk, table_id, archive_id);
    if( !archive )
        return 0;
    out->data = (uint8_t*)archive->data;
    out->size = archive->data_size;
    archive->data = NULL; /* transfer ownership */
    RSCache_Dat2DiskArchiveFree(archive);
    return 1;
}

int
tool_dat2_config_ids(
    struct Tool_Dat2Cache* c,
    enum RSCache_Type type,
    int config_kind,
    int** out_ids,
    int* out_count)
{
    struct RSCache_RecordAddress addr = RSCache_RecordAddressFor(&c->profile, type);
    int* ids = NULL;
    int count = 0, cap = 0, table;
    int groups[4096];
    int group_count = 0;

    *out_ids = NULL;
    *out_count = 0;

    if( addr.group_shift == 0 )
    {
        table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
        groups[group_count++] = config_kind;
    }
    else
    {
        int table_id = RSCache_Dat2DiskTableId(c->disk, addr.table);
        struct RSCache_ReferenceTable* rt =
            table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT ? NULL : c->disk->tables[table_id];
        if( !rt )
            return 0;
        table = table_id;
        for( int i = 0; i < rt->id_count && group_count < 4096; i++ )
            groups[group_count++] = rt->ids[i];
    }

    for( int g = 0; g < group_count; g++ )
    {
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(c->disk, table, groups[g]);
        if( !archive )
            continue;
        if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        for( int i = 0; i < archive->file_count; i++ )
        {
            int file_id = archive->file_ids ? archive->file_ids[i] : i;
            int global = addr.group_shift == 0
                             ? file_id
                             : ((groups[g] << addr.group_shift) | (file_id & addr.file_mask));
            if( count == cap )
            {
                int next = cap ? cap * 2 : 1024;
                int* grown = realloc(ids, (size_t)next * sizeof(int));
                if( !grown )
                {
                    free(ids);
                    RSCache_Dat2DiskArchiveFree(archive);
                    return 0;
                }
                ids = grown;
                cap = next;
            }
            ids[count++] = global;
        }
        RSCache_Dat2DiskArchiveFree(archive);
    }
    *out_ids = ids;
    *out_count = count;
    return 1;
}

int
tool_dat2_idk_models(
    struct Tool_Dat2Cache* c,
    int** out_ids,
    int* out_count)
{
    struct RSCache_RecordAddress addr = RSCache_RecordAddressFor(&c->profile, RSCACHE_TYPE_IDK);
    int* idk_ids = NULL;
    int idk_count = 0;
    int* models = NULL;
    int count = 0, cap = 0;
    unsigned char part_taken[32] = { 0 };

    *out_ids = NULL;
    *out_count = 0;
    if( !tool_dat2_config_ids(
            c, RSCACHE_TYPE_IDK, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, &idk_ids, &idk_count) )
        return 0;

    for( int i = 0; i < idk_count; i++ )
    {
        int table, archive_id;
        struct RSCache_Dat2DiskArchive* archive;
        struct RSCache_FileList* files;

        if( addr.group_shift == 0 )
        {
            table = RSCache_Dat2DiskTableId(c->disk, RSCACHE_DAT2_TABLE_CONFIGS);
            archive_id = RSCACHE_DAT2_CONFIG_KIND_IDENTKIT;
        }
        else
        {
            table = RSCache_Dat2DiskTableId(c->disk, addr.table);
            archive_id = idk_ids[i] >> addr.group_shift;
        }
        archive = RSCache_Dat2DiskArchiveNewLoad(c->disk, table, archive_id);
        if( !archive )
            continue;
        if( !RSCache_Dat2DiskArchiveInitMetadata(c->disk, archive) || archive->file_count <= 0 )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        files = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( !files )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        for( int k = 0; k < files->file_count; k++ )
        {
            int file_id = archive->file_ids ? archive->file_ids[k] : k;
            int global = addr.group_shift == 0
                             ? file_id
                             : ((archive_id << addr.group_shift) | (file_id & addr.file_mask));
            struct RSCache_Dat2ConfigIdk* idk;
            if( global != idk_ids[i] || files->file_sizes[k] <= 0 )
                continue;
            idk = RSCache_Dat2ConfigIdkNewDecode(files->files[k], files->file_sizes[k]);
            if( !idk )
                break;
            /* One kit per body part. Every hairstyle, beard and jaw is an
             * identikit too, and merging the lot draws a few hundred heads on
             * top of each other — enough geometry to hide the rig entirely. */
            if( idk->body_part_id >= 0 && idk->body_part_id < 32 )
            {
                if( part_taken[idk->body_part_id] )
                {
                    RSCache_Dat2ConfigIdkFree(idk);
                    break;
                }
                part_taken[idk->body_part_id] = 1;
            }
            for( int m = 0; m < idk->model_ids_count; m++ )
            {
                if( count == cap )
                {
                    int next = cap ? cap * 2 : 256;
                    int* grown = realloc(models, (size_t)next * sizeof(int));
                    if( !grown )
                        break;
                    models = grown;
                    cap = next;
                }
                models[count++] = idk->model_ids[m];
            }
            RSCache_Dat2ConfigIdkFree(idk);
            break;
        }
        RSCache_FileListFree(files);
        RSCache_Dat2DiskArchiveFree(archive);
    }
    free(idk_ids);
    *out_ids = models;
    *out_count = count;
    return 1;
}
