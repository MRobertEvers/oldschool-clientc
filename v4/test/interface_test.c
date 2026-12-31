/*
 * Interface over cache.osrs243: `make -C v4 test-interface`. Every interface of the cache, unpacked
 * and laid out at three window sizes, against v3's own builder of a gameframe
 * (uitree_builder_bake_pack_under_owner); the list of the gameframes against v3's walk over that;
 * and what is open where, as tops and slots change.
 */
#include "compare/digest.h"
#include "configs/configs.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "engine/uitree_builder/uitree_builder.h"
#include "engine/uitree_builder/uitree_builder_bake.h"
#include "engine/uitree_scene_bridge.h"
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "interface/interface.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_scene.h"
#include "ui/uitree_host.h"
#include "ui/uitree_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define COMPONENT(group, child) ((group) << 16 | (child))
#define SPRITE_IDS 1    /* what this test's "Scene" adds to a sprite's number */
#define OTHER_IDS 20000 /* the first one of a font, a model or an animation */

enum
{
    GROUPS_TO_ASK = 1100,
    GROUPS = 994, /* that revision 243 has */
    STRETCH = 161,
    FIXED = 548,
    CHATBOX = 162,
    JOURNAL = 629,
    QUESTS = 399,
    BANK = 12,
    INVENTORY = 149
};

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct Rig
{
    struct PlatformX_IO* px;
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Revision* revision;
    struct CacheReader* cache_reader;
    struct Configs* configs;
    struct CacheProvider* provider;
    /* v3's side */
    struct ToriDraw_Scene* v3_scene;
    struct UITreeSceneBridge bridge;
    int sprite_of[OTHER_IDS]; /* by the id that v3's bridge gave it */
} R;

/* v3's bridge asks its App. */
int
app_tex_trace_enabled(void);
int
app_tex_trace_enabled(void)
{
    return 0;
}

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
serve(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(R.px, door);
}

static IoServer g_serves = serve;

static struct GameHost const k_host = { .now_us = now_us };

/* ---- startup ---- */

struct Startup
{
    struct ToriRS_Task task;
    struct pt pt;
};

static enum ToriRS_TaskStep
startup_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Startup* const self = (struct Startup*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_ReadConfigs(R.cache_reader, R.configs));
    TASK_AWAIT_TASK(self, CreateTask_Dat2ResidentLoad(Configs_Provider(R.configs)));
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_startup = { .step = startup_step, .free = startup_free };

static void
sprite_bound(
    void* user,
    int graphic,
    int scene_id)
{
    CHECK(scene_id > 0);
    CHECK(scene_id < (int)(sizeof(R.sprite_of) / sizeof(R.sprite_of[0])));
    R.sprite_of[scene_id] = graphic;
}

static void
rig_open(void)
{
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    R.scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    R.background = Background_New(R.scheduler, NULL, false);
    R.revision = load_revision(MANIFEST);
    R.cache_reader = CacheReader_New(
        &R.revision->cache,
        RevisionRules_CacheLimits(&R.revision->profile),
        GameCoreScheduler_GetTaskQueue(R.scheduler),
        Background_Workers(R.background));
    R.configs = Configs_New(R.cache_reader->provider);
    task->task.vtable = &k_startup;
    strcpy(task->task.name, "Startup");
    PT_INIT(&task->pt);
    GameCoreScheduler_StartTask(R.scheduler, &task->task);
    do
    {
        run_frame_alone(R.scheduler, R.background, now_us(NULL) + 1000000);
    } while( GameCoreScheduler_CountTasks(R.scheduler) > 0 );
    R.provider = Configs_Provider(R.configs);
    R.v3_scene = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    UITreeSceneBridge_Init(&R.bridge, R.v3_scene, R.provider);
    UITreeSceneBridge_SetSpriteFiller(&R.bridge, sprite_bound, NULL);
}

static void
rig_close(void)
{
    GameCoreScheduler_FreeTasks(R.scheduler);
    Background_Free(R.background);
    R.background = NULL;
    UITreeSceneBridge_Free(&R.bridge);
    ToriDraw_SceneFree(R.v3_scene);
    Configs_Free(R.configs);
    CacheReader_Free(R.cache_reader);
    Revision_Free(R.revision);
    GameCoreScheduler_Free(R.scheduler);
    free_queue();
}

