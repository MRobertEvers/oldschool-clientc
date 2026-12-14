/*
 * The one question of devstore.h that needs the overlay read whole: which
 * indexes a cache folder has. Links rscache (dat2overlay.h); devstore.c does
 * not.
 */
#include "devstore.h"

#include "dat2overlay.h"

#include <assert.h>
#include <stdio.h>

static int
dr_file_exists(const char* path)
{
    FILE* f = fopen(path, "rb");

    if( !f )
        return 0;
    fclose(f);
    return 1;
}

int
DevStore_HasTable(
    const char* dir,
    int index)
{
    char path[1200];
    struct RSCache_Dat2Overlay* overlay;
    int has = 0;

    assert(dir);
    assert(index >= 0);
    assert(index <= 255);
    snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, index);
    if( dr_file_exists(path) )
        return 1;
    overlay = RSCache_Dat2OverlayPresent(dir) ? RSCache_Dat2OverlayLoad(dir, NULL, 0) : NULL;
    if( !overlay )
        return 0;
    for( int i = 0; i < overlay->entry_count && !has; i++ )
        has = overlay->entries[i].index == index &&
              overlay->entries[i].kind == RSCACHE_DAT2_OVERLAY_BYTES;
    if( !has && overlay->base_dir[0] )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", overlay->base_dir, index);
        has = dr_file_exists(path);
    }
    RSCache_Dat2OverlayFree(overlay);
    return has;
}
