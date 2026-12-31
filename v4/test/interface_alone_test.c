/*
 * The interface by itself: no GameCore, no cache, no Scene. This test answers what it asks for, as
 * GameCore does, with two interfaces of its own, and counts the locks. It is linked with interface/
 * alone and what that needs: v3's tree of components.
 */
#include "engine/torirs_types.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/widgets.h"
#include "mem/torirs_mem.h"
#include "ui/uitree_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )
#define COMPONENT(group, child) ((group) << 16 | (child))

enum
{
    TOP = 10,
    BOOK = 20,
    NOTE = 40,    /* nothing is in it */
    NOWHERE = 30, /* the cache has it not */
    SLOT = COMPONENT(TOP, 1),
    PICTURE = COMPONENT(TOP, 2),
    WORDS = COMPONENT(TOP, 3),
    PAGE = COMPONENT(BOOK, 1),
    FIGURE = COMPONENT(BOOK, 3),
    /* The cache's numbers. */
    LEAF = 500, /* sprites: on the first and the second interface */
    SEAL = 501, /* on the second */
    ROSE = 502, /* that nobody shows at first */
    LILY = 503,
    FONT = 7,
    STATUE = 55,  /* a model, */
    BREATHING = 9 /* and its animation */
};

static struct Interface* g_ui;
static struct UITreeHost g_host;
static struct UITreeEmitBuffer* g_list;
static int g_asked[INTERFACE_LOCK_ASSET + 1];
static int g_statue; /* what v3's scene has under that name. 0: nothing */

/* What Scene has: its number is the place in this list. */
static struct UploadedAsset
{
    enum InterfaceAssetKind what;
    int name;
    int locks;
    bool filled;
} g_assets[64];
static int g_asset_count = 1;

static int
lock(
    enum InterfaceAssetKind what,
    int name)
{
    int at = 1;

    while( at < g_asset_count && (g_assets[at].what != what || g_assets[at].name != name) )
        at++;
    CHECK(at < 64);
    if( at == g_asset_count )
        g_assets[g_asset_count++] = (struct UploadedAsset){ .what = what, .name = name };
    g_assets[at].locks++;
    return at;
}

static int
locks_of(
    enum InterfaceAssetKind what,
    int name)
{
    int const at = lock(what, name);

    return --g_assets[at].locks;
}

static void
fill(int asset)
{
    g_assets[asset].filled = true;
    Interface_SetAssetLoaded(g_ui, asset, true);
}

/* A packet or a script puts it there. */
static int
put_sprite(
    int component,
    int name)
{
    struct UITree* const tree = Interface_GetTree(g_ui);
    int const asset = lock(INTERFACE_SPRITE, name);

    if( !Interface_AddSpriteLock(g_ui, asset, g_assets[asset].filled) )
        g_assets[asset].locks--;
    CHECK(UITree_SetGraphicAt(tree, UITree_FindByComponentId(tree, component), asset, 0));
    return asset;
}

/* ---- two interfaces, as the cache may have them ---- */

static struct ToriRS_Component
component(
    int id,
    enum ToriRS_ComponentType type,
    int parent)
{
    struct ToriRS_Component c = {
        .id = id,
        .type = type,
        .parent_id = parent,
        .base_width = 100,
        .base_height = 100,
        .if3 = 1,
        .graphic = -1,
        .graphic_active = -1,
        .model_id = -1,
        .active_model_id = -1,
        .model_seq_id = -1,
        .model_active_seq_id = -1,
        .font_id = -1,
        .over_layer_id = -1,
        .text = "",
        .active_text = "",
        .option = "",
        .target_verb = "",
        .target_base = "",
    };

    for( int i = 0; i < TORIRS_MENU_ACTION_SLOTS; i++ )
        c.ops[i] = "";
    return c;
}

