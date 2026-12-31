#ifndef V4_GAME_CLIENT_SPRITES_H
#define V4_GAME_CLIENT_SPRITES_H

/* The sprites that the client itself draws with, and any other sprite or font of the cache that it
 * keeps. Included by game/ alone. */
#include "engine/static_sprites.h"
#include "scene/commands.h"

#include <stdbool.h>

struct GameCore;
struct ToriRS_Task;
struct UIBuilderSpriteReq;

struct ClientSprites
{
    int cache_ids[STATIC_SPRITE_COUNT]; /* the client's own, as the cache numbers them; -1: it has
                                          it not */
    /* Locked once, for good: there are few. */
    struct KeptAsset
    {
        enum SceneKind kind;
        int cache_id;
        SceneId id;
    }* locked_assets;
    int locked_asset_count;
    int locked_asset_capacity;
    bool has_font_icons;
    uint32_t* icons_with_alpha; /* of a cache of 2004: its pictures with an alpha. NULL: none */
};

/* In startup: which they are. */
struct ToriRS_Task*
CreateTask_ClientSprites(struct GameCore* core);
/* One that RevConfig names by the file that it is in: a cache of 2004 has no numbers for them. It
 * is the provider's under its section's name. NULL: it is here. */
struct ToriRS_Task*
CreateTask_NamedSprite(
    struct GameCore* core,
    struct UIBuilderSpriteReq const* wanted);
/* 0: the cache has it not. */
SceneId
GameCore_GetClientSprite(
    struct GameCore* core,
    enum StaticSpriteSlot slot);
/* Any sprite of the cache: loaded at the first call, and kept. -1: none, returns 0. */
SceneId
GameCore_LoadSprite(
    struct GameCore* core,
    int graphic);
/* A sprite of the client's own skin, compiled in and not out of the cache (enum
 * ToriRSChromeSkinSlot): RevConfig's "chrome:button_left", and what the settings' pickers are drawn
 * with. Locked at the first ask, and kept. */
SceneId
GameCore_LoadChromeSprite(
    struct GameCore* core,
    int slot);
/* A font, the same. >= 0. */
SceneId
GameCore_LoadFont(
    struct GameCore* core,
    int font);
/* `<img=N>` in any text is a picture: once they are loaded, the fonts are told. */
void
GameCore_InstallFontIcons(struct GameCore* core);
void
GameCore_FreeClientSprites(struct GameCore* core); /* Scene lets go of all its assets itself */

#endif
