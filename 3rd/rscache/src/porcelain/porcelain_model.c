#include "porcelain_model.h"

#include "../dat2disk.h"
#include "../datatypes/model.h"

#include <stdint.h>
#include <stdio.h>

struct RSCache_Model*
RSCache_PorcelainModelNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int model_id)
{
    struct RSCache_Model* model = NULL;
    struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(
        cache, RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MODELS), model_id);
    if( !archive )
    {
        printf("Failed to load model %d\n", model_id);
        return NULL;
    }

    /* The disk's profile picks the revision's model set. A disk never told
     * its profile decodes through the legacy bridge (sniff every stamp). */
    const struct RSCache* profile = RSCache_Dat2DiskProfile(cache);
    if( profile )
        model = RSCache_ModelNewDecodeProfile(
            profile, (const uint8_t*)archive->data, archive->data_size);
    else
        model = RSCache_ModelNewDecode((uint8_t*)archive->data, archive->data_size);

    RSCache_Dat2DiskArchiveFree(archive);

    return model;
}
