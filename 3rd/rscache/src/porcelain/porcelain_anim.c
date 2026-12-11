#include "porcelain_anim.h"

#include "../dat2disk.h"
#include "../datatypes/dat2_animaya.h"
#include "../datatypes/dat2_frame.h"
#include "../datatypes/dat2_framemap.h"
#include "../reference_table.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

struct RSCache_Dat2Frame*
RSCache_PorcelainDat2FrameNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int frame_id,
    struct RSCache_Dat2Framemap* framemap)
{
    struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(
        cache, RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_ANIMATIONS), frame_id);
    if( !archive )
    {
        printf("Failed to load frame %d\n", frame_id);
        return NULL;
    }

    struct RSCache_Dat2Frame* frame = RSCache_Dat2FrameNewDecodeProfile(
        RSCache_Dat2DiskProfile(cache),
        frame_id,
        framemap,
        archive->data,
        archive->data_size);

    RSCache_Dat2DiskArchiveFree(archive);

    return frame;
}

struct RSCache_Dat2Framemap*
RSCache_PorcelainDat2FramemapNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int framemap_id)
{
    struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(
        cache, RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_SKELETONS), framemap_id);
    if( !archive )
    {
        printf("Failed to load framemap %d\n", framemap_id);
        return NULL;
    }

    struct RSCache_Dat2Framemap* framemap = RSCache_Dat2FramemapNewDecodeProfile(
        RSCache_Dat2DiskProfile(cache), framemap_id, archive->data, archive->data_size);

    RSCache_Dat2DiskArchiveFree(archive);

    return framemap;
}

struct RSCache_Dat2AnimMaya*
RSCache_PorcelainDat2AnimMayaNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int anim_maya_id)
{
    struct RSCache_Dat2AnimMaya* maya = NULL;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    assert(cache);

    int archive_id = anim_maya_id >> 16;

    /* Maya skeletal animation is an OldSchool table. A 643 cache puts varbits at that
     * id, so there is nothing here to read rather than something that fails to decode. */
    int animayas_table = RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_ANIMAYAS);
    if( animayas_table == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return NULL;

    archive = RSCache_Dat2DiskArchiveNewLoad(cache, animayas_table, archive_id);
    if( !archive )
        return NULL;

    struct RSCache_ReferenceTable* table =
        RSCache_Dat2DiskReferenceTable(cache, animayas_table);
    maya = RSCache_Dat2AnimMayaNewFromArchive(table, archive, anim_maya_id);
    RSCache_Dat2DiskArchiveFree(archive);
    return maya;
}
