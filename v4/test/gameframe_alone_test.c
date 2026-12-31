/*
 * The frame round the game of 2004 by itself: `make -C v4 test-gameframe_alone`. It is linked with
 * gameframe/ alone and what that needs of v3. This test has the description that Revision reads,
 * for each of the revisions that there are, and gives a number for each picture; there is no cache.
 */
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "gameframe/gameframe_build.h"
#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"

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

enum
{
    TABS = 14,
    FIRST_PICTURE = 1000,
    FIRST_FONT = 2000,
    FIRST_CHROME_SPRITE = 3000,
    BUTTON_PIECES = 3, /* of "Manage Plugins", whose plate is the client's own art */
    TYPES = 64
};

static struct UIBuilderManifest
read_says(
    char const* layout,
    char const* cache)
{
    struct UIBuilderManifest says;
    struct UIBuilderManifestSources const from = { .ui_ini_path = layout,
                                                   .cache_ini_path = cache,
                                                   .root_interface_id = -1,
                                                   .layout_group = "fixed" };

    uibuilder_manifest_init(&says);
    (void)uibuilder_manifest_from_sources(&says, &from); /* what it read is looked at */
    CHECK(says.op_count > 0 && says.sprite_count > 0 && says.font_count > 0);
    return says;
}

static bool
is_under(
    struct UITree const* tree,
    int32_t node,
    int32_t parent)
{
    while( node >= 0 && node != parent )
        node = UITree_CompParent(tree, node);
    return node == parent;
}

static int32_t
push(struct UITree* tree)
{
    return UITree_Push(
        tree,
        -1,
        &(struct UITreeNodeSpec){
            .type = UIELEM_RS_LAYER, .component_id = -1, .width = 765, .height = 503 });
}

static void
check_font(
    struct UIBuilderManifest const* says,
    int font,
    char const* name)
{
    CHECK(font >= FIRST_FONT && font < FIRST_FONT + says->font_count);
    CHECK(strcmp(says->fonts[font - FIRST_FONT].name, name) == 0);
}

/* RevConfig may describe a node after what is under it: here the one that all is under. */
static void
describe_last(struct UIBuilderManifest* says)
{
    struct UIBuilderTreeOp const first = says->ops[0];

    CHECK(first.name[0] && strcmp(says->ops[1].parent_name, first.name) == 0);
    memmove(says->ops, says->ops + 1, (size_t)(says->op_count - 1) * sizeof(*says->ops));
    says->ops[says->op_count - 1] = first;
}

