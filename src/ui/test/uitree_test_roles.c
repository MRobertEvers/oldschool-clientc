#include "test_harness.h"

#include "uitree_role.h"
#include "uitree_scroll.h"
#include "uitree_interact.h"

#include <stdlib.h>

/*
 * Semantic roles: naming an element by what it IS, and finding it again after
 * the tree underneath has been rebuilt.
 *
 * The cases that matter are the ones a uid cannot survive. A CS2 rebuild --
 * CC_DELETEALL then CC_CREATE, which the chatbox does per message -- hands the
 * recycled uid straight back out, so anything that remembered one is now
 * pointing at a different component that looks entirely valid. A role
 * addressed as (parent, sub_id) has to come back with the NEW node, and a memo
 * that survived that rebuild would be the bug this exists to prevent.
 */

static struct UITreeRoleMatcher
matcher_slot(int slot, int member)
{
    struct UITreeRoleMatcher m;
    memset(&m, 0, sizeof(m));
    m.kind = UITREE_ROLE_MATCH_SLOT;
    m.slot = (int16_t)slot;
    m.member = member;
    return m;
}

static struct UITreeRoleMatcher
matcher_id(int uid)
{
    struct UITreeRoleMatcher m;
    memset(&m, 0, sizeof(m));
    m.kind = UITREE_ROLE_MATCH_ID;
    m.uid = uid;
    m.member = -1;
    return m;
}

static struct UITreeRoleMatcher
matcher_clientcode(int code)
{
    struct UITreeRoleMatcher m;
    memset(&m, 0, sizeof(m));
    m.kind = UITREE_ROLE_MATCH_CLIENTCODE;
    m.value = code;
    m.member = -1;
    return m;
}

static struct UITreeRoleMatcher
matcher_cc(int parent_uid, int sub_id)
{
    struct UITreeRoleMatcher m;
    memset(&m, 0, sizeof(m));
    m.kind = UITREE_ROLE_MATCH_CC;
    m.uid = parent_uid;
    m.value = sub_id;
    m.member = -1;
    return m;
}

static struct UITreeRoleMatcher
matcher_cc_typed(int parent_uid, int sub_id, int cc_type)
{
    struct UITreeRoleMatcher m;
    memset(&m, 0, sizeof(m));
    m.kind = UITREE_ROLE_MATCH_CC;
    m.uid = parent_uid;
    m.value = sub_id;
    m.member = -1;
    m.cc_type = cc_type;
    return m;
}

static uint16_t
declare(struct UITreeRoleTable* table, char const* name, struct UITreeRoleMatcher m)
{
    uint16_t id = UITree_RoleIntern(table, name);
    TEST_ASSERT(id != 0, "intern returns a nonzero role id");
    TEST_ASSERT(UITree_RoleAddMatcher(table, id, &m), "matcher appended");
    return id;
}

/* A node carrying a clientCode, which no push helper sets. */
static int32_t
push_client_code(struct UITree* tree, int32_t parent, int component_id, int client_code)
{
    struct UITreeNodeSpec spec;
    struct UITreeBehavior behavior;
    memset(&spec, 0, sizeof(spec));
    memset(&behavior, 0, sizeof(behavior));
    behavior.client_code = client_code;
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = component_id;
    spec.width = 20;
    spec.height = 20;
    spec.has_position = 1;
    spec.behavior = &behavior;
    return UITree_Push(tree, parent, &spec);
}

/* A node stamped with an authored role, the way the revconfig bake does. */
static int32_t
push_authored(struct UITree* tree, int32_t parent, uint16_t role_id)
{
    struct UITreeNodeSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = -1;
    spec.width = 30;
    spec.height = 30;
    spec.has_position = 1;
    spec.role_id = role_id;
    return UITree_Push(tree, parent, &spec);
}