static struct ToriRS_ComponentPack const*
find_components(int group)
{
    static struct ToriRS_Component top[4];
    static struct ToriRS_Component book[4];
    static struct ToriRS_Component note;
    static struct ToriRS_ComponentPack const k_top = { top, 4 };
    static struct ToriRS_ComponentPack const k_book = { book, 4 };
    static struct ToriRS_ComponentPack const k_note = { &note, 1 };

    top[0] = component(COMPONENT(TOP, 0), TORIRS_COMPONENT_LAYER, -1);
    top[1] = component(SLOT, TORIRS_COMPONENT_LAYER, top[0].id);
    top[2] = component(PICTURE, TORIRS_COMPONENT_GRAPHIC, top[0].id);
    top[2].graphic = LEAF;
    top[3] = component(WORDS, TORIRS_COMPONENT_TEXT, top[0].id);
    top[3].font_id = FONT;
    top[3].text = "words";
    book[0] = component(COMPONENT(BOOK, 0), TORIRS_COMPONENT_LAYER, -1);
    book[1] = component(PAGE, TORIRS_COMPONENT_GRAPHIC, book[0].id);
    book[1].graphic = LEAF;
    book[2] = component(COMPONENT(BOOK, 2), TORIRS_COMPONENT_GRAPHIC, book[0].id);
    book[2].graphic = SEAL;
    book[3] = component(FIGURE, TORIRS_COMPONENT_MODEL, book[0].id);
    book[3].model_type = 1;
    book[3].model_id = STATUE;
    book[3].model_seq_id = BREATHING;
    book[3].model_zoom = 1000;
    note = component(COMPONENT(NOTE, 0), TORIRS_COMPONENT_LAYER, -1);
    return group == TOP ? &k_top : group == BOOK ? &k_book : group == NOTE ? &k_note : NULL;
}

/* ---- what GameCore does ---- */

static void
answer(struct InterfaceRequest const* asked)
{
    int asset;

    g_asked[asked->kind]++;
    switch( asked->kind )
    {
    case INTERFACE_HIDE_MODEL:
        CHECK(asked->name == STATUE);
        CHECK(g_statue);
        CHECK(g_assets[g_statue].locks > 0); /* it is not gone before nobody has it */
        g_statue = 0;
        break;
    case INTERFACE_UNLOCK_ASSET:
        CHECK(g_assets[asked->asset].locks > 0);
        CHECK(asked->asset != g_statue);
        g_assets[asked->asset].locks--;
        break;
    case INTERFACE_SHOW_MODEL:
        CHECK(asked->name == STATUE);
        CHECK(g_assets[asked->asset].filled);
        g_statue = asked->asset;
        break;
    case INTERFACE_LOAD_COMPONENTS:
        Interface_SetComponents(g_ui, asked, find_components(asked->group));
        break;
    case INTERFACE_LOCK_ASSET:
        asset = lock(asked->asset_kind, asked->name);
        if( !Interface_SetAsset(g_ui, asked, asset, g_assets[asset].filled) )
            g_assets[asset].locks--;
        break;
    }
}

static void
answer_all(void)
{
    struct InterfaceRequest asked;

    for( int i = 0; Interface_TakeRequest(g_ui, &asked); i++ )
    {
        CHECK(i < 40);
        answer(&asked);
    }
}

static enum InterfaceListChange
picture(void)
{
    enum InterfaceListChange change;

    Interface_PrepareList(g_ui);
    answer_all();
    g_list = Interface_BuildDrawList(g_ui, &g_host, -1, &change);
    return change;
}

static void
open(
    int slot,
    int group)
{
    struct InterfaceClosed closed = { .count = 0 };

    if( !Interface_IsUnpacked(g_ui, group) )
        Interface_StartUnpacking(g_ui, group);
    answer_all();
    Interface_Open(g_ui, slot, group, 0, &closed);
    CHECK(closed.count == 0);
}

/* So a look over the tree is due. */
static void
close_slot(int slot)
{
    struct InterfaceClosed closed = { .count = 0 };

    CHECK(Interface_Close(g_ui, slot, &closed));
    CHECK(closed.count == 1);
}

/* v3's walk asks what is not in the tree: here there is nothing. */
static int
answer_tree(
    void* user,
    struct UITreeHostRequest* request)
{
    return request->kind == UITREE_HOST_GET_IF_EVENTS ? 0 : -1;
}

static int
seen_on(int component)
{
    for( int i = 0; i < g_list->count; i++ )
        if( g_list->cmds[i].component_id == component )
            return g_list->cmds[i].kind == UITREE_EMIT_TEXT ? g_list->cmds[i].font_id
                                                            : g_list->cmds[i].scene_id;
    return -1;
}

