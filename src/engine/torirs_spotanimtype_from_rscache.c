#include "mem/torirs_mem.h"
#include "engine/torirs_spotanimtype_from_rscache.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* A copy of `count` ints (NULL for none) from the asset group, owned by the
 * spotanim type (ToriRS_SpotanimtypeFree). */
static int*
spotanim_list_copy(
    const int* src,
    int count)
{
    assert(count >= 0);
    if( count == 0 )
        return NULL;
    assert(src);
    int* dst = ToriMem_Calloc(ToriMem_Assets(), (size_t)count, sizeof(*dst));
    assert(dst);
    memcpy(dst, src, (size_t)count * sizeof(*dst));
    return dst;
}

struct ToriRS_Spotanimtype*
ToriRS_SpotanimtypeFromRSCacheDat1(
    int spotanim_id,
    const struct RSCache_Dat1ConfigSpotanim* src)
{
    struct ToriRS_Spotanimtype* dst;

    assert(src);
    dst = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*dst));
    assert(dst);

    dst->id = spotanim_id;
    dst->model = src->model;
    dst->seq = src->anim;
    dst->resizeh = src->resizeh;
    dst->resizev = src->resizev;
    dst->angle = src->angle;
    dst->ambient = src->ambient;
    dst->contrast = src->contrast;
    /* The 2004 SpotType has six slots and recolours all six only when the
     * first source is set; dat1 has no retexture opcodes. */
    dst->recol_count = src->recol_s[0] != 0 ? 6 : 0;
    dst->retex_count = 0;
    dst->recol_s = spotanim_list_copy(src->recol_s, dst->recol_count);
    dst->recol_d = spotanim_list_copy(src->recol_d, dst->recol_count);

    return dst;
}

struct ToriRS_Spotanimtype*
ToriRS_SpotanimtypeFromRSCacheDat2(
    int spotanim_id,
    const struct RSCache_Dat2ConfigSpotanim* src)
{
    struct ToriRS_Spotanimtype* dst;

    assert(src);
    dst = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*dst));
    assert(dst);

    dst->id = spotanim_id;
    dst->model = src->model;
    dst->seq = src->anim;
    dst->resizeh = src->resizeh;
    dst->resizev = src->resizev;
    dst->angle = src->angle;
    dst->ambient = src->ambient;
    dst->contrast = src->contrast;
    dst->not_pickable = src->unknown10;
    /* Every pair the record carries (the decoder allocates to the count). */
    dst->recol_count = src->recol_count;
    dst->retex_count = src->retex_count;
    dst->recol_s = spotanim_list_copy(src->recol_s, src->recol_count);
    dst->recol_d = spotanim_list_copy(src->recol_d, src->recol_count);
    dst->retex_s = spotanim_list_copy(src->retex_s, src->retex_count);
    dst->retex_d = spotanim_list_copy(src->retex_d, src->retex_count);

    return dst;
}