static void
test_role_vocabulary(void)
{
    /* The slot names are the role spelling of enum UITreeFrameSlot; a rename on
     * one side and not the other is exactly the silent drift this guards. */
    TEST_ASSERT(
        UITree_RoleSlotFromName("viewport") == UITREE_FRAME_SLOT_VIEWPORT, "viewport name");
    TEST_ASSERT(UITree_RoleSlotFromName("minimap") == UITREE_FRAME_SLOT_MINIMAP, "minimap name");
    TEST_ASSERT(
        UITree_RoleSlotFromName("chat_buttons") == UITREE_FRAME_SLOT_CHAT_BUTTONS,
        "chat_buttons name");
    TEST_ASSERT(UITree_RoleSlotFromName("wibble") < 0, "an unknown slot name is refused");

    /* Chat filters have names; a sidebar tabno does not and is a number. */
    TEST_ASSERT(
        UITree_RoleSlotMemberFromName(UITREE_FRAME_SLOT_CHAT_BUTTONS, "report") == 3,
        "report is filter 3");
    TEST_ASSERT(
        UITree_RoleSlotMemberFromName(UITREE_FRAME_SLOT_CHAT_BUTTONS, "public") == 0,
        "public is filter 0");
    TEST_ASSERT(
        UITree_RoleSlotMemberFromName(UITREE_FRAME_SLOT_SIDEBAR, "10") == 10,
        "a sidebar member is its tabno");
    TEST_ASSERT(
        UITree_RoleSlotMemberFromName(UITREE_FRAME_SLOT_CHAT_BUTTONS, "wibble") < 0,
        "an unknown filter name is refused");
}

static void
test_role_table(void)
{
    struct UITreeRoleTable table;
    uint16_t a, b;
    memset(&table, 0, sizeof(table));

    a = UITree_RoleIntern(&table, "report_button");
    b = UITree_RoleIntern(&table, "logout_screen");
    TEST_ASSERT(a != 0 && b != 0 && a != b, "distinct names intern distinctly");
    TEST_ASSERT(
        UITree_RoleIntern(&table, "report_button") == a, "the same name interns to the same id");
    TEST_ASSERT(UITree_RoleFind(&table, "report_button") == a, "find agrees with intern");
    TEST_ASSERT(UITree_RoleFind(&table, "never_declared") == 0, "an unknown name is role 0");
    TEST_ASSERT(strcmp(UITree_RoleName(&table, a), "report_button") == 0, "name round-trips");
    TEST_ASSERT(UITree_RoleName(&table, 0) == NULL, "role 0 has no name");

    /* The name index survives its own rebuilds: interning past several
     * doublings keeps every earlier name findable and every unknown name 0. */
    {
        struct UITreeRoleTable many = { 0 };
        char name[UITREE_ROLE_NAME_MAX];
        int all_found = 1, none_bogus = 1;
        for( int i = 0; i < 300; i++ )
        {
            snprintf(name, sizeof(name), "indexed_role_%d", i);
            TEST_ASSERT(UITree_RoleIntern(&many, name) == (uint16_t)(i + 1), "ids stay dense across index rebuilds");
        }
        for( int i = 0; i < 300; i++ )
        {
            snprintf(name, sizeof(name), "indexed_role_%d", i);
            if( UITree_RoleFind(&many, name) != (uint16_t)(i + 1) ) all_found = 0;
            snprintf(name, sizeof(name), "indexed_role_%d_", i);
            if( UITree_RoleFind(&many, name) != 0 ) none_bogus = 0;
        }
        TEST_ASSERT(all_found, "every interned name is found through the index after rebuilds");
        TEST_ASSERT(none_bogus, "a near-miss name is role 0");
        TEST_ASSERT(many.name_index_capacity >= 600, "the index is kept at most half full");
        UITree_RoleTableFree(&many);
        TEST_ASSERT(many.name_index == NULL, "free drops the index");
    }

    /* A chain is capped, and the rung past the cap is refused rather than
     * quietly dropped -- the caller is the one that must report it. */
    for( int i = 0; i < UITREE_ROLE_MAX_MATCHERS; i++ )
    {
        struct UITreeRoleMatcher m = matcher_id(1000 + i);
        TEST_ASSERT(UITree_RoleAddMatcher(&table, a, &m), "rung fits");
    }
    {
        struct UITreeRoleMatcher m = matcher_id(9999);
        TEST_ASSERT(!UITree_RoleAddMatcher(&table, a, &m), "a chain past the cap refuses");
    }

    UITree_RoleTableFree(&table);
}

