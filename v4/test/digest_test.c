/*
 * The yardstick's own rules: make -C v4 B=yard MODS="compare" test-digest. That its values are v3's
 * is not shown here: the reference (v4/tools/build_v3_reference.sh) compares the two at every tick.
 */
#include "compare/digest.h"
#include "game/rs_player_stats.h"
#include "inv/inv_manager.h"
#include "ui/uitree.h"
#include "varc/varc_manager.h"
#include "varp/varp_manager.h"

#include <stdio.h>
#include <string.h>

static int failed;

#define CHECK(what, ok)                                                                            \
    ((ok) ? (void)0 : (void)(failed++, printf("digest_test: FAILED: %s\n", (what))))

static void
invs(void)
{
    struct InvManager a;
    struct InvManager b;
    int const obj = 4151;
    int const slot = 3;
    int one = 1;

    InvManager_Init(&a);
    InvManager_Init(&b);
    InvManager_EnsureContainer(&a, 93, 28, "");
    InvManager_EnsureContainer(&a, 94, 14, "");
    InvManager_EnsureContainer(&b, 94, 14, "");
    InvManager_EnsureContainer(&b, 93, 28, "");
    CHECK(
        "the order in which inventories came does not count",
        Digest_Invs(&a, NULL) == Digest_Invs(&b, NULL));
    InvManager_ApplyPartial(&a, 93, &slot, &obj, &one, 1);
    CHECK("one slot counts", Digest_Invs(&a, NULL) != Digest_Invs(&b, NULL));
    InvManager_ApplyPartial(&b, 94, &slot, &obj, &one, 1);
    CHECK("which inventory it is in counts", Digest_Invs(&a, NULL) != Digest_Invs(&b, NULL));
    InvManager_Free(&a);
    InvManager_Free(&b);
}

static void
values(void)
{
    static struct VarPType const types[400];
    struct VarPManager varps;
    struct VarCManager varcs;
    struct RS_PlayerStats stats;
    uint64_t before;

    VarPManager_Init(&varps);
    VarPManager_SetVarpTypes(&varps, types, 400);
    VarPManager_SetVarpOptimistic(&varps, 300, 1);
    before = Digest_Varps(&varps, NULL);
    VarPManager_SetVarpOptimistic(&varps, 300, 2);
    CHECK("a varp counts", Digest_Varps(&varps, NULL) != before);
    VarPManager_SetVarpOptimistic(&varps, 300, 1);
    CHECK("and only as it is now", Digest_Varps(&varps, NULL) == before);
    VarPManager_Free(&varps);

    VarCManager_Init(&varcs);
    VarCManager_SetInt(&varcs, 5, 1);
    before = Digest_Cs2(&varcs, NULL);
    VarCManager_SetInt(&varcs, 5, 2);
    CHECK("a varc counts", Digest_Cs2(&varcs, NULL) != before);
    VarCManager_Free(&varcs);

    RS_PlayerStats_Init(&stats);
    before = Digest_Stats(&stats, NULL);
    stats.xp[7]++;
    CHECK("xp counts", Digest_Stats(&stats, NULL) != before);
    stats.xp[7]--;
    stats.last_seen_level[7] = 99;
    CHECK("what the client only notes does not", Digest_Stats(&stats, NULL) == before);
}

/* A component, `before` nodes that a script made in it, and then a node in a node. */
static struct UITree*
interface(int before)
{
    int const id = (161 << 16) | 100;
    struct UITree* tree = UITree_New(16);
    struct UITreeNodeSpec spec;
    int32_t root;
    int32_t box;

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = id;
    root = UITree_Push(tree, -1, &spec);
    for( int i = 0; i < before; i++ )
        UITree_CcCreate(tree, root, id, UIELEM_RS_RECT, 50 + i);
    box = UITree_CcCreate(tree, root, id, UIELEM_RS_LAYER, 1);
    UITree_CcCreate(tree, box, UITree_CompComponentId(tree, box), UIELEM_RS_RECT, 2);
    return tree;
}

