#include "task/kinds/task_texture_decode.h"

#include "task/kinds/task_archive_bytes.h"
#include "datatypes/dat2_texture.h"
#include "engine/texture_palette_bake.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct TaskParcel*
TaskTextureDecode_In(
    struct RSCache const* profile,
    struct RSCache_Dat2Texture const* def,
    int size)
{
    struct TaskTextureDecodeIn head = { 0 };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const in = TaskParcel_New(&layout);

    assert(profile);
    assert(def);
    assert(def->sprite_ids_count > 0);
    assert(def->sprite_ids_count <= TASK_TEXTURE_LAYERS_MAX);
    assert(size == 64 || size == 128);
    head.profile = TaskCacheProfile_Of(profile);
    head.size = size;
    head.average_hsl = def->average_hsl;
    head.layer_count = def->sprite_ids_count;
    for( int i = 0; i < head.layer_count; i++ )
    {
        head.layers[i].sprite_id = def->sprite_ids[i];
        head.layers[i].blend_type = i > 0 && def->sprite_types ? def->sprite_types[i - 1] : 0;
    }
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* The colours of `pack` as they are drawn: gamma applied, and black clear. */
static int32_t*
new_palette(struct RSCache_Dat2SpritePack const* pack)
{
    int32_t* const palette = ToriMem_Alloc(ToriMem_Assets(), (size_t)pack->palette_length * sizeof(*palette));

    assert(palette);
    for( int i = 0; i < pack->palette_length; i++ )
    {
        uint32_t const alpha = (pack->palette[i] & 0xf8f8ff) == 0 ? 0u : 0xffu;

        palette[i] = (int32_t)(alpha << 24 | (uint32_t)ToriRS_TextureGammaBlend(pack->palette[i], 0.8));
    }
    return palette;
}

/* `sprite` over the whole of `texels`: as it is, or doubled or halved. One of
 * any other size draws nothing. */
static void
draw_layer(
    int32_t* texels,
    int size,
    struct RSCache_Dat2Sprite const* sprite,
    int32_t const* palette)
{
    uint8_t const* const pixels = sprite->palette_pixels;

    if( size == sprite->width )
        for( int i = 0; i < sprite->width * sprite->height; i++ )
            texels[i] = palette[pixels[i]];
    else if( sprite->width == 64 && size == 128 )
        for( int x = 0; x < size; x++ )
            for( int y = 0; y < size; y++ )
                *texels++ = palette[pixels[((x >> 1) << 6) + (y >> 1)]];
    else if( sprite->width == 128 && size == 64 )
        for( int x = 0; x < size; x++ )
            for( int y = 0; y < size; y++ )
                *texels++ = palette[pixels[(y << 1) + ((x << 1) << 7)]];
}

/* A layer's sprite into `texels`. 0: it does not decode. */
static int
add_layer(
    struct TaskSealed const* self,
    struct RSCache const* profile,
    int layer,
    int32_t* texels,
    int* opaque)
{
    struct TaskTextureDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskTextureDecodeIn);
    struct TaskAnswer const* const answer = &self->answers[layer];
    struct RSCache_Dat2SpritePack* pack;
    struct RSCache_Dat2Sprite const* sprite;
    int32_t* palette;

    if( answer->status != TASK_OK )
        return 0;
    pack = RSCache_Dat2SpritePackNewDecodeProfile(profile, (unsigned char const*)TaskArchiveBytes_Data(answer->parcel),
        TASK_PARCEL_READ_ROOT(answer->parcel, struct TaskArchiveBytes)->size, RSCACHE_SPRITELOAD_FLAG_NORMALIZE);
    if( !pack || pack->count <= 0 )
    {
        if( pack )
            RSCache_Dat2SpritePackFree(pack);
        return 0;
    }
    sprite = &pack->sprites[0];
    palette = new_palette(pack);
    for( int i = 0; i < sprite->width * sprite->height; i++ )
    {
        assert(sprite->palette_pixels[i] < pack->palette_length);
        if( (palette[sprite->palette_pixels[i]] & 0xf8f8ff) == 0 )
            *opaque = 0;
    }
    if( in->layers[layer].blend_type == 0 )
        draw_layer(texels, in->size, sprite, palette);
    ToriMem_Free(ToriMem_Assets(), palette);
    RSCache_Dat2SpritePackFree(pack);
    return 1;
}

enum ToriRS_TaskStep
TaskTextureDecode_Begin(struct TaskSealed* self)
{
    struct TaskTextureDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskTextureDecodeIn);

    for( int i = 0; i < in->layer_count; i++ )
        TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->layers[i].sprite_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskTextureDecode_Step(struct TaskSealed* self)
{
    struct TaskTextureDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskTextureDecodeIn);
    size_t const bytes = (size_t)in->size * (size_t)in->size * sizeof(int32_t);
    struct TaskTextureDecodeOut head = { .size = in->size, .opaque = 1, .average_hsl = in->average_hsl };
    struct TaskLayout layout = { 0 };
    struct TaskParcel* part;
    struct RSCache profile;
    int32_t* texels;
    TaskOffset at;

    profile = TaskCacheProfile_Bind(&in->profile);
    at = TaskLayout_Add(&layout, sizeof(head));
    head.texels = TaskLayout_Add(&layout, bytes);
    part = TaskParcel_New(&layout);
    texels = TASK_PARCEL_AT(part, head.texels, int32_t);
    memset(texels, 0, bytes);
    for( int i = 0; i < in->layer_count; i++ )
    {
        if( add_layer(self, &profile, i, texels, &head.opaque) )
            continue;
        TaskParcel_Free(part);
        return TaskSealed_Fail(self);
    }
    if( head.average_hsl == 0 )
        head.average_hsl = ToriRS_TextureAverageHsl(texels, in->size, in->size);
    TaskParcel_Write(part, at, &head, sizeof(head));
    self->emit = part;
    return TORIRS_STEP_DONE;
}

struct ToriRS_Texture*
TaskTextureDecode_Open(
    struct TaskParcel const* part,
    struct RSCache_Dat2Texture const* def)
{
    struct TaskTextureDecodeOut const* out;
    struct ToriRS_Texture* texture;

    assert(part);
    assert(def);
    out = TASK_PARCEL_READ_ROOT(part, struct TaskTextureDecodeOut);
    texture = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*texture));
    assert(texture);
    texture->texels = ToriMem_Memdup(ToriMem_Assets(), TASK_PARCEL_READ_AT(part, out->texels, int32_t),
        (size_t)out->size * (size_t)out->size * sizeof(int32_t));
    texture->width = out->size;
    texture->height = out->size;
    texture->opaque = out->opaque != 0;
    texture->average_hsl = out->average_hsl;
    texture->animation_direction = def->animation_direction;
    texture->animation_speed = def->animation_speed;
    return texture;
}
