#include "title/title_components.h"

#include "mem/torirs_mem.h"
#include "ui/uitree.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_role.h"

#include <assert.h>
#include <string.h>

#define NODES_AT_FIRST 128

void
TitleComponents_Init(
    struct TitleComponents* c,
    int sprite_capacity)
{
    assert(c);
    assert(sprite_capacity >= 0);
    memset(c, 0, sizeof(*c));
    c->tree = UITree_New(NODES_AT_FIRST);
    c->sprites = ToriMem_Calloc(ToriMem_Ui(), (size_t)sprite_capacity + 1, sizeof(int));
    assert(c->sprites);
}

void
TitleComponents_Free(struct TitleComponents* c)
{
    assert(c);
    if( c->tree )
        UITree_Free(c->tree);
    ToriMem_Free(ToriMem_Ui(), c->sprites);
    memset(c, 0, sizeof(*c));
}

void
TitleComponents_FindNodes(
    struct TitleComponents* c,
    struct UITreeRoleTable* roles)
{
    static char const* const k_roles[TITLE_NODE_COUNT] = {
        [TITLE_NODE_MENU_PAGE] = "title_menu_group",
        [TITLE_NODE_FORM_PAGE] = "title_form_group",
        [TITLE_NODE_INFO_PAGE] = "title_info_group",
        [TITLE_NODE_ACCOUNTS_PAGE] = "title_accounts_group",
        [TITLE_NODE_CHARACTERS_PAGE] = "title_characters_group",
        [TITLE_NODE_LINK_PAGE] = "title_link_group",
        [TITLE_NODE_PROGRESS_PAGE] = "title_progress_group",
        [TITLE_NODE_FORM_BUTTONS] = "title_form_buttons",
        [TITLE_NODE_CHOSEN_NAME] = "title_chosen_name",
        [TITLE_NODE_ACCOUNTS_ICON] = "title_form_accounts_icon",
        [TITLE_NODE_ACCOUNT] = "title_account_0",
        "title_account_1",
        "title_account_2",
        "title_account_3",
        [TITLE_NODE_ACCOUNT_NAME] = "title_account_name_0",
        "title_account_name_1",
        "title_account_name_2",
        "title_account_name_3",
    };
    struct UITree const* const tree = c->tree;
    int32_t* const nodes = c->nodes;
    uint16_t ids[TITLE_NODE_FIELD];

    assert(tree);
    assert(roles);
    for( int i = 0; i < TITLE_NODE_COUNT; i++ )
        nodes[i] = -1;
    for( int i = 0; i < TITLE_NODE_FIELD; i++ )
        ids[i] = UITree_RoleFind(roles, k_roles[i]);
    /* tree-walk-exempt: once, when the title is made; nothing is added to its tree later */
    for( int32_t node = (int32_t)tree->component_count - 1; node >= 0; node-- )
    {
        if( UITree_CompFreed(tree, node) )
            continue;
        if( UITree_CompType(tree, node) == UIELEM_BUILTIN_LOGIN_INPUT )
            nodes[TITLE_NODE_FIELD + UITree_LoginInput(tree, node)->field] = node;
        for( int i = 0; i < TITLE_NODE_FIELD; i++ )
            if( ids[i] && UITree_CompRoleId(tree, node) == ids[i] )
                nodes[i] = node;
    }
    UITree_RoleTableFree(roles);
    UITree_LayoutInvalidate(c->tree);
}