/* ---- */

static void
test_unpack(void)
{
    struct InterfaceRequest asked;

    CHECK(!Interface_TakeRequest(g_ui, &asked));
    Interface_StartUnpacking(g_ui, NOWHERE);
    answer_all();
    CHECK(!Interface_IsUnpacked(g_ui, NOWHERE));
    CHECK(g_asked[INTERFACE_LOCK_ASSET] == 0);
    OK("an interface that the cache has not: asked for once, and nothing is locked");
    Interface_StartUnpacking(g_ui, TOP);
    for( int i = 0; i < 2; i++ )
    {
        CHECK(Interface_TakeRequest(g_ui, &asked));
        CHECK(asked.kind == INTERFACE_LOAD_COMPONENTS);
        CHECK(asked.group == TOP);
    }
    answer(&asked);
    CHECK(Interface_TakeRequest(g_ui, &asked));
    CHECK(asked.kind == INTERFACE_LOCK_ASSET);
    CHECK(asked.asset_kind == INTERFACE_SPRITE);
    CHECK(asked.name == LEAF);
    CHECK(!Interface_IsUnpacked(g_ui, TOP));
    answer_all();
    CHECK(Interface_IsUnpacked(g_ui, TOP));
    CHECK(g_asked[INTERFACE_LOCK_ASSET] == 2);
    CHECK(locks_of(INTERFACE_SPRITE, LEAF) == 1);
    CHECK(locks_of(INTERFACE_FONT, FONT) == 1);
    OK("a request stays until it is answered; with the last answer the components are there");
}

static void
test_late(void)
{
    int const leaf = lock(INTERFACE_SPRITE, LEAF);
    int rose;
    int lily;

    g_assets[leaf].locks--;
    open(-1, TOP);
    CHECK(picture() == INTERFACE_LIST_NEW);
    CHECK(seen_on(PICTURE) == leaf); /* of which nothing is seen */
    CHECK(seen_on(WORDS) == lock(INTERFACE_FONT, FONT));
    g_assets[seen_on(WORDS)].locks--;
    CHECK(picture() == INTERFACE_LIST_SAME);
    fill(leaf);
    CHECK(picture() == INTERFACE_LIST_SPRITES_CHANGED);
    CHECK(picture() == INTERFACE_LIST_SAME);
    OK("the list again, and once more when a sprite in it is here");

    rose = put_sprite(PICTURE, ROSE);
    CHECK(picture() == INTERFACE_LIST_NEW);
    CHECK(seen_on(PICTURE) == leaf);
    lily = put_sprite(PICTURE, LILY);
    open(SLOT, BOOK);
    CHECK(locks_of(INTERFACE_SPRITE, LEAF) == 1);
    close_slot(SLOT);
    CHECK(picture() == INTERFACE_LIST_NEW);
    CHECK(seen_on(PICTURE) == leaf);
    CHECK(g_assets[leaf].locks == 1); /* on no node, but seen */
    CHECK(g_assets[rose].locks == 1); /* that the last list waited for */
    fill(rose);
    CHECK(picture() == INTERFACE_LIST_SAME);
    CHECK(seen_on(PICTURE) == leaf);
    fill(lily);
    CHECK(picture() == INTERFACE_LIST_SPRITES_CHANGED);
    CHECK(seen_on(PICTURE) == lily);
    OK("a sprite that is not here yet: its node has the one before");

    open(SLOT, BOOK);
    close_slot(SLOT);
    (void)picture();
    CHECK(g_assets[leaf].locks == 0);
    CHECK(g_assets[rose].locks == 0);
    CHECK(g_assets[lily].locks == 1);
    CHECK(locks_of(INTERFACE_SPRITE, SEAL) == 0);
    CHECK(locks_of(INTERFACE_FONT, FONT) == 1);
    OK("what no node shows any more is let go; the fonts stay");
}

