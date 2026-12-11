#include "music_patch.h"
#include "../forms/music/music_forms.h"

/*
 * The public patch entry points. The decoder is the patch_v1 form
 * (src/forms/music/patch_v1.c): every dat2 revision lays patches out that way,
 * and the decode takes no profile, so these forward to it unconditionally.
 */

struct RSCache_MusicPatch*
RSCache_MusicPatchNewDecode(
    const char* data,
    int data_size)
{
    return patch_v1_decode(data, data_size);
}

void
RSCache_MusicPatchFree(struct RSCache_MusicPatch* patch)
{
    patch_record_free(patch);
}