static void
test_role_resolution(void)
{
    struct UITreeRoleTable table;
    struct UITree* tree = UITree_New(4);
    int const top_uid = (161 << 16) | 10;
    int32_t top, logout, authored_node;
    uint16_t r_id, r_code, r_authored, r_absent, r_chain;

    memset(&table, 0, sizeof(table));
    TEST_ASSERT(tree != NULL, "UITree_New");

    top = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, top_uid, 0, 0, 200, 200);
    logout = push_client_code(tree, top, (161 << 16) | 42, 205);
    TEST_ASSERT(logout >= 0, "pushed a clientCode node");

    /* id(): the plainest binding. */
    r_id = declare(&table, "logout_by_id", matcher_id((161 << 16) | 42));
    TEST_ASSERT(UITree_RoleNode(tree, &table, r_id) == logout, "id() resolves");

    /* clientcode(): the cache's own tag. */
    r_code = declare(&table, "logout_by_code", matcher_clientcode(205));
    TEST_ASSERT(UITree_RoleNode(tree, &table, r_code) == logout, "clientcode() resolves");

    /* An undeclared role, and a declared one nothing satisfies, both answer -1
     * -- an ANSWER, not a fault. */
    TEST_ASSERT(UITree_RoleNodeByName(tree, &table, "never_declared") < 0, "unknown role is -1");
    r_absent = declare(&table, "not_here", matcher_id((999 << 16) | 1));
    TEST_ASSERT(UITree_RoleNode(tree, &table, r_absent) < 0, "an unmatched chain is -1");

    /* The chain falls through in order: rung 0 misses, rung 1 answers. */
    r_chain = UITree_RoleIntern(&table, "chained");
    {
        struct UITreeRoleMatcher miss = matcher_id((999 << 16) | 2);
        struct UITreeRoleMatcher hit = matcher_clientcode(205);
        UITree_RoleAddMatcher(&table, r_chain, &miss);
        UITree_RoleAddMatcher(&table, r_chain, &hit);
    }
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_chain) == logout, "a chain falls through to the next rung");

    /* The authored channel, and its precedence: a node stamped at bake wins
     * over a chain that would have found something else. */
    r_authored = UITree_RoleIntern(&table, "authored");
    authored_node = push_authored(tree, top, r_authored);
    TEST_ASSERT(authored_node >= 0, "pushed an authored node");
    UITree_RoleMarkAuthored(&table, r_authored);
    {
        struct UITreeRoleMatcher m = matcher_id((161 << 16) | 42);
        UITree_RoleAddMatcher(&table, r_authored, &m);
    }
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_authored) == authored_node,
        "the authored tag outranks the chain");

    UITree_RoleTableFree(&table);
    UITree_Free(tree);
}

static void
test_role_dynamic_rebuild(void)
{
    struct UITreeRoleTable table;
    struct UITree* tree = UITree_New(4);
    int const parent_uid = (162 << 16) | 3;
    int32_t parent, first, second;
    uint16_t role;

    memset(&table, 0, sizeof(table));
    TEST_ASSERT(tree != NULL, "UITree_New");

    parent = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, parent_uid, 0, 0, 100, 100);

    role = declare(&table, "xp_counter", matcher_cc(parent_uid, 4));

    /* Nothing built yet: the parent is there and the child is not, which is a
     * state (the script has not run) and not a fault. */
    TEST_ASSERT(UITree_RoleNode(tree, &table, role) < 0, "cc() with no child yet is -1");

    first = UITree_CcCreate(tree, parent, parent_uid, UIELEM_RS_TEXT, 4);
    TEST_ASSERT(first >= 0, "cc_create sub 4");
    TEST_ASSERT(UITree_RoleNode(tree, &table, role) == first, "cc() finds the dynamic child");
    /* Asked twice: the memo has to return the same answer, not a different one. */
    TEST_ASSERT(UITree_RoleNode(tree, &table, role) == first, "cc() memo is stable");

    /*
     * The case the whole design turns on. A delete-all and rebuild recycles the
     * uid, so a role that remembered one would now be pointing at whatever was
     * built next. Resolving again has to produce the node that is there NOW.
     */
    UITree_CcDeleteAll(tree, parent);
    TEST_ASSERT(UITree_RoleNode(tree, &table, role) < 0, "the role goes with the deleted child");

    /* Rebuild with a decoy at a different sub id first, so a stale memo or a
     * "first dynamic child" shortcut would answer with the wrong node. */
    UITree_CcCreate(tree, parent, parent_uid, UIELEM_RS_RECT, 1);
    second = UITree_CcCreate(tree, parent, parent_uid, UIELEM_RS_TEXT, 4);
    TEST_ASSERT(second >= 0, "cc_create sub 4 again");
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, role) == second,
        "cc() re-resolves to the rebuilt child, not the recycled uid");

    UITree_RoleTableFree(&table);
    UITree_Free(tree);
}

