#include "task/kinds/task_sprite_decode.h"

#include "task/kinds/task_archive_bytes.h"
#include "engine/torirs_sprite_from_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct TaskParcel*
TaskSpriteDecode_In(
    struct RSCache const* profile,
    int sprite_id)
{
    struct TaskSpriteDecodeIn head = { 0 };
    struct TaskLayout layout = { 0 };
    struct TaskParcel* in;
    TaskOffset at;

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(sprite_id >= 0);
    at = TaskLayout_Add(&layout, sizeof(head));
    head.profile = TaskCacheProfile_Of(profile);
    head.sprite_id = sprite_id;
    in = TaskParcel_New(&layout);
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static size_t
pixel_bytes(struct ToriRS_SpriteFrame const* frame)
{
    return (size_t)frame->width * (size_t)frame->height * sizeof(*frame->pixels_argb);
}

/* The pixels are written where they go. NULL: no frame has any. */
static struct TaskParcel*
new_part(
    struct RSCache_Dat2SpritePack const* pack,
    int sprite_id)
{
    struct TaskLayout layout = { 0 };
    struct TaskSpriteDecodeOut head = { .sprite_id = sprite_id, .count = pack->count };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskSpriteFrame* const frames =
        ToriMem_Calloc(ToriMem_Assets(), (size_t)pack->count + 1u, sizeof(*frames));
    struct TaskParcel* part = NULL;
    int with_pixels = 0;

    assert(frames);
    head.frames = TaskLayout_Add(&layout, (size_t)head.count * sizeof(*frames));
    for( int i = 0; i < head.count; i++ )
    {
        if( !RSCache_Dat2SpriteHasPixels(&pack->sprites[i], pack->palette_length) )
            continue;
        ToriRS_SpriteFrameFromDat2(&frames[i].frame, &pack->sprites[i]);
        frames[i].pixels = TaskLayout_Add(&layout, pixel_bytes(&frames[i].frame));
        with_pixels++;
    }
    if( with_pixels > 0 )
    {
        part = TaskParcel_New(&layout);
        TaskParcel_Write(part, at, &head, sizeof(head));
        TaskParcel_Write(part, head.frames, frames, (size_t)head.count * sizeof(*frames));
    }
    for( int i = 0; part && i < head.count; i++ )
        if( frames[i].pixels )
            RSCache_Dat2SpriteWritePixels(
                &pack->sprites[i], pack->palette, TASK_PARCEL_AT(part, frames[i].pixels, int));
    ToriMem_Free(ToriMem_Assets(), frames);
    return part;
}

struct ToriRS_Sprite*
TaskSpriteDecode_Open(struct TaskParcel const* part)
{
    struct TaskSpriteDecodeOut const* out;
    struct TaskSpriteFrame const* from;
    struct ToriRS_Sprite* sprite;

    assert(part);
    out = TASK_PARCEL_READ_ROOT(part, struct TaskSpriteDecodeOut);
    from = TASK_PARCEL_READ_AT(part, out->frames, struct TaskSpriteFrame);
    sprite = ToriRS_SpriteNew(out->sprite_id, out->count);
    /* Each frame's pixels are their own: they are given away frame by frame. */
    for( int i = 0; i < out->count; i++ )
    {
        sprite->frames[i] = from[i].frame;
        if( from[i].pixels )
            sprite->frames[i].pixels_argb = ToriMem_Memdup(
                ToriMem_Assets(), TASK_PARCEL_READ_AT(part, from[i].pixels, char), pixel_bytes(&from[i].frame));
    }
    return sprite;
}

enum ToriRS_TaskStep
TaskSpriteDecode_Begin(struct TaskSealed* self)
{
    struct TaskSpriteDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskSpriteDecodeIn);

    TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->sprite_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskSpriteDecode_Step(struct TaskSealed* self)
{
    struct TaskSpriteDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskSpriteDecodeIn);
    struct RSCache_Dat2SpritePack* pack;
    struct RSCache profile;

    if( self->answers[0].status != TASK_OK )
        return TaskSealed_Fail(self);
    profile = TaskCacheProfile_Bind(&in->profile);
    pack = RSCache_Dat2SpritePackNewDecodeProfile(&profile,
        (unsigned char const*)TaskArchiveBytes_Data(self->answers[0].parcel),
        TASK_PARCEL_READ_ROOT(self->answers[0].parcel, struct TaskArchiveBytes)->size,
        RSCACHE_SPRITELOAD_FLAG_NORMALIZE);
    if( !pack )
        return TaskSealed_Fail(self);
    self->emit = new_part(pack, in->sprite_id);
    RSCache_Dat2SpritePackFree(pack);
    return self->emit ? TORIRS_STEP_DONE : TaskSealed_Fail(self);
}
