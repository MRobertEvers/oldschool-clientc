/*
 * Client triggers: the clientscripts the cache binds to an npc or loc coming
 * into view.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "torirs_env.h"

/*
 * ---------------------------------------------------------------------------
 * Client triggers (game/rs_client_trigger.h).
 * ---------------------------------------------------------------------------
 *
 * The scripts the cache expects the CLIENT to find and run: one per npc type
 * (or category) when it walks on screen, one per loc type when the scene
 * builder places it. Nothing calls them; they are addressed by the hash of a
 * group name, and until now this client had no way to reach a single one.
 */

/*
 * The subject, carried by its script.
 *
 * RS_CS2_RunScript does not run a script -- it queues one, because a script
 * may have to be read off disk first. So writing the active-subject register
 * beside the queue call is writing it for whichever npc happens to be last:
 * one region load queues twenty-six copies of the global npc-add script, they
 * all run during the same settle, and every one of them sees npc twenty-six.
 * Measured before the fix: all twenty-six npcs shared one overlay pair,
 * indices 0 and 1.
 *
 * So the write is the script's own: the script task carries a copy of its
 * subject and writes the register at its first step
 * (RS_CS2_RunScriptAsSubject, Task_CS2Run_SetSubject). It was a one-shot task
 * of its own queued in front of the script, which no cancel or query could
 * find and which relied on the queue's order to stay in front.
 */

/* Private to this unit, declared up front so definition order is free. */
static void
app_client_trigger_queue(
    struct App* app,
    struct RS_ClientOpContext const* ctx,
    int script_id);
static int
app_client_trigger_lookup_script(
    void* user,
    int name_hash);
static int
app_client_trigger_script(
    struct App* app,
    int trigger,
    int subject,
    int category);
static void
app_client_trigger_debug(
    char const* what,
    int trigger,
    int subject,
    int category,
    int script_id);
static void
app_client_trigger_debug_coord(
    char const* what,
    int trigger,
    int subject,
    int coord);
static void
app_client_trigger_npc(
    struct App* app,
    struct WorldEntity_NPC* npc,
    int trigger);
static void
app_client_trigger_loc_fire(
    struct App* app,
    struct World* world,
    struct WorldEntity_Scenery* loc,
    int trigger,
    int category,
    int script_id);

static void
app_client_trigger_queue(
    struct App* app,
    struct RS_ClientOpContext const* ctx,
    int script_id)
{
    assert(app);
    assert(ctx);
    /* What the trigger scripts (and the plugin overlays they make) are told
     * about their subject: the rebuild-window rig's `triggers` digest. */
    app_rebuild_rig_note_trigger(ctx->kind, ctx->type, ctx->coord, script_id);
    RS_CS2_RunScriptAsSubject(&app->host, script_id, ctx);
}

/* RS_ClientTriggerScriptLookupFn over the cache provider. */
static int
app_client_trigger_lookup_script(
    void* user,
    int name_hash)
{
    return CacheProvider_ClientScriptIdByNameHash((struct CacheProvider*)user, name_hash);
}

/** The clientscript bound to `trigger` for this subject, or -1. Narrowest form
 *  first, exactly as `ClientScript::Get` walks them. */
static int
app_client_trigger_script(
    struct App* app,
    int trigger,
    int subject,
    int category)
{
    assert(app);

    /* "Is there a cache yet" is this caller's question. */
    if( !app->provider )
        return -1;
    return RS_ClientTriggerScriptFor(
        trigger, subject, category, app_client_trigger_lookup_script, app->provider);
}

static void
app_client_trigger_debug(
    char const* what,
    int trigger,
    int subject,
    int category,
    int script_id)
{
    if( !torirs_env_trigger_debug() )
        return;
    TORIRS_LOG(
        "trigger: %s %d (subject=%d category=%d) -> script %d\n",
        what,
        trigger,
        subject,
        category,
        script_id);
}

/** The same line with the subject's coord, for the ops that compare against a
 *  server-published one. Split out because most triggers have no coord to
 *  print and the extra field would be -1 noise on every npc. */
static void
app_client_trigger_debug_coord(
    char const* what,
    int trigger,
    int subject,
    int coord)
{
    if( !torirs_env_trigger_debug() )
        return;
    TORIRS_LOG("trigger: %s %d subject=%d coord=%d\n", what, trigger, subject, coord);
}