static void
test_role_cc_type_filter(void)
{
    struct UITreeRoleTable table;
    struct UITree* tree = UITree_New(4);
    int const parent_uid = (162 << 16) | 5;
    int32_t parent, wrong_type, right_type;
    uint16_t role, role_unfiltered;

    memset(&table, 0, sizeof(table));
    TEST_ASSERT(tree != NULL, "UITree_New");

    TEST_ASSERT(
        UITree_RoleCcTypeFromName("text") == UIELEM_RS_TEXT, "cc type name 'text' resolves");
    TEST_ASSERT(
        UITree_RoleCcTypeFromName("model") == UIELEM_RS_MODEL, "cc type name 'model' resolves");
    TEST_ASSERT(UITree_RoleCcTypeFromName("wibble") < 0, "an unknown cc type name is refused");

    parent = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, parent_uid, 0, 0, 100, 100);
    TEST_ASSERT(parent >= 0, "pushed the cc anchor");

    role = declare(&table, "typed_row", matcher_cc_typed(parent_uid, 4, UIELEM_RS_TEXT));
    role_unfiltered = declare(&table, "any_row", matcher_cc(parent_uid, 4));

    /* Sub id 4 built as the WRONG type (a decoy at the same sub id a rebuild
     * could reuse for something else): the type-filtered role must decline,
     * even though the sub id alone would have matched. The unfiltered role
     * -- the existing two-argument cc() grammar, and every matcher any C
     * caller built before this field existed -- still finds it.
     *
     * UITree_CcCreate's `widget_type` is the CS2 iftype number (3 = rect,
     * 4 = text -- @see the switch in UITree_CcCreate, uitree.c), not the
     * UITreeComponentType a rung's cc_type filter names; the two happen to
     * agree for neither value here, which is the point. */
    wrong_type = UITree_CcCreate(tree, parent, parent_uid, 3 /* TORIRS_COMPONENT_RECT */, 4);
    TEST_ASSERT(wrong_type >= 0, "cc_create sub 4 as a rect");
    TEST_ASSERT(UITree_CompType(tree, wrong_type) == UIELEM_RS_RECT, "cc_create built a rect");
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, role) < 0,
        "a type filter refuses a sub id built as the wrong type");
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, role_unfiltered) == wrong_type,
        "the plain two-argument cc() form is unaffected by the type field's default");

    /* Rebuild sub id 4 as the right type: the filtered role now resolves. */
    UITree_CcDeleteAll(tree, parent);
    right_type = UITree_CcCreate(tree, parent, parent_uid, 4 /* TORIRS_COMPONENT_TEXT */, 4);
    TEST_ASSERT(right_type >= 0, "cc_create sub 4 as text");
    TEST_ASSERT(UITree_CompType(tree, right_type) == UIELEM_RS_TEXT, "cc_create built text");
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, role) == right_type,
        "the type filter accepts a sub id rebuilt as the stated type");

    UITree_RoleTableFree(&table);
    UITree_Free(tree);
}

/* derive=<fact> roles: answered by UITreeRoleTable.fallback, never by the
 * (empty) matcher chain, and only for a role UITree_RoleSetDerive named. */
static int32_t
test_derive_fallback(
    struct UITree const* tree,
    struct UITreeRoleTable const* table,
    uint16_t role_id,
    void* user)
{
    char const* fact;
    int argument;
    int32_t* answer = (int32_t*)user;

    (void)tree;
    fact = UITree_RoleDeriveFact(table, role_id, &argument);
    if( !fact )
        return -2; /* not a derive= role: run the matcher chain */
    if( strcmp(fact, "known_fact") == 0 )
        return *answer;
    return -2; /* an unknown fact: also declines, same as no fallback at all */
}

