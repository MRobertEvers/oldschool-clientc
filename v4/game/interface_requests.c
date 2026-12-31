/* What the interface asks for (interface/interface.h, enum InterfaceRequestKind), and the answers;
 * and what is handed to it unasked: what a packet or a script puts on a component, and what Scene
 * has filled. */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "game/cache_reader.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "interface/interface.h"
#include "scene/scene.h"
#include "toridraw_scene.h"

#include <assert.h>

/* ---- what it asks for ---- */

struct ToriRS_ComponentPack const*
GameCore_FindComponentPack(
    struct GameCore* core,
    int group)
{
    struct ToriRS_ComponentPack* read;

    assert(core);
    assert(group >= 0);
    if( !Configs_LacksComponents(core->configs, group) )
        return Configs_FindComponentPack(core->configs, group);
    read = CacheReader_ReadInterface(core->cache_reader, group);
    if( read )
        Configs_SetComponents(core->configs, group, read);
    return read;
}

static bool
is_asset_ready(
    struct GameCore const* core,
    enum InterfaceAssetKind what,
    SceneId id)
{
    return Scene_GetAsset(core->scene, id) ||
           (what == INTERFACE_SPRITE && Scene_IsMissing(core->scene, id));
}

static void
install_v3_model(
    struct GameCore* core,
    int name,
    SceneId id)
{
    struct ToriDraw_Scene* const v3 = Scene_GetToriDrawScene(core->scene);

    (void)ToriDraw_SceneModelRemove(v3, name);
    ToriDraw_SceneModelAdd(v3, name, Scene_GetAsset(core->scene, id)->model);
    core->picture_dirty = true;
}

static void
handle_interface_request(
    struct GameCore* core,
    struct InterfaceRequest const* asked)
{
    static enum SceneKind const k_kinds[] = {
        [INTERFACE_SPRITE] = SCENE_SPRITE,
        [INTERFACE_FONT] = SCENE_FONT,
        [INTERFACE_MODEL] = SCENE_MODEL,
        [INTERFACE_ANIMATION] = SCENE_ANIMATION,
    };
    SceneId id;

    switch( asked->kind )
    {
    case INTERFACE_HIDE_MODEL:
        (void)ToriDraw_SceneModelRemove(Scene_GetToriDrawScene(core->scene), asked->name);
        break;
    case INTERFACE_UNLOCK_ASSET:
        Scene_UnlockAsset(core->scene, asked->asset);
        break;
    case INTERFACE_SHOW_MODEL:
        install_v3_model(core, asked->name, asked->asset);
        break;
    case INTERFACE_LOAD_COMPONENTS:
        Interface_SetComponents(
            core->interface, asked, GameCore_FindComponentPack(core, asked->group));
        break;
    case INTERFACE_LOCK_ASSET:
        id = Scene_LockAsset(core->scene, k_kinds[asked->asset_kind], asked->name);
        if( !Interface_SetAsset(
                core->interface, asked, id, is_asset_ready(core, asked->asset_kind, id)) )
            Scene_UnlockAsset(core->scene, id);
        break;
    }
}

void
GameCore_HandleInterfaceRequests(struct GameCore* core)
{
    struct InterfaceRequest asked;

    assert(core);
    while( Interface_TakeRequest(core->interface, &asked) )
        handle_interface_request(core, &asked);
}

/* ---- what is handed to it ---- */

SceneId
GameCore_HandOverSprite(
    struct GameCore* core,
    SceneId id)
{
    if( !Interface_AddSpriteLock(core->interface, id, is_asset_ready(core, INTERFACE_SPRITE, id)) )
        Scene_UnlockAsset(core->scene, id);
    return id;
}

static int
hand_over_named_asset(
    struct GameCore* core,
    enum InterfaceAssetKind what,
    int name,
    SceneId id)
{
    if( !Interface_SetNamedAsset(core->interface, what, name, id, is_asset_ready(core, what, id)) )
        Scene_UnlockAsset(core->scene, id);
    return name;
}

int
GameCore_LockComponentSprite(
    struct GameCore* core,
    int graphic)
{
    assert(core);
    return graphic < 0
               ? -1
               : GameCore_HandOverSprite(core, Scene_LockAsset(core->scene, SCENE_SPRITE, graphic));
}

int
GameCore_LockComponentFont(
    struct GameCore* core,
    int font)
{
    assert(core);
    return font < 0
               ? -1
               : hand_over_named_asset(
                     core, INTERFACE_FONT, font, Scene_LockAsset(core->scene, SCENE_FONT, font));
}

int
GameCore_LockComponentModel(
    struct GameCore* core,
    int id)
{
    assert(core);
    return id < 0 ? -1
                  : hand_over_named_asset(
                        core, INTERFACE_MODEL, id, Scene_LockAsset(core->scene, SCENE_MODEL, id));
}

int
GameCore_LockComponentRecipe(
    struct GameCore* core,
    int name,
    struct SceneRecipe const* recipe)
{
    assert(core);
    return hand_over_named_asset(
        core, INTERFACE_MODEL, name, Scene_LockRecipe(core->scene, recipe));
}

void
GameCore_LockComponentAnimation(
    struct GameCore* core,
    int sequence)
{
    assert(core);
    if( sequence >= 0 )
        (void)hand_over_named_asset(
            core,
            INTERFACE_ANIMATION,
            sequence,
            Scene_LockAsset(core->scene, SCENE_ANIMATION, sequence));
}

void
GameCore_SetSpriteBorrowed(
    struct GameCore* core,
    SceneId id,
    bool lent)
{
    assert(core);
    if( lent )
        Interface_BorrowSprite(core->interface, id, is_asset_ready(core, INTERFACE_SPRITE, id));
    else
        Interface_ReturnSprite(core->interface, id);
}

void
GameCore_UpdateReadyInterfaceAssets(struct GameCore* core)
{
    SceneId id;

    assert(core);
    while( core->scene && (id = Scene_TakeReadyModelOrSprite(core->scene)) )
        if( core->interface )
            Interface_SetAssetLoaded(core->interface, id, true);
}

void
GameCore_RecheckInterfaceAssets(struct GameCore* core)
{
    assert(core);
    for( SceneId id = 0; core->interface && (id = Interface_NextAsset(core->interface, id)); )
        if( !Scene_GetAsset(core->scene, id) && !Scene_IsMissing(core->scene, id) )
            Interface_SetAssetLoaded(core->interface, id, false);
}
