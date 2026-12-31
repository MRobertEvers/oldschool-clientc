/* The interface's part of the CommandList, and the ids in it: which are locked, and which nobody
 * shows now. */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/interface_part.h"
#include "game/rs_cs2_host.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_scene.h"
#include "torirs_viewport_letterbox.h"
#include "ui/uitree_host.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum HeldAs
{
    HELD_NOT,
    HELD,
    HELD_SEEN, /* by the look that is under way */
    HELD_LENT  /* by a plugin, until it lets go */
};

enum
{
    /* So many new ids, and a look over the tree is worth it even if nothing was closed: a bank is
     * scrolled. */
    LOOK_AFTER = 1024
};

/* ---- ids ---- */

static void
make_room(
    struct InterfaceShows* shows,
    SceneId id)
{
    assert(id > 0);
    if( id >= shows->held_cap )
    {
        int const cap = id * 2 > 4096 ? id * 2 : 4096;

        shows->held = ToriMem_Realloc(ToriMem_Ui(), shows->held, (size_t)cap);
        assert(shows->held);
        memset(shows->held + shows->held_cap, HELD_NOT, (size_t)(cap - shows->held_cap));
        shows->held_cap = cap;
    }
}

SceneId
GameCore_LockNodePicture(
    struct GameCore* core,
    SceneId id)
{
    struct InterfaceShows* const shows = &core->shows;

    make_room(shows, id);
    if( shows->held[id] )
        Scene_Unlock(core->scene, id);
    else
    {
        shows->held_count++;
        shows->held[id] = HELD;
    }
    return id;
}

void
GameCore_LendPluginPicture(
    struct GameCore* core,
    SceneId id,
    bool lent)
{
    struct InterfaceShows* const shows = &core->shows;

    make_room(shows, id);
    if( lent && !shows->held[id] )
        shows->held_count++;
    if( lent )
        shows->held[id] = HELD_LENT;
    else if( shows->held[id] == HELD_LENT )
    {
        shows->held_count--;
        shows->held[id] = HELD_NOT;
    }
}

static struct ShownByName*
by_name(
    struct InterfaceShows* shows,
    enum SceneKind kind,
    int name)
{
    for( int i = 0; i < shows->named_count; i++ )
        if( shows->named[i].name == name && shows->named[i].kind == kind )
            return &shows->named[i];
    return NULL;
}

int
GameCore_NameNodePicture(
    struct GameCore* core,
    enum SceneKind kind,
    int name,
    SceneId id)
{
    struct InterfaceShows* const shows = &core->shows;
    struct ShownByName* named = by_name(shows, kind, name);

    (void)GameCore_LockNodePicture(core, id);
    if( !named )
    {
        if( shows->named_count == shows->named_cap )
        {
            shows->named_cap = shows->named_cap ? shows->named_cap * 2 : 64;
            shows->named = ToriMem_Realloc(
                ToriMem_Ui(), shows->named, (size_t)shows->named_cap * sizeof(*shows->named));
            assert(shows->named);
        }
        named = &shows->named[shows->named_count++];
        *named = (struct ShownByName){ .kind = kind, .name = name };
    }
    named->id = id;
    return name;
}

static void
seen(
    struct InterfaceShows* shows,
    int id)
{
    if( id > 0 && id < shows->held_cap && shows->held[id] == HELD )
        shows->held[id] = HELD_SEEN;
}

static void
seen_by_name(
    struct InterfaceShows* shows,
    enum SceneKind kind,
    int name)
{
    struct ShownByName const* const named = name < 0 ? NULL : by_name(shows, kind, name);

    if( !named )
        return;
    seen(shows, named->id);
    seen(shows, named->there);
}

/* Those that are filled since the last picture. */
static void
show_models(struct GameCore* core)
{
    struct ToriDraw_Scene* const v3 = Scene_ToriDraw(core->scene);

    for( int i = 0; i < core->shows.named_count; i++ )
    {
        struct ShownByName* const named = &core->shows.named[i];
        union SceneData const* filled;

        if( named->kind != SCENE_MODEL || named->there == named->id ||
            !(filled = Scene_Get(core->scene, named->id)) )
            continue;
        (void)ToriDraw_SceneModelRemove(v3, named->name);
        ToriDraw_SceneModelAdd(v3, named->name, filled->model);
        named->there = named->id;
        core->seen_changed = true;
    }
}

void
GameCore_HideComponentModels(struct GameCore* core)
{
    assert(core);
    for( int i = 0; i < core->shows.named_count; i++ )
        if( core->shows.named[i].there )
            (void)ToriDraw_SceneModelRemove(Scene_ToriDraw(core->scene), core->shows.named[i].name);
    core->shows.named_count = 0;
}