static void
test_model(void)
{
    int first;
    int second;

    memset(g_asked, 0, sizeof(g_asked));
    open(SLOT, BOOK);
    first = lock(INTERFACE_MODEL, STATUE);
    g_assets[first].locks--;
    CHECK(g_assets[first].locks == 1);
    CHECK(locks_of(INTERFACE_ANIMATION, BREATHING) == 1);
    (void)picture();
    CHECK(!g_statue);
    fill(first);
    CHECK(!g_statue);
    (void)picture();
    CHECK(g_statue == first);
    (void)picture();
    CHECK(g_asked[INTERFACE_SHOW_MODEL] == 1);

    /* Another one under the same name: as when a figure is dressed anew. */
    second = lock(INTERFACE_MODEL, -1);
    CHECK(Interface_SetNamedAsset(g_ui, INTERFACE_MODEL, STATUE, second, false));
    CHECK(!Interface_SetNamedAsset(g_ui, INTERFACE_MODEL, STATUE, second, false));
    open(PAGE, NOTE);
    close_slot(PAGE);
    (void)picture();
    CHECK(g_statue == first);
    CHECK(g_assets[first].locks == 1);
    fill(second);
    (void)picture();
    CHECK(g_statue == second);
    OK("a model is shown when it is filled, and the one before it until then");

    memset(g_asked, 0, sizeof(g_asked));
    close_slot(SLOT);
    (void)picture();
    CHECK(!g_statue);
    CHECK(g_asked[INTERFACE_HIDE_MODEL] == 1);
    CHECK(g_assets[first].locks == 0);
    CHECK(g_assets[second].locks == 0);
    CHECK(locks_of(INTERFACE_ANIMATION, BREATHING) == 0);
    OK("closed: it leaves v3's scene first, and then its lock goes");
}

static void
test_lent(void)
{
    struct UITree* const tree = Interface_GetTree(g_ui);
    int const own = lock(INTERFACE_SPRITE, 900); /* somebody else's lock */

    fill(own);
    Interface_BorrowSprite(g_ui, own, true);
    CHECK(UITree_SetGraphicAt(tree, UITree_FindByComponentId(tree, PICTURE), own, 0));
    (void)picture();
    CHECK(seen_on(PICTURE) == own);
    (void)put_sprite(PICTURE, LILY);
    open(SLOT, BOOK);
    close_slot(SLOT);
    (void)picture();
    CHECK(g_assets[own].locks == 1);
    Interface_ReturnSprite(g_ui, own);
    open(SLOT, BOOK);
    close_slot(SLOT);
    (void)picture();
    CHECK(g_assets[own].locks == 1);
    g_assets[own].locks--;
    OK("one that is lent is never let go");
}

/* ---- items, and what plugins put over them ---- */

static int
give_icon(int name)
{
    int const icon = lock(INTERFACE_SPRITE, name);

    g_assets[icon].filled = true;
    if( !Interface_AddSpriteLock(g_ui, icon, true) )
        g_assets[icon].locks--;
    return icon;
}

static int
cover(
    uint64_t owner,
    int32_t node,
    int obj)
{
    int const icon = give_icon(1000 + obj);

    CHECK(
        Interface_ChangeWidget(
            g_ui,
            &(struct InterfaceWidgetChange){ .kind = WIDGET_SET_GAME_ITEM,
                                             .node = Interface_NodeRef(g_ui, node),
                                             .owner = owner,
                                             .a = obj,
                                             .b = 1,
                                             .c = icon,
                                             .d = -1 }) == WIDGET_CHANGED);
    return icon;
}

static void
uncover(
    uint64_t owner,
    int32_t node)
{
    CHECK(
        Interface_ChangeWidget(
            g_ui,
            &(struct InterfaceWidgetChange){ .kind = WIDGET_RESET,
                                             .node = Interface_NodeRef(g_ui, node),
                                             .owner = owner }) == WIDGET_CHANGED);
}

/* A picture, for what was in the last one stays; then something is closed, so it looks which ones
 * no node shows. */
static void
look(void)
{
    (void)picture();
    open(SLOT, NOTE);
    close_slot(SLOT);
    (void)picture();
}

static int
obj_on(int32_t node)
{
    return Interface_DescribeNode(g_ui, node).obj;
}