static void
test_frame(
    char const* layout,
    char const* cache)
{
    struct UIBuilderManifest says = read_says(layout, cache);
    size_t const ops_size = (size_t)says.op_count * sizeof(*says.ops);
    struct UIBuilderTreeOp* const ops_before = malloc(ops_size);
    int* const pictures = calloc((size_t)says.sprite_count, sizeof(*pictures));
    int* const fonts = calloc((size_t)says.font_count, sizeof(*fonts));
    int chrome_sprites[TORIRS_CHROME_SKIN_SLOT_COUNT];
    struct UITreeRoleTable names = { 0 };
    struct UITree* const tree = UITree_New(64);
    int32_t const before = push(tree);
    int32_t const parent = push(tree);
    int const ops = says.op_count;
    int types[TYPES] = { 0 };
    bool tabs[TABS] = { 0 };
    bool stones[TABS] = { 0 };
    int shown = 0;
    int button_pieces = 0;
    int roles = 0;

    describe_last(&says);
    for( int i = 0; i < ops; i++ )
        (void)UITree_RoleIntern(&names, says.ops[i].role);
    memcpy(ops_before, says.ops, ops_size);
    /* The last one the cache has not. */
    for( int i = 0; i + 1 < says.sprite_count; i++ )
        pictures[i] = FIRST_PICTURE + i;
    for( int i = 0; i < says.font_count; i++ )
        fonts[i] = FIRST_FONT + i;
    for( int i = 0; i < TORIRS_CHROME_SKIN_SLOT_COUNT; i++ )
        chrome_sprites[i] = FIRST_CHROME_SPRITE + i;
    Gameframe_BuildTree(
        tree,
        parent,
        &(struct GameframeBuildInput){ .manifest = &says,
                                       .role_names = &names,
                                       .sprites = pictures,
                                       .chrome_sprites = chrome_sprites,
                                       .fonts = fonts });

    /* It is there for the next session as it was. */
    CHECK(says.op_count == ops);
    CHECK(memcmp(ops_before, says.ops, ops_size) == 0);
    CHECK(UITree_CompNextSibling(tree, before) == parent);
    CHECK(UITree_CompNextSibling(tree, parent) < 0);
    CHECK(UITree_CompFirstChild(tree, before) < 0);
    for( int32_t node = parent + 1; node < (int32_t)tree->component_count; node++ )
    {
        int const type = UITree_CompType(tree, node);

        CHECK(is_under(tree, node, parent));
        CHECK(type < TYPES);
        types[type]++;
        if( type == UIELEM_BUILTIN_SIDEBAR )
        {
            int const tab = UITree_CompSidebar(tree, node)->tabno;

            CHECK(tab >= 0 && tab < TABS && !tabs[tab]);
            tabs[tab] = true;
        }
        if( type == UIELEM_BUILTIN_REDSTONE_TAB )
        {
            int const tab = UITree_CompRedstoneTab(tree, node)->tabno;

            CHECK(tab >= 0 && tab < TABS && !stones[tab]);
            stones[tab] = true;
        }
        if( type == UIELEM_BUILTIN_SPRITE && UITree_CompSprite(tree, node)->scene_id > 0 )
        {
            CHECK(UITree_CompSprite(tree, node)->scene_id >= FIRST_PICTURE);
            CHECK(UITree_CompSprite(tree, node)->scene_id < FIRST_PICTURE + says.sprite_count);
            shown++;
        }
        if( type == UIELEM_RS_GRAPHIC )
            button_pieces += UITree_CompRsGraphic(tree, node)->scene_id >= FIRST_CHROME_SPRITE;
        if( type == UIELEM_BUILTIN_HOVERTEXT )
            check_font(&says, UITree_CompHovertext(tree, node)->font_id, "b12");
        if( type == UIELEM_BUILTIN_CHAT )
            check_font(&says, UITree_Chat(tree, node)->font_id, "p12");
        roles += UITree_CompRoleId(tree, node) != 0;
        CHECK(UITree_CompPosition(tree, node)->kind == UIPOS_XY);
    }
    CHECK(roles > TABS);
    CHECK(tree->hotkey_count > TABS); /* two tabs have several */
    for( int i = 0; i < tree->hotkey_count; i++ )
        CHECK(UITree_CompType(tree, tree->hotkeys[i].node_index) == UIELEM_BUILTIN_TAB_ICONS);
    CHECK(types[UIELEM_BUILTIN_SIDEBAR] == TABS);
    CHECK(types[UIELEM_BUILTIN_REDSTONE_TAB] == TABS);
    CHECK(types[UIELEM_BUILTIN_WORLD] == 1);
    CHECK(types[UIELEM_BUILTIN_MINIMAP] == 1);
    CHECK(types[UIELEM_BUILTIN_COMPASS] == 1);
    CHECK(types[UIELEM_BUILTIN_CHAT] == 1);
    CHECK(types[UIELEM_BUILTIN_CHAT_BUTTON] == 4);
    CHECK(shown > 0);
    CHECK(button_pieces == BUTTON_PIECES);
    /* Every tree of v4 has these already; a second one would show what is long gone. */
    CHECK(types[UIELEM_BUILTIN_MINIMENU] == 0);
    CHECK(types[UIELEM_BUILTIN_CROSS] == 0);
    CHECK(types[UIELEM_BUILTIN_INKWELL] == 0);
    CHECK(types[UIELEM_BUILTIN_ENTITY_OVERLAY] == 0);
    CHECK(types[UIELEM_BUILTIN_DEBUG_OVERLAY] == 0);
    UITree_Free(tree);
    UITree_RoleTableFree(&names);
    free(fonts);
    uibuilder_manifest_free(&says);
    free(pictures);
    free(ops_before);
    printf("ok   %s\n", cache);
}

int
main(void)
{
#define UI245 "revconfig/rs245_2lc/client_revconfig_rs245_2lc_ui.ini"
#define UI225 "revconfig/rs225lc/client_revconfig_rs225lc_ui.ini"

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    test_frame(UI245, "revconfig/rs289lc/client_revconfig_rs289lc.ini");
    test_frame(UI245, "revconfig/rs245_2lc/client_revconfig_rs245_2lc.ini");
    test_frame(UI225, "revconfig/rs225lc/client_revconfig_rs225lc.ini");
    printf("gameframe_alone: PASS\n");
    return 0;
}