/* All of a node that can be an id: what v3's bake (ui/uitree_build.c) and the scripts' ops
 * write. */
static void
look_at(
    struct InterfaceShows* shows,
    struct UITree const* tree,
    int32_t node)
{
    seen(shows, UITree_CompItemSceneId(tree, node));
    switch( UITree_CompType(tree, node) )
    {
    case UIELEM_RS_GRAPHIC:
        seen(shows, UITree_CompRsGraphic(tree, node)->scene_id);
        seen(shows, UITree_CompRsGraphic(tree, node)->scene_id_active);
        break;
    case UIELEM_RS_MODEL:
        seen_by_name(shows, SCENE_MODEL, UITree_CompRsModel(tree, node)->gamecache_model_id);
        seen_by_name(shows, SCENE_MODEL, UITree_CompRsModel(tree, node)->active_model_id);
        seen_by_name(shows, SCENE_ANIMATION, UITree_CompRsModel(tree, node)->anim_seq_id);
        seen_by_name(shows, SCENE_ANIMATION, UITree_CompRsModel(tree, node)->active_anim_seq_id);
        break;
    case UIELEM_RS_INV:
        for( int i = 0; i < UI_INV_SLOT_OFFSET_MAX; i++ )
            seen(shows, UITree_InvSlots(tree, node)->bg_scene_id[i]);
        break;
    case UIELEM_BUILTIN_MINIMAP:
        seen(shows, UITree_CompMinimap(tree, node)->mask_scene_id);
        break;
    case UIELEM_BUILTIN_COMPASS:
        seen(shows, UITree_CompSprite(tree, node)->mask_scene_id);
        break;
    default:
        break;
    }
}

/* Those that no node has are unlocked. The fonts stay: there are few. `last`: the list that may be
 * drawn again, or NULL: it has icons that the tree asked for as it was made
 * (GameCore_LockItemIcon). */
static void
unlock_hidden_pictures(
    struct GameCore* core,
    struct UITreeEmitBuffer const* last)
{
    struct InterfaceShows* const shows = &core->shows;
    struct UITree const* const tree = Interface_Tree(core->interface);
    int named = 0;

    if( !shows->closed && shows->held_count < shows->looked_at + LOOK_AFTER )
        return;
    UITREE_SCAN_METER(tree);
    for( int32_t node = UITree_LiveFirst(tree); node >= 0; node = UITree_LiveNext(tree, node) )
        look_at(shows, tree, node);
    for( int i = 0; last && i < last->count; i++ )
        seen(shows, last->cmds[i].scene_id);
    for( int i = 0; last && i < shows->late_count; i++ )
        seen(shows, shows->late[i].id);
    for( int i = 0; i < shows->named_count; i++ )
    {
        if( shows->named[i].kind == SCENE_FONT )
            seen(shows, shows->named[i].id);
        if( shows->held[shows->named[i].id] == HELD_SEEN )
            shows->named[named++] = shows->named[i];
        else if( shows->named[i].there )
            (void)ToriDraw_SceneModelRemove(Scene_ToriDraw(core->scene), shows->named[i].name);
    }
    shows->named_count = named;
    for( int id = 1; id < shows->held_cap; id++ )
        if( shows->held[id] == HELD_SEEN )
            shows->held[id] = HELD;
        else if( shows->held[id] == HELD )
        {
            shows->held[id] = HELD_NOT;
            shows->held_count--;
            Scene_Unlock(core->scene, id);
        }
    shows->looked_at = shows->held_count;
    shows->closed = false;
}

/* ---- what the tree does not know ---- */

static int
obj_name(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct ToriRS_Objtype const* type;

    if( request->u.get_obj_name.obj_id < 0 )
        return 0;
    type = Configs_Obj(core->configs, request->u.get_obj_name.obj_id);
    snprintf(request->u.get_obj_name.out, (size_t)request->u.get_obj_name.cap, "%s", type->name);
    if( request->u.get_obj_name.out_stackable )
        *request->u.get_obj_name.out_stackable = type->stackable ? 1 : 0;
    return 1;
}

/* A script said how far the view may be stretched; the rest of the box is black. */
static int
letterbox(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct RS_CS2Host const* const said = core->cs2;
    struct ToriRS_ViewportClamp const clamp = { said->viewport_fov_min,
                                                said->viewport_fov_max_clamp,
                                                said->viewport_aspect_min,
                                                said->viewport_aspect_max };
    int const width = request->u.get_world_letterbox.box_w;
    int const height = request->u.get_world_letterbox.box_h;
    struct ToriRS_ViewportLetterbox box;

    ToriRS_ViewportLetterboxCompute(
        0, 0, width, height, said->viewport_zoom_near, said->viewport_zoom_far, &clamp, &box);
    *request->u.get_world_letterbox.out_x = box.x;
    *request->u.get_world_letterbox.out_y = box.y;
    *request->u.get_world_letterbox.out_w = box.w;
    *request->u.get_world_letterbox.out_h = box.h;
    return box.w != width || box.h != height;
}