/* ---- ours ---- */

static struct ToriRS_ComponentPack const*
find(int group)
{
    return CacheProvider_ComponentPackRequire(R.provider, group);
}

/* The number of a font, a model or an animation: they are counted as they come. */
static int
number_of(
    enum InterfaceAssetKind what,
    int name)
{
    static int numbers[4][100000];
    static int count;

    CHECK(name >= 0);
    CHECK(name < 100000);
    if( !numbers[what][name] )
        numbers[what][name] = OTHER_IDS + count++;
    return numbers[what][name];
}

/* What GameCore does. */
static void
answer_all(struct Interface* ui)
{
    struct InterfaceRequest asked;

    while( Interface_TakeRequest(ui, &asked) )
        if( asked.kind == INTERFACE_LOAD_COMPONENTS )
            Interface_SetComponents(ui, &asked, find(asked.group));
        else if( asked.kind == INTERFACE_LOCK_ASSET && asked.asset_kind == INTERFACE_SPRITE )
            (void)Interface_SetAsset(ui, &asked, SPRITE_IDS + asked.name, true);
        else if( asked.kind == INTERFACE_LOCK_ASSET )
            (void)Interface_SetAsset(ui, &asked, number_of(asked.asset_kind, asked.name), true);
}

static bool
unpack(
    struct Interface* ui,
    int group)
{
    if( !Interface_IsUnpacked(ui, group) )
        Interface_StartUnpacking(ui, group);
    answer_all(ui);
    return Interface_IsUnpacked(ui, group);
}

static struct UITreeEmitBuffer*
list_ours(
    struct Interface* ui,
    struct UITreeHost* host,
    bool* made)
{
    enum InterfaceListChange change;
    struct UITreeEmitBuffer* list;

    Interface_PrepareList(ui);
    answer_all(ui);
    list = Interface_BuildDrawList(ui, host, -1, &change);
    *made = change == INTERFACE_LIST_NEW;
    return list;
}

static void
open_ours(
    struct Interface* ui,
    int slot,
    int group,
    int type,
    struct InterfaceClosed* closed)
{
    *closed = (struct InterfaceClosed){ .count = 0 };
    CHECK(unpack(ui, group));
    Interface_Open(ui, slot, group, type, closed);
    Interface_UpdateLayout(ui);
}

/* ---- v3's ---- */

struct V3
{
    struct UITree* tree;
    struct UITreeBuilder builder;
    struct InvManager invs;
};

static void
v3_open(
    struct V3* v3,
    int group)
{
    int32_t place;

    memset(v3, 0, sizeof(*v3));
    v3->tree = UITree_New(256);
    InvManager_Init(&v3->invs);
    UITreeBuilder_InitCS1(
        &v3->builder,
        R.provider,
        v3->tree,
        &v3->invs,
        R.revision->manifest.revconfig_ui,
        R.revision->manifest.revconfig_cache);
    v3->builder.bridge = &R.bridge;
    place = UITree_Push(
        v3->tree,
        -1,
        &(struct UITreeNodeSpec){ .type = UIELEM_RS_LAYER,
                                  .component_id = -1,
                                  .has_position = 1,
                                  .position = { .kind = UIPOS_XY } });
    uitree_builder_bake_pack_under_owner(v3->tree, &v3->builder, find(group), place, -1);
}