static void
test_role_derive_fallback(void)
{
    struct UITreeRoleTable table;
    struct UITree* tree = UITree_New(4);
    int32_t decoy, answer;
    uint16_t r_derive, r_plain;
    char const* fact;
    int argument;

    memset(&table, 0, sizeof(table));
    TEST_ASSERT(tree != NULL, "UITree_New");

    decoy = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, (900 << 16) | 1, 0, 0, 10, 10);
    TEST_ASSERT(decoy >= 0, "pushed a decoy node");

    r_derive = UITree_RoleIntern(&table, "dialog_continue_like");
    UITree_RoleSetDerive(&table, r_derive, "known_fact", -1);
    /* A chain rung that WOULD match the decoy, to prove the fallback is
     * consulted first and the chain never runs for a derive= role. */
    {
        struct UITreeRoleMatcher m = matcher_id((900 << 16) | 1);
        UITree_RoleAddMatcher(&table, r_derive, &m);
    }

    r_plain = declare(&table, "ordinary_role", matcher_id((900 << 16) | 1));

    table.fallback = test_derive_fallback;
    table.fallback_user = &answer;

    fact = UITree_RoleDeriveFact(&table, r_derive, &argument);
    TEST_ASSERT(fact && strcmp(fact, "known_fact") == 0, "the fact round-trips");
    TEST_ASSERT(argument == -1, "no argument was stated");
    TEST_ASSERT(UITree_RoleDeriveFact(&table, r_plain, &argument) == NULL,
        "a role nobody called UITree_RoleSetDerive on has no fact");

    answer = decoy;
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_derive) == decoy,
        "a derive= role resolves through the fallback");

    answer = -1;
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_derive) < 0,
        "the fallback's own -1 (\"not right now\") is not a fault, and the chain still does not "
        "run -- if it had, this would resolve to the decoy instead");

    /* The ordinary role has no derive= fact, so the SAME installed fallback
     * declines it (-2) and its own matcher chain runs as if there were no
     * fallback at all. */
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_plain) == decoy,
        "a role with no derive= fact falls through the fallback to its own chain");

    UITree_RoleTableFree(&table);
    UITree_Free(tree);
}

/* A fallback's -1 is REMEMBERED: a plugin asks for a tab the frame does not
 * have every frame, and re-deriving "no" read a cache pack and an enum per
 * question (@see UITreeRoleTable.fallback). -3 ("not loaded yet") is not. */
struct FallbackCalls
{
    int32_t answer;
    int calls;
};

static int32_t
test_counting_fallback(
    struct UITree const* tree,
    struct UITreeRoleTable const* table,
    uint16_t role_id,
    void* user)
{
    struct FallbackCalls* calls = (struct FallbackCalls*)user;

    (void)tree;
    (void)table;
    (void)role_id;
    calls->calls++;
    return calls->answer;
}

static void
test_role_fallback_miss_is_remembered(void)
{
    struct UITreeRoleTable table;
    struct UITree* tree = UITree_New(4);
    struct FallbackCalls calls;
    uint16_t role;

    memset(&table, 0, sizeof(table));
    TEST_ASSERT(tree != NULL, "UITree_New");
    (void)UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, (900 << 16) | 1, 0, 0, 10, 10);
    role = declare(&table, "frame_absent_tab", matcher_id((900 << 16) | 7));
    table.fallback = test_counting_fallback;
    table.fallback_user = &calls;

    calls.answer = -1;
    calls.calls = 0;
    for( int i = 0; i < 50; i++ )
        TEST_ASSERT(UITree_RoleNode(tree, &table, role) < 0, "absent is absent");
    TEST_ASSERT(calls.calls == 1, "the fallback's -1 is asked once and then remembered");

    (void)UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, (900 << 16) | 2, 0, 0, 10, 10);
    TEST_ASSERT(UITree_RoleNode(tree, &table, role) < 0, "still absent");
    TEST_ASSERT(calls.calls == 2, "a new id in the tree asks the fallback again");

    role = declare(&table, "frame_unloaded_tab", matcher_id((900 << 16) | 8));
    calls.answer = -3;
    calls.calls = 0;
    for( int i = 0; i < 5; i++ )
        TEST_ASSERT(UITree_RoleNode(tree, &table, role) < 0, "not loaded reads as absent");
    TEST_ASSERT(calls.calls == 5, "-3 is not remembered: the data may land any frame");

    UITree_RoleTableFree(&table);
    UITree_Free(tree);
}