static void
ui(void)
{
    struct UITree* a = interface(0);
    struct UITree* b = interface(0);
    struct UITree* c = interface(1);
    uint64_t places_a;
    uint64_t places_b;
    int32_t box;

    CHECK(
        "two equal interfaces",
        Digest_Ui(a, &places_a, NULL) == Digest_Ui(b, &places_b, NULL) && places_a == places_b);
    box = UITree_FindDynamicChildBySubid(b, 0, 1);
    UITree_SetHideAt(b, box, 1);
    CHECK(
        "hidden counts",
        Digest_Ui(a, &places_a, NULL) != Digest_Ui(b, &places_b, NULL) && places_a != places_b);
    /* `a` makes last what `c` made first: the same nodes, but the box has another id. */
    UITree_CcCreate(a, 0, (161 << 16) | 100, UIELEM_RS_RECT, 50);
    CHECK(
        "ids of made nodes count in v3's value",
        Digest_Ui(a, &places_a, NULL) != Digest_Ui(c, &places_b, NULL));
    CHECK("and not in that by places", places_a == places_b);
    UITree_Free(a);
    UITree_Free(b);
    UITree_Free(c);
}

/* An interface of one component, which nobody has opened. */
static struct UITree*
with_shut(int transparency)
{
    struct UITree* const tree = interface(0);
    int32_t const root = UITree_Push(
        tree, -1, &(struct UITreeNodeSpec){ .type = UIELEM_RS_LAYER, .component_id = 90 << 16 });

    UITree_SetMountHiddenAt(tree, root, 1);
    UITree_SetTransparencyAt(tree, root, transparency);
    return tree;
}

/* As a mount does it. */
static void
open_shut(struct UITree* tree)
{
    int32_t const root = UITree_FindByComponentId(tree, 90 << 16);

    UITree_InterfaceParentSet(tree, (161 << 16) | 100, 90, 1);
    UITree_Reparent(tree, root, UITree_FindByComponentId(tree, (161 << 16) | 100));
    UITree_SetMountHiddenAt(tree, root, 0);
}

static void
shut_ui(void)
{
    struct UITree* without = interface(0);
    struct UITree* a = with_shut(0);
    struct UITree* b = with_shut(9);
    uint64_t places;
    uint64_t places_a;
    uint64_t places_b;

    Digest_Ui(without, &places, NULL);
    CHECK(
        "v3's value has one that nobody opened",
        Digest_Ui(a, &places_a, NULL) != Digest_Ui(b, &places_b, NULL));
    CHECK("that by places has it not", places_a == places && places_b == places);
    open_shut(a);
    Digest_Ui(a, &places_a, NULL);
    CHECK("open in one client alone", places_a != places_b);
    open_shut(b);
    Digest_Ui(b, &places_b, NULL);
    CHECK("opened, it shows what was written before", places_a != places_b);
    UITree_SetTransparencyAt(b, UITree_FindByComponentId(b, 90 << 16), 0);
    Digest_Ui(b, &places_b, NULL);
    CHECK("the same in both", places_a == places_b);
    UITree_InterfaceParentSet(b, (161 << 16) | 100, 90, 0);
    Digest_Ui(b, &places_b, NULL);
    CHECK("open, but in another way", places_a != places_b);
    UITree_Free(without);
    UITree_Free(a);
    UITree_Free(b);
}

static void
domains(void)
{
    struct Digest d;

    memset(&d, 0, sizeof(d));
    Digest_SetDomain(&d, DIGEST_STATS, 7);
    CHECK("a domain that was not set is left out", d.has[DIGEST_STATS] && !d.has[DIGEST_NPCS]);
    CHECK(
        "v3's names",
        strcmp(Digest_Name(DIGEST_PLAYER_TABLE), "ptable") == 0 &&
            strcmp(Digest_Name(DIGEST_SCENE), "scene") == 0);
    Digest_PrintLine(&d, 12);
}

int
main(void)
{
    invs();
    values();
    ui();
    shut_ui();
    domains();
    printf("digest_test: %s\n", failed ? "FAILED" : "PASS");
    return failed != 0;
}