/** Fire an npc trigger with the npc as the active subject. */
static void
app_client_trigger_npc(
    struct App* app,
    struct WorldEntity_NPC* npc,
    int trigger)
{
    struct ToriRS_Npctype* type;
    struct RS_ClientOpContext ctx;
    int script_id;

    assert(app);
    assert(npc);

    if( !app->world )
        return;
    type = CacheProvider_NpctypeGet(app->provider, npc->npc_id);
    script_id = app_client_trigger_script(app, trigger, npc->npc_id, type ? type->category : 0);
    app_client_trigger_debug("npc", trigger, npc->npc_id, type ? type->category : 0, script_id);
    if( script_id < 0 )
        return;

    memset(&ctx, 0, sizeof(ctx));
    ctx.kind = RS_CLIENTOP_NPC;
    ctx.layer = -1;
    ctx.uid = npc->server_slot;
    ctx.type = npc->npc_id;
    ctx.coord = RS_CLIENTOP_COORD(
        npc->grid_position.level,
        app->world->_base_tile_x + npc->grid_position.x,
        app->world->_base_tile_z + npc->grid_position.z);
    /* Parked off the old scene in a background rebuild's window: it stands
     * on its absolute tile, the one the reference (its scene already
     * rebuilt) names. */
    if( npc->view_placement.parked && npc->view_placement.has_abs )
        ctx.coord = RS_CLIENTOP_COORD(
            npc->grid_position.level, npc->view_placement.abs_x, npc->view_placement.abs_z);
    snprintf(ctx.name, sizeof(ctx.name), "%s", npc->labels->name);
    /*
     * The ACTIVE register, not a client-op dispatch context.
     *
     * A dispatch is gated on the script id that was named for it, which is
     * right for a right-click row and wrong here: a trigger script calls procs
     * and installs hooks that read the subject back later, and the reference
     * models exactly that with a register that simply stands until something
     * else writes it. See rs_clientop.h.
     */
    app_client_trigger_queue(app, &ctx, script_id);
}

/** Fire a loc trigger with the loc as the active subject. */
void
app_client_trigger_loc(
    struct App* app,
    struct World* world,
    struct WorldEntity_Scenery* loc,
    int trigger)
{
    struct ToriRS_Location* type;

    assert(app);
    assert(world);
    assert(loc);

    type = CacheProvider_LocationGet(app->provider, loc->loc_id);
    app_client_trigger_loc_fire(app, world, loc, trigger, type ? type->category : 0,
        app_client_trigger_script(app, trigger, loc->loc_id, type ? type->category : 0));
}

/* The trigger for `loc`, a loc of `world`, once its script is known (-1:
 * none). Its coord is in that world's own tiles: a deck's loc is named where
 * the deck's scene has it, not against the root's base. */
static void
app_client_trigger_loc_fire(
    struct App* app,
    struct World* world,
    struct WorldEntity_Scenery* loc,
    int trigger,
    int category,
    int script_id)
{
    struct RS_ClientOpContext ctx;

    assert(app);
    assert(world);
    assert(loc);
    app_client_trigger_debug("loc", trigger, loc->loc_id, category, script_id);
    if( script_id < 0 )
        return;

    memset(&ctx, 0, sizeof(ctx));
    ctx.kind = RS_CLIENTOP_LOC;
    ctx.uid = -1;
    ctx.type = loc->loc_id;
    ctx.coord = RS_CLIENTOP_COORD(
        loc->grid_position.level,
        world->_base_tile_x + loc->grid_position.x,
        world->_base_tile_z + loc->grid_position.z);
    ctx.layer = World_LocShapeToLayer(loc->shape);
    snprintf(ctx.name, sizeof(ctx.name), "%s", loc->info->name);
    app_client_trigger_debug_coord("loc", trigger, loc->loc_id, ctx.coord);
    app_client_trigger_queue(app, &ctx, script_id);
}

/**
 * The npc's NPC_ADD trigger, from the entity-sync path.
 *
 * Not from the spawn helper, which is where it started: `server_slot` is
 * written by the caller AFTER the helper returns, so the trigger read -1 for
 * every npc, every overlay keyed on the same absent subject, and the per-frame
 * anchor pass reaped them all a frame later. From here the npc is finished.
 */
void
App_ClientTriggerNpcAdd(
    struct App* app,
    int npc_pool_index)
{
    struct WorldEntity_NPC* npc;

    assert(app);

    if( !app->world )
        return;
    npc = World_EntityPoolGet(&app->world->entities.npc, npc_pool_index);
    if( npc )
        app_client_trigger_npc(app, npc, RS_TRIGGER_NPC_ADD);
}

/*
 * The LOC_ADD pass's type memo: the script a loc's trigger runs is a function
 * of its type alone, and a region's few thousand locs are a few hundred
 * types: each type is resolved once (three name-hash lookups and a type
 * fetch) and remembered for the pass.
 */
enum
{
    APP_TRIGGER_MEMO_CAP = 4096
};

struct AppTriggerMemo
{
    int loc_id_plus1;
    int category;
    int script_id;
};

