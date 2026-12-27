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
    head.profile = TaskWorker_WireProfile_Of(profile);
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

static struct CoopParcel*
new_part(
    struct ToriRS_Sprite const* sprite,
    int sprite_id)
{
    struct CoopLayout layout = { 0 };
    struct CoopSpriteDecodeOut head = { .sprite_id = sprite_id, .count = sprite->frame_count };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopLayout pixels;
    struct CoopParcel* part;

    head.frames = CoopLayout_Add(&layout, (size_t)head.count * sizeof(struct CoopSpriteFrame));
    pixels = layout;
    for( int i = 0; i < head.count; i++ )
        if( sprite->frames[i].pixels_argb )
            (void)CoopLayout_Add(&layout, pixel_bytes(&sprite->frames[i]));
    part = CoopParcel_New(&layout);
    CoopParcel_Write(part, at, &head, sizeof(head));
    for( int i = 0; i < head.count; i++ )
    {
        struct CoopSpriteFrame* const out = COOP_PARCEL_AT(part, head.frames, struct CoopSpriteFrame) + i;

        memset(out, 0, sizeof(*out));
        memcpy(&out->frame, &sprite->frames[i], sizeof(out->frame));
        out->frame.pixels_argb = NULL;
        if( !sprite->frames[i].pixels_argb )
            continue;
        out->pixels = CoopLayout_Add(&pixels, pixel_bytes(&out->frame));
        CoopParcel_Write(part, out->pixels, sprite->frames[i].pixels_argb, pixel_bytes(&out->frame));
    }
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

enum CoopStep
CoopSpriteDecode_Step(struct CoopSealed* self)
{
    struct CoopSpriteDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSpriteDecodeIn);
    struct CoopSpriteDecodeState* const state = self->state;
    struct RSCache_Dat2SpritePack* pack;
    struct ToriRS_Sprite* sprite;
    struct RSCache profile;

    if( !state->asked )
    {
        state->asked = 1;
        CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->sprite_id));
        return COOP_STEP_WAIT;
    }
    if( self->answers[0].status != COOP_OK )
        return COOP_STEP_FAIL;
    profile = TaskWorker_WireProfile_Bind(&in->profile);
    pack = RSCache_Dat2SpritePackNewDecodeProfile(&profile,
        (unsigned char const*)CoopArchiveBytes_Data(self->answers[0].parcel),
        COOP_PARCEL_READ_ROOT(self->answers[0].parcel, struct CoopArchiveBytes)->size,
        RSCACHE_SPRITELOAD_FLAG_NORMALIZE);
    if( !pack )
        return COOP_STEP_FAIL;
    sprite = ToriRS_SpriteFromDat2Pack(pack, in->sprite_id);
    RSCache_Dat2SpritePackFree(pack);
    if( !sprite )
        return COOP_STEP_FAIL;
    self->emit = new_part(sprite, in->sprite_id);
    ToriRS_SpriteFree(sprite);
    return COOP_STEP_DONE;
}