/* 0: another one is armed, or none. */
static int
selected_icon(
    struct GameCore* core,
    struct UITreeHostRequest const* request)
{
    struct UITargetSelectObj const* const armed = &core->armed.obj;

    if( !armed->active || armed->component_id != request->u.get_inv_select_icon.com_id ||
        armed->slot != request->u.get_inv_select_icon.slot )
        return 0;
    return GameCore_LockItemIcon(
        core,
        request->u.get_inv_select_icon.obj_id,
        request->u.get_inv_select_icon.count,
        SCENE_ICON_WHITE);
}

int
GameCore_AnswerTreeRequest(
    void* user,
    struct UITreeHostRequest* request)
{
    struct GameCore* const core = user;
    int answer;

    if( GameCore_AnswerTreePointer(core, request, &answer) )
        return answer;
    switch( request->kind )
    {
    case UITREE_HOST_GET_OBJ_NAME:
        return obj_name(core, request);
    case UITREE_HOST_GET_OBJ_ICON_PLAIN:
        return GameCore_LockItemIcon(
            core,
            request->u.get_obj_icon_plain.obj_id,
            request->u.get_obj_icon_plain.count,
            SCENE_ICON_PLAIN);
    case UITREE_HOST_GET_OBJ_ICON_BORDERED:
        return GameCore_LockItemIcon(
            core,
            request->u.get_obj_icon_bordered.obj_id,
            request->u.get_obj_icon_bordered.count,
            SCENE_ICON_BLACK);
    case UITREE_HOST_GET_INV_COUNT_FONT:
        return GameCore_FontForComponent(
            core, RevConfigRefs_FontCacheId(&core->revision->refs, "p11", false));
    case UITREE_HOST_GET_IF_EVENTS:
        return (int)Interface_Events(core->interface, request->u.get_if_events.com_id);
    case UITREE_HOST_GET_WORLD_LETTERBOX:
        return letterbox(core, request);
    case UITREE_HOST_GET_INV_SELECT_ICON:
        return selected_icon(core, request);
    case UITREE_HOST_GET_MINIMAP_STATE:
    case UITREE_HOST_GET_MINIMAP_HIDDEN:
    case UITREE_HOST_GET_COMPASS_HIDDEN:
        return GameCore_AnswerTreeMap(core, request);
    case UITREE_HOST_GET_ENTITY_OVERLAYS:
        return GameCore_AnswerTreeOverlays(core, request);
    case UITREE_HOST_GET_INKWELL:
        return GameCore_AnswerTreeTap(core, request);
    case UITREE_HOST_GET_CANVAS_OVERLAYS:
        return GameCore_AnswerTreePlugins(core, request);
    case UITREE_HOST_GET_STATIC_SPRITE_SCENE:
        return GameCore_ClientSprite(core, (enum StaticSpriteSlot)request->u.static_sprite.slot);
    case UITREE_HOST_GET_SCROLLBAR_SCENE:
        return GameCore_ClientSprite(core, STATIC_SPRITE_SCROLLBAR);
    case UITREE_HOST_GET_TITLE_SCREEN:
        return -1;
    case UITREE_HOST_GET_WORLDMAP_TILES:
    case UITREE_HOST_GET_WORLDMAP_OVERVIEW:
        return 0; /* its entry is filled at Paint */
    default:
        return 0;
    }
}

/* ---- a picture that is not there yet ---- */

static bool
is_coming(
    struct GameCore const* core,
    SceneId id)
{
    return !Scene_Get(core->scene, id) && !Scene_IsMissing(core->scene, id);
}

static void
wait_for_picture(
    struct InterfaceShows* shows,
    struct ShownLate late)
{
    if( shows->late_count == shows->late_cap )
    {
        shows->late_cap = shows->late_cap ? shows->late_cap * 2 : 32;
        shows->late = ToriMem_Realloc(
            ToriMem_Ui(), shows->late, (size_t)shows->late_cap * sizeof(*shows->late));
        assert(shows->late);
    }
    shows->late[shows->late_count++] = late;
}

/* NULL: it is one of many on its node, as in the inventories of old caches: that has nothing until
 * it is filled. */
