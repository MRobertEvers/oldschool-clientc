#include "cp_sprite.h"

#include "datatypes/dat2_sprites.h"

#include <assert.h>
#include <stdint.h>

struct RSCache_Dat2SpritePack*
cp_sprite_pack_decode(
    const struct RSCache* profile,
    const unsigned char* payload,
    int size)
{
    assert(profile);
    assert(payload);
    return RSCache_Dat2SpritePackNewDecodeProfile(
        profile, payload, size, RSCACHE_SPRITELOAD_FLAG_NONE);
}

void
cp_sprite_bmp_pixels(
    const struct RSCache_Dat2SpritePack* pack,
    int sprite_index,
    int* out)
{
    assert(pack);
    assert(sprite_index >= 0);
    assert(sprite_index < pack->count);
    assert(out);

    const struct RSCache_Dat2Sprite* sprite = &pack->sprites[sprite_index];
    int pixels_count = sprite->crop_width * sprite->crop_height;
    if( pixels_count <= 0 )
        return;
    /* The decoder fills both planes for every sprite with pixels; the alpha
     * plane is the form's reading of what was stored. */
    assert(sprite->palette_pixels);
    assert(sprite->pixel_alphas);
    for( int p = 0; p < pixels_count; p++ )
    {
        int index = sprite->palette_pixels[p];
        int rgb = index < pack->palette_length ? pack->palette[index] : 0;
        out[p] = (int)((uint32_t)sprite->pixel_alphas[p] << 24 | ((uint32_t)rgb & 0xFFFFFFu));
    }
}