static void
v3_layout(struct V3* v3)
{
    UITree_LayoutInvalidate(v3->tree);
    UITree_LayoutResolve(v3->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
}

static void
v3_close(struct V3* v3)
{
    UITreeBuilder_Free(&v3->builder);
    InvManager_Free(&v3->invs);
    UITree_Free(v3->tree);
}

/* ---- the same? ---- */

/* 0: not one. */
static int
v3_graphic(int scene_id)
{
    return scene_id <= 0 ? 0 : SPRITE_IDS + R.sprite_of[scene_id];
}

static int
none_is_0(int scene_id)
{
    return scene_id < 0 ? 0 : scene_id;
}

static void
check_node(
    struct UITree* a,
    struct UITree* b,
    int component)
{
    int32_t const i = UITree_FindByComponentId(a, component);
    int32_t const k = UITree_FindByComponentId(b, component);
    int box[2][4];

    CHECK(i >= 0);
    CHECK(k >= 0);
#define SAME(what) CHECK(what(a, i) == what(b, k))
    SAME(UITree_CompType);
    SAME(UITree_CompHide);
    SAME(UITree_CompMountHidden);
    SAME(UITree_CompIf3);
    SAME(UITree_CompClientCode);
    SAME(UITree_CompButtonType);
    SAME(UITree_CompClickMask);
    SAME(UITree_CompTrans);
    SAME(UITree_CompColour);
#undef SAME
    UITree_LayoutGetBounds(a, i, &box[0][0], &box[0][1], &box[0][2], &box[0][3]);
    UITree_LayoutGetBounds(b, k, &box[1][0], &box[1][1], &box[1][2], &box[1][3]);
    if( memcmp(box[0], box[1], sizeof(box[0])) != 0 )
    {
        printf(
            "FAIL %d:%d is at %d,%d %dx%d, in v3 at %d,%d %dx%d\n",
            component >> 16,
            component & 0xffff,
            box[0][0],
            box[0][1],
            box[0][2],
            box[0][3],
            box[1][0],
            box[1][1],
            box[1][2],
            box[1][3]);
        exit(1);
    }
    if( UITree_CompType(a, i) == UIELEM_RS_GRAPHIC )
    {
        CHECK(
            none_is_0(UITree_CompRsGraphic(a, i)->scene_id) ==
            v3_graphic(UITree_CompRsGraphic(b, k)->scene_id));
        CHECK(
            none_is_0(UITree_CompRsGraphic(a, i)->scene_id_active) ==
            v3_graphic(UITree_CompRsGraphic(b, k)->scene_id_active));
    }
}

static int const k_sizes[3][2] = {
    { 765,  503  },
    { 1280, 720  },
    { 2560, 1440 }
};

static void
test_every_interface(void)
{
    struct Interface* const ui = Interface_New(k_sizes[0][0], k_sizes[0][1]);
    struct UITree* const tree = Interface_GetTree(ui);
    uint64_t longest = 0;
    int longest_group = 0;
    int groups = 0;
    int components = 0;
    struct InterfaceResized resized;

    for( int group = 1; group < GROUPS_TO_ASK; group++ )
    {
        struct ToriRS_ComponentPack const* const file = find(group);
        struct InterfaceClosed closed;
        struct V3 v3;
        uint64_t began;
        uint64_t us;
        uint64_t places[2];
        uint64_t digest;

        if( !file )
        {
            CHECK(!unpack(ui, group));
            continue;
        }
        if( file->component_count == 0 )
            continue;
        began = now_us(NULL);
        open_ours(ui, -1, group, 0, &closed);
        us = now_us(NULL) - began;
        if( us > longest )
        {
            longest = us;
            longest_group = group;
        }
        CHECK(Interface_TopGroup(ui) == group);
        CHECK(closed.count == (groups > 0));
        v3_open(&v3, group);
        for( int size = 0; size < 3; size++ )
        {
            Interface_SetCanvasSize(ui, k_sizes[size][0], k_sizes[size][1], &resized);
            CHECK(resized.count == 0); /* no script ran */
            UITree_LayoutSetRootSize(k_sizes[size][0], k_sizes[size][1]);
            v3_layout(&v3);
            for( int i = 0; i < file->component_count; i++ )
                check_node(tree, v3.tree, file->components[i].id);
            components += file->component_count;
        }
        /* All that the server and scripts can set, and how many there are. */
        digest = Digest_Ui(tree, &places[0], NULL);
        CHECK(digest == Digest_Ui(v3.tree, &places[1], NULL));
        CHECK(digest != 0);
        v3_close(&v3);
        groups++;
        Interface_SetCanvasSize(ui, k_sizes[0][0], k_sizes[0][1], &resized);
    }
    printf(
        "interface: %d interfaces, %d components at 3 sizes, are as v3 has them; the longest to "
        "open: %d, %.2f ms\n",
        groups,
        components / 3,
        longest_group,
        (double)longest / 1000.0);
    CHECK(groups >= GROUPS - 8);
    Interface_Free(ui);
}

/* ---- the list ---- */

static int
answer(
    void* user,
    struct UITreeHostRequest* request)
{
    if( request->kind == UITREE_HOST_GET_MINIMAP_STATE ||
        request->kind == UITREE_HOST_GET_STATIC_SPRITE_SCENE ||
        request->kind == UITREE_HOST_GET_SCROLLBAR_SCENE ||
        request->kind == UITREE_HOST_GET_TITLE_SCREEN )
        return -1;
    if( request->kind == UITREE_HOST_GET_IF_EVENTS && user )
        return (int)Interface_GetEvents(user, request->u.get_if_events.com_id);
    return 0;
}

static void
check_list(
    struct UITreeEmitBuffer const* a,
    struct UITreeEmitBuffer const* b)
{
    CHECK(a->count == b->count);
    for( int i = 0; i < a->count; i++ )
    {
        struct UITreeEmitDesc const* const x = &a->cmds[i];
        struct UITreeEmitDesc const* const y = &b->cmds[i];
        char const* const text = UITree_EmitDescText(&a->text, x);
        char const* const other = UITree_EmitDescText(&b->text, y);

#define SAME(field) CHECK(x->field == y->field)
        SAME(kind);
        SAME(component_id);
        SAME(x);
        SAME(y);
        SAME(w);
        SAME(h);
        SAME(clip.x);
        SAME(clip.y);
        SAME(clip.w);
        SAME(clip.h);
        CHECK(x->kind != UITREE_EMIT_TEXT || x->font_id == number_of(INTERFACE_FONT, y->font_id));
        SAME(color);
        SAME(filled);
        SAME(trans);
        SAME(atlas_index);
        SAME(tiled);
        SAME(outline);
        SAME(model_id);
        SAME(text_center);
        SAME(text_y_align);
        SAME(line_width);
#undef SAME
        CHECK(none_is_0(x->scene_id) == v3_graphic(y->scene_id));
        CHECK(!text == !other);
        CHECK(!text || strcmp(text, other) == 0);
    }
}

static void
test_list(void)
{
    static int const k_tops[] = { STRETCH, 164, 165, FIXED, 601, BANK, 320, 122 };
    struct Interface* const ui = Interface_New(1280, 720);
    struct UITreeHost host;
    int longest = 0;

    UITree_HostInit(&host);
    host.request = answer;
    host.user = ui;
    for( int i = 0; i < (int)(sizeof(k_tops) / sizeof(k_tops[0])); i++ )
    {
        struct UITreeHost v3_host;
        struct UITreeEmitBuffer v3_list;
        struct UITreeEmitBuffer const* list;
        struct InterfaceClosed closed;
        struct V3 v3;
        bool made;

        UITree_HostInit(&v3_host);
        v3_host.request = answer;
        UITree_EmitBufferInit(&v3_list);
        open_ours(ui, -1, k_tops[i], 0, &closed);
        v3_open(&v3, k_tops[i]);
        v3_layout(&v3);
        UITree_EmitWalk(v3.tree, &v3_host, &v3_list, -1);
        list = list_ours(ui, &host, &made);
        CHECK(made);
        check_list(list, &v3_list);
        longest = list->count > longest ? list->count : longest;

        /* Nothing was changed: the same one. Something was: another. An answer was: another. */
        (void)list_ours(ui, &host, &made);
        CHECK(!made);
        (void)UITree_SetHideAt(
            Interface_GetTree(ui),
            UITree_FindByComponentId(Interface_GetTree(ui), COMPONENT(k_tops[i], 0)),
            1);
        (void)list_ours(ui, &host, &made);
        CHECK(made);
        (void)list_ours(ui, &host, &made);
        CHECK(!made);
        UITree_EmitBufferFree(&v3_list);
        v3_close(&v3);
    }
    printf("interface: the list of 8 interfaces is v3's; the longest has %d entries\n", longest);
    CHECK(longest > 20);
    Interface_Free(ui);
}

/* ---- what is open, and where ---- */

static bool
is_under(
    struct Interface* ui,
    int group,
    int slot)
{
    struct UITree* const tree = Interface_GetTree(ui);

    return UITree_CompParent(tree, UITree_FindByComponentId(tree, COMPONENT(group, 0))) ==
           UITree_FindByComponentId(tree, slot);
}

static bool
is_seen(
    struct Interface* ui,
    int group)
{
    struct UITree* const tree = Interface_GetTree(ui);
    int32_t const node = UITree_FindByComponentId(tree, COMPONENT(group, 0));

    return node >= 0 && !UITree_NodeOrAncestorDisplayHidden(tree, node);
}

static bool
has(
    struct InterfaceClosed const* closed,
    int group)
{
    for( int i = 0; i < closed->count; i++ )
        if( closed->groups[i] == group )
            return true;
    return false;
}

static void
test_open(void)
{
    struct Interface* const ui = Interface_New(765, 503);
    struct UITree* const tree = Interface_GetTree(ui);
    int const text = COMPONENT(QUESTS, 1);
    int const journal_slot = COMPONENT(STRETCH, 78);
    int const quests_slot = COMPONENT(JOURNAL, 43);
    int const chat_slot = COMPONENT(STRETCH, 96);
    struct InterfaceClosed closed;
    struct InterfaceResized resized;
    uint32_t nodes;

    /* Named before it is open: unpacked, unseen, and it keeps what was written. */
    CHECK(unpack(ui, QUESTS));
    CHECK(!is_seen(ui, QUESTS));
    (void)UITree_SetTransparencyAt(tree, UITree_FindByComponentId(tree, text), 77);
    open_ours(ui, -1, STRETCH, 0, &closed);
    CHECK(closed.count == 0);
    open_ours(ui, journal_slot, JOURNAL, 1, &closed);
    open_ours(ui, quests_slot, QUESTS, 1, &closed);
    CHECK(UITree_CompTrans(tree, UITree_FindByComponentId(tree, text)) == 77);
    CHECK(is_under(ui, QUESTS, quests_slot));
    CHECK(Interface_GroupInSlot(ui, journal_slot) == JOURNAL);

    /* The server's events: of a component that is open, and gone with it. */
    Interface_SetEvents(ui, text, -1, -1, 2);
    CHECK(Interface_GetEvents(ui, text) == 2);

    /* Another top: they stay, unseen, with all that they have; and are moved to where they belong
     * there. */
    open_ours(ui, -1, FIXED, 0, &closed);
    CHECK(closed.count == 1 && has(&closed, STRETCH));
    CHECK(Interface_GroupInSlot(ui, journal_slot) == JOURNAL);
    CHECK(!is_seen(ui, JOURNAL));
    CHECK(is_under(ui, QUESTS, quests_slot));
    CHECK(Interface_MoveToSlot(ui, journal_slot, COMPONENT(FIXED, 66), &closed, &resized));
    CHECK(closed.count == 1); /* as it was: nothing went */
    CHECK(is_under(ui, JOURNAL, COMPONENT(FIXED, 66)));
    CHECK(Interface_GroupInSlot(ui, journal_slot) == -1);
    CHECK(UITree_CompTrans(tree, UITree_FindByComponentId(tree, text)) == 77);
    CHECK(Interface_GetEvents(ui, text) == 2);

    /* One that nobody moves is back with its own top. */
    CHECK(Interface_MoveToSlot(ui, COMPONENT(FIXED, 66), journal_slot, &closed, &resized));
    CHECK(!is_seen(ui, JOURNAL));
    open_ours(ui, -1, STRETCH, 0, &closed);
    CHECK(is_under(ui, JOURNAL, journal_slot));
    CHECK(!UITree_CompMountHidden(tree, UITree_FindByComponentId(tree, COMPONENT(JOURNAL, 0))));

    /* The same into its slot again keeps its nodes, but not its events. */
    open_ours(ui, quests_slot, QUESTS, 1, &closed);
    CHECK(closed.count == 0);
    CHECK(Interface_GetEvents(ui, text) == 0);
    CHECK(UITree_CompTrans(tree, UITree_FindByComponentId(tree, text)) == 77);

    /* An empty slot that is moved empties the other. */
    open_ours(ui, chat_slot, CHATBOX, 1, &closed);
    closed.count = 0;
    CHECK(Interface_MoveToSlot(ui, COMPONENT(STRETCH, 97), chat_slot, &closed, &resized));
    CHECK(closed.count == 1 && has(&closed, CHATBOX));
    CHECK(!Interface_MoveToSlot(ui, COMPONENT(STRETCH, 97), chat_slot, &closed, &resized));

    /* Closed, with what is open in it. Then nothing of either is left. */
    closed.count = 0;
    CHECK(Interface_Close(ui, journal_slot, &closed));
    CHECK(closed.count == 2 && has(&closed, JOURNAL) && has(&closed, QUESTS));
    CHECK(!UITree_GroupPresent(tree, JOURNAL));
    CHECK(!UITree_GroupPresent(tree, QUESTS));
    CHECK(!Interface_Close(ui, journal_slot, &closed));
    CHECK(tree->interface_parent_count == 0);

    /* Over and over: no node is lost. */
    nodes = tree->component_count;
    for( int i = 0; i < 200; i++ )
    {
        open_ours(ui, journal_slot, JOURNAL, 1, &closed);
        open_ours(ui, quests_slot, QUESTS, 1, &closed);
        CHECK(Interface_Close(ui, journal_slot, &closed));
    }
    CHECK(tree->component_count <= nodes + 1);

    /* More than v3's table can hold, all in slots that are not there: the first ones are closed. */
    Interface_Clear(ui);
    CHECK(Interface_TopGroup(ui) == -1);
    for( int group = 200, open = 0; open < UITREE_INTERFACE_PARENT_MAX + 3; group++ )
        if( find(group) )
        {
            open_ours(ui, COMPONENT(1000, open), group, 1, &closed);
            CHECK(closed.count == (open < UITREE_INTERFACE_PARENT_MAX ? 0 : 1));
            open++;
        }
    Interface_Free(ui);
    printf("interface: tops, slots and events: right\n");
}

/* ---- how long ---- */

static void
test_quick(void)
{
    struct Interface* const ui = Interface_New(1920, 1080);
    int const slot = COMPONENT(STRETCH, 16);
    struct UITreeHost host;
    struct InterfaceClosed closed;
    uint64_t opening = 0;
    uint64_t layout = 0;
    uint64_t walk = 0;
    struct InterfaceResized resized;
    bool made;

    UITree_HostInit(&host);
    host.request = answer;
    host.user = ui;
    open_ours(ui, -1, STRETCH, 0, &closed);
    for( int i = 0; i < 50; i++ )
    {
        uint64_t began = now_us(NULL);

        open_ours(ui, slot, BANK, 0, &closed);
        opening += now_us(NULL) - began;
        began = now_us(NULL);
        Interface_SetCanvasSize(ui, 1920 - i % 2, 1080, &resized);
        layout += now_us(NULL) - began;
        UITree_HostInputsChanged(&host, UITREE_HOST_INPUT_ALL);
        (void)UITree_SetTransparencyAt(
            Interface_GetTree(ui), UITree_FindByComponentId(Interface_GetTree(ui), slot), i + 1);
        began = now_us(NULL);
        (void)list_ours(ui, &host, &made);
        walk += now_us(NULL) - began;
        CHECK(Interface_Close(ui, slot, &closed));
    }
    printf(
        "interface: the bank opens in %.0f us, all is laid out in %.0f us, its list is made in "
        "%.0f us\n",
        (double)opening / 50,
        (double)layout / 50,
        (double)walk / 50);
    Interface_Free(ui);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("interface: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    R.px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(R.px, disk);
    rig_open();
    test_every_interface();
    test_list();
    test_open();
    test_quick();
    rig_close();
    PlatformX_IO_Free(R.px);
    printf("interface: PASS\n");
    return 0;
}