static struct ShownOnNode*
on_node(
    struct InterfaceShows* shows,
    struct UITree const* tree,
    int32_t node)
{
    if( node < 0 || UITree_CompType(tree, node) == UIELEM_RS_INV )
        return NULL;
    if( node >= shows->on_nodes_cap )
    {
        int const cap = (int)tree->component_capacity;

        shows->on_nodes =
            ToriMem_Realloc(ToriMem_Ui(), shows->on_nodes, (size_t)cap * sizeof(*shows->on_nodes));
        assert(shows->on_nodes);
        memset(
            shows->on_nodes + shows->on_nodes_cap,
            0,
            (size_t)(cap - shows->on_nodes_cap) * sizeof(*shows->on_nodes));
        shows->on_nodes_cap = cap;
    }
    return shows->on_nodes[node].list == shows->lists ? NULL : &shows->on_nodes[node];
}

/* An entry of a new list: what its node wants if that is filled, else what it had in the list
 * before. That one is locked still, for unlock_hidden_pictures() has looked at that list. */
static void
show_sprite(
    struct GameCore* core,
    struct UITreeEmitBuffer* list,
    int at)
{
    struct InterfaceShows* const shows = &core->shows;
    struct UITree const* const tree = Interface_Tree(core->interface);
    struct UITreeEmitDesc* const entry = &list->cmds[at];
    struct ShownOnNode* const had = on_node(shows, tree, entry->node_index);

    if( is_coming(core, entry->scene_id) )
    {
        wait_for_picture(
            shows, (struct ShownLate){ at, had ? entry->node_index : -1, entry->scene_id });
        if( had && had->list == shows->lists - 1 &&
            had->incarnation == UITree_CompIncarnation(tree, entry->node_index) )
            entry->scene_id = had->id;
    }
    if( had )
        *had = (struct ShownOnNode){ UITree_CompIncarnation(tree, entry->node_index),
                                     shows->lists,
                                     entry->scene_id };
}

/* The list is as it was, but for those that are filled now. */
static void
show_late(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    struct InterfaceShows* const shows = &core->shows;
    int left = 0;

    for( int i = 0; i < shows->late_count; i++ )
    {
        struct ShownLate const late = shows->late[i];

        if( is_coming(core, late.id) )
        {
            shows->late[left++] = late;
            continue;
        }
        list->cmds[late.at].scene_id = late.id;
        if( late.node >= 0 )
            shows->on_nodes[late.node].id = late.id;
        core->seen_changed = true;
    }
    shows->late_count = left;
}

/* ---- the list ---- */

void
GameCore_ListInterface(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    struct UITreeEmitBuffer const* const last = picture->interface;
    struct ShownByName const* font;
    struct UITreeEmitBuffer* list;
    bool made;

    assert(core);
    picture->interface = NULL;
    if( Title_IsOpen(&core->title) )
    {
        GameCore_ListTitle(core);
        return;
    }
    if( core->logging_in || !core->interface || Interface_TopGroup(core->interface) < 0 )
    {
        picture->view = (struct UITreeEmitDesc){ .kind = UITREE_EMIT_WORLD,
                                                 .w = core->config.canvas_width,
                                                 .h = core->config.canvas_height };
        picture->view.clip.w = picture->view.w;
        picture->view.clip.h = picture->view.h;
        core->shows.lists += 2; /* what was in the last one may be let go */
        core->shows.late_count = 0;
        GameCore_BindWorldMapEntry(core, NULL);
        return;
    }
    unlock_hidden_pictures(core, last);
    show_models(core);
    list = Interface_List(
        core->interface, &core->tree_asks, core->pointer.published_hover_com_id, &made);
    picture->interface = list;
    if( !made )
    {
        show_late(core, list);
        return;
    }
    core->shows.lists++;
    core->shows.late_count = 0;
    core->seen_changed = true;
    picture->view.kind = UITREE_EMIT_NONE; /* its size stays: the camera has it */
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_WORLD )
            picture->view = list->cmds[i];
        else if( list->cmds[i].kind == UITREE_EMIT_TEXT )
        {
            font = by_name(&core->shows, SCENE_FONT, list->cmds[i].font_id);
            list->cmds[i].font_id = font ? font->id : -1;
        }
        else if(
            list->cmds[i].kind == UITREE_EMIT_SPRITE && list->cmds[i].scene_id > 0 &&
            /* the mark of a click is the client's own, and stays locked */
            UITree_CompType(Interface_Tree(core->interface), list->cmds[i].node_index) !=
                UIELEM_BUILTIN_CROSS &&
            UITree_CompType(Interface_Tree(core->interface), list->cmds[i].node_index) !=
                UIELEM_BUILTIN_INKWELL )
        {
            /* One that was let go is another picture by now: look_at() does not know this kind of
             * node. */
            assert(list->cmds[i].scene_id < core->shows.held_cap);
            assert(core->shows.held[list->cmds[i].scene_id]);
            show_sprite(core, list, i);
        }
    GameCore_BindMiniMapEntries(core, list);
    GameCore_BindOverlaysEntry(core, list);
    GameCore_BindPluginEntries(core, list);
    GameCore_BindWorldMapEntry(core, list);
}