static void
test_role_slot_delegation(void)
{
    struct UITreeRoleTable table;
    struct UITree* tree = UITree_New(4);
    int32_t world;
    uint16_t r_view, r_report;

    memset(&table, 0, sizeof(table));
    TEST_ASSERT(tree != NULL, "UITree_New");

    world = UITree_TestPushXy(tree, -1, UIELEM_BUILTIN_WORLD, -1, 4, 4, 512, 334);
    TEST_ASSERT(world >= 0, "pushed a world node");

    /* A region role and the layout system must never be able to disagree about
     * which node they mean, so the role goes through the layout's own lookup. */
    r_view = declare(&table, "viewport", matcher_slot(UITREE_FRAME_SLOT_VIEWPORT, -1));
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_view) == UITree_FrameSlotNode(tree, UITREE_FRAME_SLOT_VIEWPORT),
        "a slot() role answers exactly what the frame slot answers");

    /* A member this frame does not have is -1, not the region it belongs to. */
    r_report = declare(&table, "report_button", matcher_slot(UITREE_FRAME_SLOT_CHAT_BUTTONS, 3));
    TEST_ASSERT(
        UITree_RoleNode(tree, &table, r_report) < 0,
        "a member role on a frame with no chat buttons is -1");

    UITree_RoleTableFree(&table);
    UITree_Free(tree);
}

static void
test_role_drawn_bounds_follow_scroll_and_drag(void)
{
    struct UITree* tree = UITree_New(4);
    int32_t root;
    int32_t dragged;
    int32_t child;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    TEST_ASSERT(tree != NULL, "UITree_New");
    root = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 700 << 16, 10, 20, 100, 80);
    dragged = UITree_TestPushXy(
        tree, root, UIELEM_RS_RECT, (700 << 16) | 1, 5, 50, 30, 20);
    child = UITree_TestPushXy(
        tree, dragged, UIELEM_RS_RECT, (700 << 16) | 2, 7, 9, 10, 8);
    TEST_ASSERT(root >= 0 && dragged >= 0 && child >= 0, "drawn-bounds fixture");
    UITree_CompRsLayerMut(tree, root)->scroll_height = 200;
    UITree_CompSetScrollY(tree, root, 30);
    UITree_TestResolve(tree);

    TEST_ASSERT(
        UITree_NodeDrawnBounds(tree, child, &x, &y, &w, &h) &&
            x == 22 && y == 49 && w == 10 && h == 8,
        "role geometry subtracts ancestor scroll like native paint");

    UITree_CompSetDragBehavior(tree, dragged, 0);
    UITree_CompSetDragVisualX(tree, dragged, 80);
    UITree_CompSetDragVisualY(tree, dragged, 90);
    UITree_SetComponentDragActive(tree, dragged, 1);
    TEST_ASSERT(
        UITree_NodeDrawnBounds(tree, dragged, &x, &y, &w, &h) &&
            x == 80 && y == 90 && w == 30 && h == 20,
        "an anchored drag source reports its visual box");
    TEST_ASSERT(
        UITree_NodeDrawnBounds(tree, child, &x, &y, &w, &h) &&
            x == 87 && y == 99 && w == 10 && h == 8,
        "ancestor drag translation carries through anchored descendants");

    UITree_Free(tree);
}

void
test_roles(void)
{
    printf("TEST: semantic roles\n");

    test_role_vocabulary();
    test_role_table();
    test_role_resolution();
    test_role_dynamic_rebuild();
    test_role_cc_type_filter();
    test_role_derive_fallback();
    test_role_fallback_miss_is_remembered();
    test_role_slot_delegation();
    test_role_drawn_bounds_follow_scroll_and_drag();
}
