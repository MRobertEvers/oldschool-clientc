#include "coop/kinds/coop_sprite_decode.h"

#include "coop/kinds/coop_archive_bytes.h"
#include "engine/torirs_sprite_from_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct CoopParcel*
CoopSpriteDecode_In(
    struct RSCache const* profile,
    int sprite_id)
{
    struct CoopSpriteDecodeIn head = { 0 };
    struct CoopLayout layout = { 0 };
    struct CoopParcel* in;
    CoopOffset at;

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(sprite_id >= 0);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.profile = CoopProfile_Of(profile);
    head.sprite_id = sprite_id;
    in = CoopParcel_New(&layout);
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static size_t
pixel_bytes(struct ToriRS_SpriteFrame const* frame)
{
    return (size_t)frame->width * (size_t)frame->height * sizeof(*frame->pixels_argb);
}

/* The pixels are written where they go. NULL: no frame has any. */
static struct CoopParcel*
new_part(
    struct RSCache_Dat2SpritePack const* pack,
    int sprite_id)
{
    struct CoopLayout layout = { 0 };
    struct CoopSpriteDecodeOut head = { .sprite_id = sprite_id, .count = pack->count };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopSpriteFrame* const frames =
        ToriMem_Calloc(ToriMem_Assets(), (size_t)pack->count + 1u, sizeof(*frames));
    struct CoopParcel* part = NULL;
    int with_pixels = 0;

    assert(frames);
    head.frames = CoopLayout_Add(&layout, (size_t)head.count * sizeof(*frames));
    for( int i = 0; i < head.count; i++ )
    {
        if( !RSCache_Dat2SpriteHasPixels(&pack->sprites[i], pack->palette_length) )
            continue;
        ToriRS_SpriteFrameFromDat2(&frames[i].frame, &pack->sprites[i]);
        frames[i].pixels = CoopLayout_Add(&layout, pixel_bytes(&frames[i].frame));
        with_pixels++;
    }
    if( with_pixels > 0 )
    {
        part = CoopParcel_New(&layout);
        CoopParcel_Write(part, at, &head, sizeof(head));
        CoopParcel_Write(part, head.frames, frames, (size_t)head.count * sizeof(*frames));
    }
    for( int i = 0; part && i < head.count; i++ )
        if( frames[i].pixels )
            RSCache_Dat2SpriteWritePixels(
                &pack->sprites[i], pack->palette, COOP_PARCEL_AT(part, frames[i].pixels, int));
    ToriMem_Free(ToriMem_Assets(), frames);
    return part;
}

struct ToriRS_Sprite*
CoopSpriteDecode_Open(struct CoopParcel const* part)
{
    struct CoopSpriteDecodeOut const* out;
    struct CoopSpriteFrame const* from;
    struct ToriRS_Sprite* sprite;

    assert(part);
    out = COOP_PARCEL_READ_ROOT(part, struct CoopSpriteDecodeOut);
    from = COOP_PARCEL_READ_AT(part, out->frames, struct CoopSpriteFrame);
    sprite = ToriRS_SpriteNew(out->sprite_id, out->count);
    /* Each frame's pixels are their own: they are given away frame by frame. */
    for( int i = 0; i < out->count; i++ )
    {
        sprite->frames[i] = from[i].frame;
        if( from[i].pixels )
            sprite->frames[i].pixels_argb = ToriMem_Memdup(
                ToriMem_Assets(), COOP_PARCEL_READ_AT(part, from[i].pixels, char), pixel_bytes(&from[i].frame));
    }
    return sprite;
}

enum ToriRS_TaskStep
CoopSpriteDecode_Begin(struct CoopSealed* self)
{
    struct CoopSpriteDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSpriteDecodeIn);

    CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->sprite_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopSpriteDecode_Step(struct CoopSealed* self)
{
    struct CoopSpriteDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSpriteDecodeIn);
    struct RSCache_Dat2SpritePack* pack;
    struct RSCache profile;

    if( self->answers[0].status != COOP_OK )
        return CoopSealed_Fail(self);
    profile = CoopProfile_Bind(&in->profile);
    pack = RSCache_Dat2SpritePackNewDecodeProfile(&profile,
        (unsigned char const*)CoopArchiveBytes_Data(self->answers[0].parcel),
        COOP_PARCEL_READ_ROOT(self->answers[0].parcel, struct CoopArchiveBytes)->size,
        RSCACHE_SPRITELOAD_FLAG_NORMALIZE);
    if( !pack )
        return CoopSealed_Fail(self);
    self->emit = new_part(pack, in->sprite_id);
    RSCache_Dat2SpritePackFree(pack);
    return self->emit ? TORIRS_STEP_DONE : CoopSealed_Fail(self);
}