static void
test_covered_items(void)
{
    enum
    {
        HE = 7, /* two plugins */
        SHE = 8
    };
    int32_t const node = Interface_FindNode(g_ui, PICTURE);
    int const own = give_icon(1001);
    int his;
    int hers;

    Interface_SetItem(g_ui, node, 1, 1, own, 0);
    his = cover(HE, node, 2);
    hers = cover(SHE, node, 3);
    look();
    CHECK(obj_on(node) == 3);
    CHECK(g_assets[own].locks == 1 && g_assets[his].locks == 1 && g_assets[hers].locks == 1);
    for( int obj = 4; obj < 14; obj++ )
        hers = cover(SHE, node, obj);
    look();
    CHECK(locks_of(INTERFACE_SPRITE, 1003) == 0);
    CHECK(locks_of(INTERFACE_SPRITE, 1012) == 0);
    CHECK(g_assets[own].locks == 1 && g_assets[his].locks == 1 && g_assets[hers].locks == 1);
    uncover(SHE, node);
    look();
    CHECK(obj_on(node) == 2);
    CHECK(g_assets[own].locks == 1 && g_assets[his].locks == 1 && g_assets[hers].locks == 0);
    Interface_ResetPluginChanges(g_ui, HE);
    look();
    CHECK(obj_on(node) == 1);
    CHECK(g_assets[own].locks == 1 && g_assets[his].locks == 0);
    OK("a plugin's item over the game's: all that may be seen again are locked, and no other");

    his = cover(HE, node, 2);
    hers = give_icon(1005);
    Interface_SetItem(g_ui, node, 5, 1, hers, 0);
    look();
    CHECK(g_assets[own].locks == 0 && g_assets[his].locks == 0 && g_assets[hers].locks == 1);
    uncover(HE, node);
    CHECK(obj_on(node) == 5);
    his = cover(HE, node, 2);
    look();
    CHECK(g_assets[his].locks == 1 && g_assets[hers].locks == 1);
    uncover(HE, node);
    CHECK(obj_on(node) == 5);
    Interface_ClearItems(g_ui, node);
    look();
    CHECK(g_assets[his].locks == 0 && g_assets[hers].locks == 0);
    OK("the game writes there itself: the plugin's is gone, and another one is over that");

    open(SLOT, BOOK);
    (void)cover(HE, Interface_FindNode(g_ui, PAGE), 2);
    close_slot(SLOT);
    look();
    CHECK(locks_of(INTERFACE_SPRITE, 1002) == 0);
    OK("and nothing is left of one whose component has gone");
}

/* The renderer has lost everything. */
static void
test_lost(void)
{
    int count = 0;

    for( int asset = 0; (asset = Interface_NextAsset(g_ui, asset)); count++ )
        Interface_SetAssetLoaded(g_ui, asset, false);
    CHECK(count >= 2);
    CHECK(picture() == INTERFACE_LIST_SAME);
    (void)UITree_SetHideAt(
        Interface_GetTree(g_ui), UITree_FindByComponentId(Interface_GetTree(g_ui), WORDS), true);
    CHECK(picture() == INTERFACE_LIST_NEW);
    fill(seen_on(PICTURE));
    CHECK(picture() == INTERFACE_LIST_SPRITES_CHANGED);
    OK("what is not filled any more is waited for again");
    Interface_SkipList(g_ui);
    CHECK(picture() == INTERFACE_LIST_SAME);
}

static void
test_end(void)
{
    open(SLOT, BOOK);
    (void)picture();
    CHECK(g_statue);
    Interface_ReleaseAllAssets(g_ui);
    answer_all();
    CHECK(!g_statue);
    CHECK(Interface_NextAsset(g_ui, 0) == 0);
    for( int i = 1; i < g_asset_count; i++ )
        CHECK(g_assets[i].locks == 0);
    OK("at the end every lock is given back");
}

int
main(void)
{
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    before = (long long)ToriMem_LiveTotal();
    UITree_HostInit(&g_host);
    g_host.request = answer_tree;
    g_ui = Interface_New(765, 503);
    test_unpack();
    test_late();
    test_model();
    test_lent();
    test_covered_items();
    test_lost();
    test_end();
    Interface_Free(g_ui);
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");
    ToriMem_Shutdown();
    printf("interface_alone: PASS\n");
    return 0;
}
