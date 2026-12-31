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
        return Configs_Components(core->configs, group);
    read = CacheReader_ReadInterface(core->cache_reader, group);
    if( read )
        Configs_SetComponents(core->configs, group, read);
    return read;
}

static bool
is_filled(
    struct GameCore const* core,
    enum InterfaceAssetKind what,
    SceneId id)
{
    return Scene_Get(core->scene, id) ||
           (what == INTERFACE_SPRITE && Scene_IsMissing(core->scene, id));
}

static void
show_model(
    struct GameCore* core,
    int name,
    SceneId id)
{
    struct ToriDraw_Scene* const v3 = Scene_ToriDraw(core->scene);

    (void)ToriDraw_SceneModelRemove(v3, name);
    ToriDraw_SceneModelAdd(v3, name, Scene_Get(core->scene, id)->model);
    core->seen_changed = true;
}

static void
answer(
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
        (void)ToriDraw_SceneModelRemove(Scene_ToriDraw(core->scene), asked->name);
        break;
    case INTERFACE_UNLOCK:
        Scene_Unlock(core->scene, asked->asset);
        break;
    case INTERFACE_SHOW_MODEL:
        show_model(core, asked->name, asked->asset);
        break;
    case INTERFACE_FIND_COMPONENTS:
        Interface_SetComponents(
            core->interface, asked, GameCore_FindComponentPack(core, asked->group));
        break;
    case INTERFACE_LOCK:
        id = Scene_Lock(core->scene, k_kinds[asked->what], asked->name);
        if( !Interface_SetAsset(core->interface, asked, id, is_filled(core, asked->what, id)) )
            Scene_Unlock(core->scene, id);
        break;
    }
}

void
GameCore_AnswerInterface(struct GameCore* core)
{
    struct InterfaceRequest asked;

    assert(core);
    while( Interface_NextRequest(core->interface, &asked) )
        answer(core, &asked);
}

/* ---- what is handed to it ---- */

SceneId
GameCore_GiveComponentSprite(
    struct GameCore* core,
    SceneId id)
{
    if( !Interface_TakeSprite(core->interface, id, is_filled(core, INTERFACE_SPRITE, id)) )
        Scene_Unlock(core->scene, id);
    return id;
}

static int
give_named(
    struct GameCore* core,
    enum InterfaceAssetKind what,
    int name,
    SceneId id)
{
    if( !Interface_TakeNamed(core->interface, what, name, id, is_filled(core, what, id)) )
        Scene_Unlock(core->scene, id);
    return name;
}

int
GameCore_SpriteForComponent(
    struct GameCore* core,
    int graphic)
{
    assert(core);
    return graphic < 0
               ? -1
               : GameCore_GiveComponentSprite(core, Scene_Lock(core->scene, SCENE_SPRITE, graphic));
}

int
GameCore_FontForComponent(
    struct GameCore* core,
    int font)
{
    assert(core);
    return font < 0
               ? -1
               : give_named(core, INTERFACE_FONT, font, Scene_Lock(core->scene, SCENE_FONT, font));
}

int
GameCore_ModelForComponent(
    struct GameCore* core,
    int id)
{
    assert(core);
    return id < 0 ? -1
                  : give_named(core, INTERFACE_MODEL, id, Scene_Lock(core->scene, SCENE_MODEL, id));
}

int
GameCore_BodyForComponent(
    struct GameCore* core,
    int name,
    struct SceneRecipe const* recipe)
{
    assert(core);
    return give_named(core, INTERFACE_MODEL, name, Scene_LockBody(core->scene, recipe));
}

void
GameCore_LockComponentAnimation(
    struct GameCore* core,
    int sequence)
{
    assert(core);
    if( sequence >= 0 )
        (void)give_named(
            core,
            INTERFACE_ANIMATION,
            sequence,
            Scene_Lock(core->scene, SCENE_ANIMATION, sequence));
}

void
GameCore_LendPicture(
    struct GameCore* core,
    SceneId id,
    bool lent)
{
    assert(core);
    if( lent )
        Interface_LendSprite(core->interface, id, is_filled(core, INTERFACE_SPRITE, id));
    else
        Interface_TakeBackSprite(core->interface, id);
}

void
GameCore_ShowFilledOnInterface(struct GameCore* core)
{
    SceneId id;

    assert(core);
    while( core->scene && (id = Scene_NextFilledModelOrSprite(core->scene)) )
        if( core->interface )
            Interface_SetFilled(core->interface, id, true);
}

void
GameCore_RecheckInterfaceAssets(struct GameCore* core)
{
    assert(core);
    for( SceneId id = 0; core->interface && (id = Interface_NextAsset(core->interface, id)); )
        if( !Scene_Get(core->scene, id) && !Scene_IsMissing(core->scene, id) )
            Interface_SetFilled(core->interface, id, false);
}