/* The memo's slot for `loc_id`, resolved on its first asking; NULL when the
 * memo is full (no region has this many types: the caller resolves it). */
static struct AppTriggerMemo*
app_client_trigger_memo(
    struct App* app,
    struct AppTriggerMemo* memo,
    int loc_id)
{
    unsigned slot = ((unsigned)loc_id * 2654435761u) & (APP_TRIGGER_MEMO_CAP - 1);
    int probes = 0;

    while( memo[slot].loc_id_plus1 != 0 && memo[slot].loc_id_plus1 != loc_id + 1 && probes < APP_TRIGGER_MEMO_CAP )
    {
        slot = (slot + 1u) & (APP_TRIGGER_MEMO_CAP - 1);
        probes++;
    }
    if( probes >= APP_TRIGGER_MEMO_CAP )
        return NULL;
    if( memo[slot].loc_id_plus1 == 0 )
    {
        struct ToriRS_Location* type = CacheProvider_LocationGet(app->provider, loc_id);
        memo[slot].loc_id_plus1 = loc_id + 1;
        memo[slot].category = type ? type->category : 0;
        memo[slot].script_id = app_client_trigger_script(app, RS_TRIGGER_LOC_ADD, loc_id, memo[slot].category);
    }
    return &memo[slot];
}

/*
 * A STAGED SCENE'S LOC_ADDs, resolved before its swap
 * (App_ClientTriggersPrepare): which of its locs have a LOC_ADD script, in
 * pool order, with the script and the category. A rebuild's commit fired the
 * pass over all ~15,000 locs, and resolving their types was 2.3 ms of the
 * commit frame on a desktop (WebGL2, 2026-12-14); the swap's wait frames do
 * it now, APP_TRIGGER_PREPARE_LOCS locs a frame, and the commit fires the few
 * that have a script. The staged pool is whole and nothing writes it before
 * the swap; World_SwapScene moves it whole, in its order, so the list names
 * the same entities after the swap (its node table is the same block).
 */
#define APP_TRIGGER_PREPARE_LOCS 4096

struct AppTriggerStaged
{
    /* The job whose staged pool this is (its start, t_begin_us), and that pool's node
     * table and live count; `armed` once its commit swapped it in whole. */
    uint64_t job;
    void const* nodes;
    int active;
    int armed;
    /* Where the walk is (the next pool index; WORLD_ENTITY_NIL: done). */
    int cursor;
    int started;
    struct AppTriggerMemo memo[APP_TRIGGER_MEMO_CAP];
    /* The locs with a script, in pool order. */
    int* index;
    int* category;
    int* script;
    int count;
    int cap;
};

static struct AppTriggerStaged g_app_trigger_staged;

static void
app_client_trigger_staged_reset(struct AppTriggerStaged* st)
{
    st->job = 0;
    st->nodes = NULL;
    st->active = 0;
    st->armed = 0;
    st->cursor = WORLD_ENTITY_NIL;
    st->started = 0;
    st->count = 0;
    memset(st->memo, 0, sizeof(st->memo));
}

void
App_ClientTriggersPrepare(
    struct App* app,
    struct World* staged,
    uint64_t job)
{
    struct AppTriggerStaged* st = &g_app_trigger_staged;
    struct World_EntityPool* pool;
    int n = 0;

    assert(app);
    assert(staged);
    if( !app->provider || torirs_env_trigger_debug() )
        return;
    pool = &staged->entities.scenery;
    if( !st->started || st->job != job || st->nodes != pool->nodes || st->active != pool->active_count )
    {
        app_client_trigger_staged_reset(st);
        st->job = job;
        st->nodes = pool->nodes;
        st->active = pool->active_count;
        st->cursor = World_EntityPoolHead(pool);
        st->started = 1;
    }
    for( ; st->cursor != WORLD_ENTITY_NIL && n < APP_TRIGGER_PREPARE_LOCS;
         st->cursor = World_EntityPoolNext(pool, st->cursor), n++ )
    {
        struct WorldEntity_Scenery* loc = World_EntityPoolAt(pool, st->cursor);
        struct AppTriggerMemo const* m = app_client_trigger_memo(app, st->memo, loc->loc_id);
        struct AppTriggerMemo direct;

        if( !m )
        {
            struct ToriRS_Location* type = CacheProvider_LocationGet(app->provider, loc->loc_id);
            direct.category = type ? type->category : 0;
            direct.script_id = app_client_trigger_script(app, RS_TRIGGER_LOC_ADD, loc->loc_id, direct.category);
            m = &direct;
        }
        if( m->script_id < 0 )
            continue;
        if( st->count == st->cap )
        {
            int const cap = st->cap ? st->cap * 2 : 256;
            st->index = ToriMem_Realloc(ToriMem_Scene(), st->index, (size_t)cap * sizeof(*st->index));
            assert(st->index);
            st->category = ToriMem_Realloc(ToriMem_Scene(), st->category, (size_t)cap * sizeof(*st->category));
            assert(st->category);
            st->script = ToriMem_Realloc(ToriMem_Scene(), st->script, (size_t)cap * sizeof(*st->script));
            assert(st->script);
            st->cap = cap;
        }
        st->index[st->count] = st->cursor;
        st->category[st->count] = m->category;
        st->script[st->count] = m->script_id;
        st->count++;
    }
}

