#include "game/title_fire.h"

#include "engine/title_flames.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"
#include "title/title.h"
#include "toridraw_alloc.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <string.h>

enum
{
    STEP_MS = 20,
    FRAME_WIDTH = 765, /* the title's own: a wider picture goes on past it on both sides */
    OUTSET = 22        /* and then the fires stand so far out */
};

/* Where the strip of that side begins, in the picture. */
static int
get_strip_x(
    struct ToriRS_SpriteFrame const* behind,
    int side)
{
    int const width = behind->width < FRAME_WIDTH ? behind->width : FRAME_WIDTH;
    int const x = (behind->width - width) / 2;
    int const outset = x >= OUTSET ? OUTSET : 0;

    return side == TORIRS_FLAME_LEFT ? x - outset : x + width - TORIRS_FLAME_W + outset;
}

static uint32_t*
copy_strip(
    struct ToriRS_SpriteFrame const* behind,
    int side,
    int height)
{
    size_t const row = TORIRS_FLAME_W * sizeof(uint32_t);
    uint32_t* const strip = ToriMem_Alloc(ToriMem_Ui(), row * (size_t)height);
    int const x = get_strip_x(behind, side);

    assert(strip);
    for( int y = 0; y < height; y++ )
        memcpy(
            strip + (size_t)y * TORIRS_FLAME_W,
            behind->pixels_argb + (size_t)y * (size_t)behind->width + x,
            row);
    return strip;
}

void
GameCore_CreateTitleFire(
    struct GameCore* core,
    struct ToriRS_SpriteFrame const* behind,
    struct ToriRS_Sprite const* runes)
{
    int const height =
        behind->height < TORIRS_FLAME_COLUMN_H ? behind->height : TORIRS_FLAME_COLUMN_H;
    uint32_t* strips[TORIRS_FLAME_SIDES];

    assert(core);
    assert(!core->title_fire);
    if( behind->width < 2 * TORIRS_FLAME_W )
        return;
    for( int side = 0; side < TORIRS_FLAME_SIDES; side++ )
        strips[side] = copy_strip(behind, side, height);
    core->title_fire = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*core->title_fire));
    assert(core->title_fire);
    TitleFlames_Init(
        core->title_fire,
        (uint32_t const* const[]){ strips[0], strips[1] },
        TORIRS_FLAME_W,
        height,
        runes);
    for( int side = 0; side < TORIRS_FLAME_SIDES; side++ )
        ToriMem_Free(ToriMem_Ui(), strips[side]);
}

void
GameCore_FreeTitleFire(struct GameCore* core)
{
    if( !core->title_fire )
        return;
    for( int side = 0; side < TITLE_FIRE_COUNT; side++ )
    {
        SceneId const picture = Title_SetFireSprite(&core->title, side, 0);

        if( picture )
            Scene_UnlockAsset(core->scene, picture);
    }
    TitleFlames_Free(core->title_fire);
    ToriMem_Free(ToriMem_Ui(), core->title_fire);
    core->title_fire = NULL;
}

/* One picture more of that side, in place of the last. */
static void
update_fire_sprite(
    struct GameCore* core,
    int side)
{
    struct TitleFlames* const fire = core->title_fire;
    size_t const bytes = (size_t)fire->width * (size_t)fire->height * sizeof(uint32_t);
    uint32_t* const pixels = TORIDRAW_MALLOC(bytes); /* the sprite's */
    SceneId was;

    assert(pixels);
    memcpy(pixels, TitleFlames_Pixels(fire, (enum TitleFlameSide)side), bytes);
    was = Title_SetFireSprite(
        &core->title,
        side,
        Scene_AddLockedSprite(
            core->scene, ToriDraw_SpriteNewFromArgbOwned(pixels, fire->width, fire->height)));
    if( was )
        Scene_UnlockAsset(core->scene, was);
}

void
GameCore_StepTitleFire(struct GameCore* core)
{
    struct TitleFlames* const fire = core->title_fire;
    struct TitleFire const* place;

    if( !fire || !Title_IsShown(&core->title) )
        return;
    /* Where each stands the title's components say, once they were drawn. */
    for( int side = 0; side < TITLE_FIRE_COUNT; side++ )
        if( (place = Title_GetFire(&core->title, side)) )
        {
            TitleFlames_SetGeometry(
                fire,
                (enum TitleFlameSide)side,
                &(struct TitleFlameGeometry){ .bias = place->bias,
                                              .sway = place->sway,
                                              .run = place->run,
                                              .row = place->row });
            TitleFlames_SetBlur(fire, place->blur);
        }
    if( !TitleFlames_Advance(fire, STEP_MS) )
        return;
    for( int side = 0; side < TITLE_FIRE_COUNT; side++ )
        if( Title_GetFire(&core->title, side) )
            update_fire_sprite(core, side);
    core->picture_dirty = true;
}
