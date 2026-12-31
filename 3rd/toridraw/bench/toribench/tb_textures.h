#ifndef TORIBENCH_TEXTURES_H
#define TORIBENCH_TEXTURES_H

#include "tb_mesh.h"

#define TB_TEXTURE_SIZE 128
#define TB_TEXTURE_TEXELS (TB_TEXTURE_SIZE * TB_TEXTURE_SIZE)

/** Each picture as the three texel gates read it. */
struct TbTextures
{
    /** What the scene draws: opaque pictures, or holes at RGB 0. */
    int base[TB_TEXTURE_COUNT][TB_TEXTURE_TEXELS];
    int opaque[TB_TEXTURE_COUNT][TB_TEXTURE_TEXELS];
    int keyed[TB_TEXTURE_COUNT][TB_TEXTURE_TEXELS];
    int alpha[TB_TEXTURE_COUNT][TB_TEXTURE_TEXELS];
};

/** Paint all of them. Integer and table arithmetic only: the same everywhere. */
struct TbTextures*
tb_textures_new(void);

void
tb_textures_free(struct TbTextures* textures);

bool
tb_texture_has_holes(int texture);

#endif