void
App_ClientTriggersSwapped(uint64_t job)
{
    struct AppTriggerStaged* st = &g_app_trigger_staged;

    st->armed = st->started && st->job == job && st->cursor == WORLD_ENTITY_NIL;
    if( !st->armed )
        app_client_trigger_staged_reset(st);
}

/**
 * Fire LOC_ADD for every loc in the freshly built scene.
 *
 * Once per world build rather than per frame: scenery only changes when the
 * scene is rebuilt or a zone packet mutates one loc, so a per-frame
 * reconciliation would walk tens of thousands of entries to find nothing.
 *
 * The reference fires this from `Client::OnLoadLocation`, one loc at a time as
 * the builder places it. This client's builder does not have a seam there, and
 * the observable difference is only WHEN inside one build the script runs --
 * every loc in the scene still gets exactly one. A staged scene's were
 * resolved before its swap (App_ClientTriggersPrepare): only the locs with a
 * script are visited, in the same pool order.
 */
void
app_client_triggers_world_loaded(
    struct App* app,
    struct World* world)
{
    struct AppTriggerStaged* st = &g_app_trigger_staged;
    struct World_EntityPool* pool;
    struct AppTriggerMemo* memo;

    assert(app);
    assert(world);

    if( !app->provider )
        return;
    pool = &world->entities.scenery;
    if( st->armed && st->nodes == pool->nodes && st->active == pool->active_count && !torirs_env_trigger_debug() )
    {
        for( int i = 0; i < st->count; i++ )
            app_client_trigger_loc_fire(app,
                world,
                World_EntityPoolAt(pool, st->index[i]),
                RS_TRIGGER_LOC_ADD,
                st->category[i],
                st->script[i]);
        app_client_trigger_staged_reset(st);
        return;
    }
    app_client_trigger_staged_reset(st);
    memo = ToriMem_Calloc(ToriMem_Scene(), APP_TRIGGER_MEMO_CAP, sizeof(*memo));
    assert(memo);
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery* loc = World_EntityPoolGet(pool, i);
        struct AppTriggerMemo const* m;
        if( !loc )
            continue;
        m = app_client_trigger_memo(app, memo, loc->loc_id);
        if( !m )
        {
            /* Full (no region has this many types): unmemoised. */
            app_client_trigger_loc(app, world, loc, RS_TRIGGER_LOC_ADD);
            continue;
        }
        app_client_trigger_loc_fire(app, world, loc, RS_TRIGGER_LOC_ADD, m->category, m->script_id);
    }
    ToriMem_Free(ToriMem_Scene(), memo);
}

/**
 * Re-fire every ADD trigger for everything already in the world.
 *
 * For a tree rebuild, which is the one event that destroys a scripted overlay
 * without destroying its subject. See App::client_trigger_overlay_com.
 *
 * The overlay records go first: their `component_id`s name nodes that no
 * longer exist, and a GET op answering "you already have one" would stop the
 * script rebuilding it.
 */
void
app_client_triggers_refire(struct App* app)
{
    struct World_EntityPool* pool;

    assert(app);

    if( !app->world || !app->provider )
        return;

    /* Raised only by an overlay record whose layer is gone, and only a CS2
     * revision has overlay records (app_entity_overlay_layout). */
    assert(app->host.tables);
    RS_OverlayReset(&app->host.tables->overlay);
    /* The pile subjects survive a UI remount just like NPCs and scenery.
     * Rebuild their native CS2 labels at the ordinary ground-items tick. */
    RS_GroundItemsDirty_MarkAll(&app->ground_items_dirty);
    app_client_triggers_world_loaded(app, app->world);

    pool = &app->world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
        /* An npc with no server slot has no uid for an overlay to key on --
         * offline debug spawns, and npcs mid-sync. The next NPC_INFO gives it
         * one and App_ClientTriggerNpcAdd fires there. */
        if( npc && npc->server_slot >= 0 )
            app_client_trigger_npc(app, npc, RS_TRIGGER_NPC_ADD);
    }
}
