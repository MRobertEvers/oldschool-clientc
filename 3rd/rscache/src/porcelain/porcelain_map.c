#include "porcelain_map.h"

#include "../dat2disk.h"
#include "../datatypes/maps.h"
#include "../filelist.h"
#include "../rscache_profile.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct RSCache_MapTerrain*
RSCache_PorcelainMapTerrainNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z)
{
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_MapTerrain* map_terrain = NULL;
    struct RSCache_FileList* files = NULL;
    char* data;
    int size;
    int file_index;
    int archive_id = RSCache_MapDat2ArchiveId(cache, map_x, map_z, false, &file_index);

    if( archive_id == -1 )
    {
        printf("Failed to load map terrain %d, %d (archive_id: %d)\n", map_x, map_z, archive_id);
        return NULL;
    }

    archive = RSCache_Dat2DiskArchiveNewLoad(
        cache, RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MAPS), archive_id);
    if( !archive )
    {
        printf("Failed to load map terrain %d, %d cache_load\n", map_x, map_z);
        return NULL;
    }
    RSCache_Dat2DiskArchiveInitMetadata(cache, archive);

    if( !RSCache_MapDat2Payload(cache, archive, false, &data, &size, &files) )
    {
        printf("Failed to load map terrain %d, %d (grouped payload)\n", map_x, map_z);
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    map_terrain = RSCache_MapTerrainNewFromDecodeFlags(
        data,
        size,
        map_x,
        map_z,
        RSCache_MapTerrainFlags(RSCache_Dat2DiskProfile(cache)));
    RSCache_FileListFree(files);
    if( !map_terrain )
    {
        printf("Failed to load map terrain %d, %d terrain_new_from_decode\n", map_x, map_z);
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }

    RSCache_Dat2DiskArchiveFree(archive);

    return map_terrain;
}

struct RSCache_MapLocs*
RSCache_PorcelainMapLocsNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z)
{
    assert(cache);
    const struct RSCache* profile = RSCache_Dat2DiskProfile(cache);
    assert(profile && "Dat2DiskSetProfile required before map loc load");

    int file_index;
    int archive_id = RSCache_MapDat2ArchiveId(cache, map_x, map_z, true, &file_index);
    struct RSCache_MapLocs* map_locs = NULL;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_FileList* files = NULL;
    int maps_table = RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MAPS);
    uint32_t* xtea_key = NULL;
    char* data;
    int size;

    if( archive_id < 0 )
    {
        printf("Failed to load map %d, %d (archive_id)\n", map_x, map_z);
        goto error;
    }

    if( RSCache_MapLocsEncrypted(profile) )
    {
        xtea_key = RSCache_Dat2DiskArchiveXteaKey(cache, maps_table, archive_id);
        if( !xtea_key )
        {
            printf("Failed to load xtea key for map %d, %d\n", map_x, map_z);
            goto error;
        }
    }

    archive =
        RSCache_Dat2DiskArchiveNewLoadDecrypted(cache, maps_table, archive_id, xtea_key);
    if( !archive )
    {
        printf("Failed to load map %d, %d\n", map_x, map_z);
        goto error;
    }
    RSCache_Dat2DiskArchiveInitMetadata(cache, archive);

    if( !RSCache_MapDat2Payload(cache, archive, true, &data, &size, &files) )
    {
        printf("Failed to load map %d, %d (grouped payload)\n", map_x, map_z);
        goto error;
    }

    map_locs = RSCache_MapLocsNewDecode(data, size);
    RSCache_FileListFree(files);
    files = NULL;
    if( !map_locs )
    {
        printf("Failed to load map %d, %d\n", map_x, map_z);
        goto error;
    }

    RSCache_Dat2DiskArchiveFree(archive);

    return map_locs;

error:
    RSCache_FileListFree(files);
    RSCache_MapLocsFree(map_locs);
    RSCache_Dat2DiskArchiveFree(archive);
    return NULL;
}
