#ifndef SRC_GAME_RS_PENDING_H
#define SRC_GAME_RS_PENDING_H

/*
 * THE WANT TABLE: what the game wants done once something it needs has come.
 *
 * A packet handler whose work waits on an asset that is only drawn or heard
 * does not hold the packets for it. It makes one CONTINUATION, a row of this
 * table: a kind, the key of its target, and its own copy of what the packet
 * said. It is a task of the landing queue (game/rs_continuation.h has the shape,
 * task_runner.h the queue): it asks for what it needs when the turn it was made in is
 * over, and lands between two turns, so nothing lands while packets, ticks or scripts
 * are half done (what the interface draws, once they are done and before the frame is
 * drawn: RS_ContinuationDef::interface_draws). This table does not run it. It finds it, by what it is for:
 *
 *   - is one of this kind pending for this key? (tests, later packets);
 *   - cancel the one for this key (a newer packet replaces an older one);
 *   - cancel every one of a scope (a rebuild's scene, a torn-down view, a
 *     removed entity, a closed interface, a logout's everything).
 *
 * A cancelled row has one turn more, at the next landing: it sees the flag,
 * ends, and is freed. Until then it is listed, but no query below counts it.
 *
 * A KEY IS NEVER A POINTER. Between the packet and the asset, an entity, a
 * scene element or an interface component can be freed and its slot reused.
 * A key is an id plus a generation (RS_PendingKey_*); the row re-resolves it
 * when it applies and treats "gone" as a normal result.
 *
 * App-free. The client's half is app/app_continuation.h.
 */

#include "task/asyncio.h"
#include "engine/asset_requests.h"
#include <3rd/minipt.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- kinds: one range per family ----------------------------------------
 *
 * A kind names what a continuation is for, so a query can ask for it. Kind 0
 * is never a kind. Each family picks its kinds inside its own range, in its
 * own file, so two families cannot pick the same id and neither edits the
 * other's lines. A range is 32 ids; a family that needs more takes the spare
 * range at the end and says so here.
 */
enum RS_PendingKindRange
{
    /* Reserved for the tests (game/test/rs_pending_test.c,
     * game/test/rs_continuation_test.c). */
    RS_PENDING_KINDS_TEST_FIRST = 1,
    RS_PENDING_KINDS_TEST_LAST = 31,
    /* app/app_tasks_ground.c: ground items and widget icons. */
    RS_PENDING_KINDS_GROUND_FIRST = 32,
    RS_PENDING_KINDS_GROUND_LAST = 63,
    /* app/app_tasks_effects.c: projectiles and spot animations. */
    RS_PENDING_KINDS_EFFECTS_FIRST = 64,
    RS_PENDING_KINDS_EFFECTS_LAST = 95,
    /* app/app_tasks_locs.c: loc changes, loc animations, merges, zone resets,
     * zone packets for unbuilt views. */
    RS_PENDING_KINDS_LOCS_FIRST = 96,
    RS_PENDING_KINDS_LOCS_LAST = 127,
    /* app/app_tasks_entities.c: entity bodies and animations. */
    RS_PENDING_KINDS_ENTITIES_FIRST = 128,
    RS_PENDING_KINDS_ENTITIES_LAST = 159,
    /* app/app_tasks_if_assets.c: interface models, chatheads, inventory
     * icons. */
    RS_PENDING_KINDS_IF_ASSETS_FIRST = 160,
    RS_PENDING_KINDS_IF_ASSETS_LAST = 191,
    /* app/app_tasks_mounts.c: the visual parts of interface mounts, player
     * models. */
    RS_PENDING_KINDS_MOUNTS_FIRST = 192,
    RS_PENDING_KINDS_MOUNTS_LAST = 223,
    /* app/app_tasks_scripts.c: visual script operations. */
    RS_PENDING_KINDS_SCRIPTS_FIRST = 224,
    RS_PENDING_KINDS_SCRIPTS_LAST = 255,
    /* The scene's own work, listed so a continuation can wait on it by
     * name (rs_continuation.h, TASK_AWAIT_REBUILD). */
    RS_PENDING_KINDS_WORLD_FIRST = 256,
    RS_PENDING_KINDS_WORLD_LAST = 287,
    /* The App's own asset tasks that belong to no packet family
     * (app/app_textures.c: a texture published into the scene). */
    RS_PENDING_KINDS_ASSETS_FIRST = 288,
    RS_PENDING_KINDS_ASSETS_LAST = 319,

    RS_PENDING_KIND_MAX = 320
};

/* A view's scene being rebuilt: the world job (app_world_job.c), and a
 * local or editor load (app_world_load.c). Keyed by the view
 * (RS_PendingKey_View with tile 0,0, level 0, layer 0 and the view's
 * generation), listed from the rebuild's start to its finish. */
enum
{
    RS_PENDING_KIND_REBUILD = RS_PENDING_KINDS_WORLD_FIRST,
};

/* ---- keys ---------------------------------------------------------------- */

enum RS_PendingKeyShape
{
    RS_PENDING_KEY_NONE = 0,
    /* An entity: `sub` = RS_PENDING_ENTITY_NPC / _PLAYER, `id` = its slot (the
     * server index), `gen` = its spawn serial. */
    RS_PENDING_KEY_ENTITY,
    /* A place in a view: `id` = the view, `x`/`z` = the tile, `level`,
     * `layer` (a loc's layer, or a ground stack's 0), `gen` = the view's
     * generation (what changes when the view's slot is reused). */
    RS_PENDING_KEY_VIEW,
    /* A scripted projectile slot: `id` = the slot, `gen` = its serial. */
    RS_PENDING_KEY_PROJECTILE,
    /* An interface component: `id` = the component id (group << 16 | child),
     * `gen` = its interface's close serial. */
    RS_PENDING_KEY_COMPONENT,
    /* One thing of its kind, by an id that is never reused for something
     * else (a song slot, a skybox): `id`, `gen` = whatever generation the
     * owner keeps (0 if none). */
    RS_PENDING_KEY_ID,
};

enum RS_PendingEntityType
{
    RS_PENDING_ENTITY_NPC = 0,
    RS_PENDING_ENTITY_PLAYER = 1,
};

/* Compared field by field: two keys are the same target when every field is
 * equal. Always made with a constructor, which zeroes what a shape does not
 * use. */
struct RS_PendingKey
{
    uint8_t shape; /* enum RS_PendingKeyShape */
    uint8_t sub;   /* RS_PENDING_KEY_ENTITY: enum RS_PendingEntityType */
    uint8_t level;
    uint8_t layer;
    int32_t id;
    int32_t x;
    int32_t z;
    uint32_t gen;
};

static inline struct RS_PendingKey
RS_PendingKey_Entity(
    enum RS_PendingEntityType type,
    int slot,
    uint32_t spawn_serial)
{
    struct RS_PendingKey k = { 0 };
    k.shape = RS_PENDING_KEY_ENTITY;
    k.sub = (uint8_t)type;
    k.id = slot;
    k.gen = spawn_serial;
    return k;
}

static inline struct RS_PendingKey
RS_PendingKey_View(
    int view,
    int tile_x,
    int tile_z,
    int level,
    int layer,
    uint32_t view_gen)
{
    struct RS_PendingKey k = { 0 };
    k.shape = RS_PENDING_KEY_VIEW;
    k.id = view;
    k.x = tile_x;
    k.z = tile_z;
    k.level = (uint8_t)level;
    k.layer = (uint8_t)layer;
    k.gen = view_gen;
    return k;
}

static inline struct RS_PendingKey
RS_PendingKey_Projectile(
    int slot,
    uint32_t serial)
{
    struct RS_PendingKey k = { 0 };
    k.shape = RS_PENDING_KEY_PROJECTILE;
    k.id = slot;
    k.gen = serial;
    return k;
}

static inline struct RS_PendingKey
RS_PendingKey_Component(
    int component_id,
    uint32_t close_serial)
{
    struct RS_PendingKey k = { 0 };
    k.shape = RS_PENDING_KEY_COMPONENT;
    k.id = component_id;
    k.gen = close_serial;
    return k;
}

static inline struct RS_PendingKey
RS_PendingKey_Id(
    int id,
    uint32_t gen)
{
    struct RS_PendingKey k = { 0 };
    k.shape = RS_PENDING_KEY_ID;
    k.id = id;
    k.gen = gen;
    return k;
}

static inline bool
RS_PendingKey_Equal(
    struct RS_PendingKey a,
    struct RS_PendingKey b)
{
    return a.shape == b.shape && a.sub == b.sub && a.level == b.level && a.layer == b.layer &&
           a.id == b.id && a.x == b.x && a.z == b.z && a.gen == b.gen;
}

/* ---- a row --------------------------------------------------------------- */

struct RS_Continuation;

/* RS_Continuation::prof_cancel_cause: a cancel by key (newest wins), or by a
 * scope (RS_PENDING_PROF_CANCEL_SCOPE + the scope's kind). */
enum
{
    RS_PENDING_PROF_CANCEL_NONE = 0,
    RS_PENDING_PROF_CANCEL_KEY = 1,
    RS_PENDING_PROF_CANCEL_SCOPE = 2,
};

/* What a continuation does. */
struct RS_ContinuationDef
{
    /* "<What>Continuation", as the call that makes one is named. */
    char const* name;
    /* What one landing of it is to the frame's ledger (enum LedgerKindId); 0:
     * a small thing. */
    int unit;
    /* The interface draws it, and nothing else put it there at once: whatever of it is
     * ready lands before the frame's interface is drawn, whatever the ledger says, so what
     * is in memory is seen in the frame that asked for it (App_ContinuationsLandDrawn). It
     * raises no client script. Not for a kind that comes by the hundred (a bank's icons):
     * its maker applies what is in memory, and the ledger spreads what had to be loaded. */
    bool interface_draws;
    /* A task's step, and its free, which calls RS_Continuation_Release however it
     * ended. */
    struct ToriRS_TaskVTable vtable;
};

struct RS_Continuation
{
    /* First, so that the task is the row (RS_CONTINUATION_OF). `task.cancelled`: a
     * cancel; the row ends at its next check. */
    struct ToriRS_Task task;
    struct pt pt;
    /* What it is for: a kind from its family's range and the key of its
     * target. */
    uint16_t kind;
    /* Listed in a table (between its start and its free). */
    uint8_t listed;
    struct RS_PendingKey key;
    /* The view it belongs to (-1: none, an interface's or a song's) and that
     * view's scene serial when it was made (World.load_seq; 0 with no view,
     * or a view with no world): "is my scene still live" compares both. */
    int32_t view;
    uint32_t scene_serial;
    /* The client cycle its packet arrived on: delays and lifetimes count from
     * arrival, not from when the asset came. */
    uint32_t arrived_cycle;
    /* Listing order: unique and increasing for the index's life (compared as
     * a signed difference, so it holds across the wrap). Two tasks for one
     * key apply in this order (RS_Pending_Earlier). */
    uint32_t order;
    /* The frame it was detached on (App_RunOnce's count): TORIRS_TASKQ_STATS,
     * a TASK_PROFILING build's measurement of how many frames it took to
     * land. Read by nothing else. */
    uint32_t prof_listed_frame;
    /* TORIRS_TASKQ_STATS too: what cancelled it (RS_PENDING_PROF_CANCEL_*),
     * and the client cycle its change was applied on (prof_applied: it was;
     * RS_Continuation_ProfApplied). Read by nothing else. */
    uint8_t prof_cancel_cause;
    uint8_t prof_applied;
    uint32_t prof_applied_cycle;
    /* The asset wait: the join count Assets_AwaitOutcome counts on, and how
     * the last awaited attempt ended. */
    int join;
    enum AssetOutcome outcome;
    /* The tasks it started and waits for (Task_Spawn). */
    int spawned;
    /* NULL for a header listed by hand (a rebuild's), which is no task. */
    struct RS_ContinuationDef const* def;

    /* The index's links: every listed header, and its key's bucket. */
    struct RS_Continuation* prev;
    struct RS_Continuation* next;
    struct RS_Continuation* bucket_prev;
    struct RS_Continuation* bucket_next;
};

/* ---- the index ----------------------------------------------------------- */

struct RS_Pending;

/** An empty index. */
struct RS_Pending*
RS_Pending_New(void);

/** NULL is accepted. Every continuation has been freed, with its queue, and
 *  every header listed by hand unlisted. */
void
RS_Pending_Free(struct RS_Pending* index);

/**
 * List `task` (a header not listed anywhere) as a pending `kind` (> 0, below
 * RS_PENDING_KIND_MAX) for `key`. Fills every field of the header: not
 * cancelled, join 0, the given view, scene serial and arrival cycle, and the
 * next order.
 */
void
RS_Pending_List(
    struct RS_Pending* index,
    struct RS_Continuation* task,
    int kind,
    struct RS_PendingKey key,
    int view,
    uint32_t scene_serial,
    uint32_t arrived_cycle);

/** Take `task` (listed in `index`) out. The one call a task's free makes. */
void
RS_Pending_Unlist(
    struct RS_Pending* index,
    struct RS_Continuation* task);

/** The newest task of `kind` for `key` that is not cancelled; NULL when none
 *  is pending. Valid until that task is freed. */
struct RS_Continuation*
RS_Pending_Find(
    struct RS_Pending const* index,
    int kind,
    struct RS_PendingKey key);

/** Cancel every row of `kind` for `key`. Returns how many it cancelled (not
 *  counting those already cancelled). */
int
RS_Pending_CancelKey(
    struct RS_Pending* index,
    int kind,
    struct RS_PendingKey key);

/**
 * One of `task`'s kind for its key, listed before it and not cancelled; NULL when there
 * is none. A task whose work must apply after an earlier one's for the same key waits
 * for its end while there is one (TASK_AWAIT_TURN).
 */
struct RS_Continuation*
RS_Pending_Earlier(
    struct RS_Pending const* index,
    struct RS_Continuation const* task);

/* ---- scopes -------------------------------------------------------------- */

enum RS_PendingScopeKind
{
    /* Everything (a logout). */
    RS_PENDING_SCOPE_ALL = 0,
    /* Tasks made in view `view`'s scene serial `serial` (that scene was
     * rebuilt). */
    RS_PENDING_SCOPE_SCENE,
    /* Tasks of view `view`, any scene serial (the view was torn down). */
    RS_PENDING_SCOPE_VIEW,
    /* Tasks keyed on entity (`sub`, `id`), any spawn serial (it was
     * removed). */
    RS_PENDING_SCOPE_ENTITY,
    /* Tasks keyed on a component of interface group `id` (it was closed). */
    RS_PENDING_SCOPE_GROUP,
    /* Every task of kind `id`. */
    RS_PENDING_SCOPE_KIND,
};

struct RS_PendingScope
{
    enum RS_PendingScopeKind kind;
    int32_t id;
    uint8_t sub;
    int32_t view;
    uint32_t serial;
};

static inline struct RS_PendingScope
RS_PendingScope_All(void)
{
    struct RS_PendingScope s = { RS_PENDING_SCOPE_ALL, 0, 0, -1, 0 };
    return s;
}

static inline struct RS_PendingScope
RS_PendingScope_Scene(
    int view,
    uint32_t scene_serial)
{
    struct RS_PendingScope s = { RS_PENDING_SCOPE_SCENE, 0, 0, view, scene_serial };
    return s;
}

static inline struct RS_PendingScope
RS_PendingScope_View(int view)
{
    struct RS_PendingScope s = { RS_PENDING_SCOPE_VIEW, 0, 0, view, 0 };
    return s;
}

static inline struct RS_PendingScope
RS_PendingScope_Entity(
    enum RS_PendingEntityType type,
    int slot)
{
    struct RS_PendingScope s = { RS_PENDING_SCOPE_ENTITY, slot, (uint8_t)type, -1, 0 };
    return s;
}

static inline struct RS_PendingScope
RS_PendingScope_Group(int group)
{
    struct RS_PendingScope s = { RS_PENDING_SCOPE_GROUP, group, 0, -1, 0 };
    return s;
}

static inline struct RS_PendingScope
RS_PendingScope_Kind(int kind)
{
    struct RS_PendingScope s = { RS_PENDING_SCOPE_KIND, kind, 0, -1, 0 };
    return s;
}

/** Cancel every row in `scope`. Returns how many it cancelled (not counting
 *  those already cancelled). */
int
RS_Pending_Cancel(
    struct RS_Pending* index,
    struct RS_PendingScope scope);

/** The continuations, oldest first: the one after `row`, NULL for the first.
 *  Headers listed by hand and cancelled rows are left out. */
struct RS_Continuation*
RS_Pending_Next(
    struct RS_Pending const* index,
    struct RS_Continuation const* row);

/* ---- counts -------------------------------------------------------------- */

/** Pending (listed, not cancelled) tasks of `kind`; 0 for every kind. */
int
RS_Pending_Count(
    struct RS_Pending const* index,
    int kind);

/** Pending (listed, not cancelled) tasks of `kind` in `scope`. */
int
RS_Pending_CountScope(
    struct RS_Pending const* index,
    int kind,
    struct RS_PendingScope scope);

/** Listed tasks, cancelled ones included (they are listed until they exit). */
int
RS_Pending_Listed(struct RS_Pending const* index);

/*
 * What the index has seen over its life: the evidence a run gives that the
 * races this index exists for happened (a task cancelled because its target
 * went, a task superseded by a later packet for its key, a task that waited
 * its turn behind an earlier one). Counted always; printed by the client's
 * queue-contract trace (TORIRS_QUEUE_CONTRACT_TRACE).
 */
struct RS_PendingStats
{
    /* Tasks cancelled by RS_Pending_Cancel, by enum RS_PendingScopeKind. */
    uint32_t cancelled_by_scope[RS_PENDING_SCOPE_KIND + 1];
    /* Tasks cancelled by RS_Pending_CancelKey: a newer packet for the key. */
    uint32_t cancelled_by_key;
    /* Cancelled tasks unlisted: each exited at a check after its cancel. */
    uint32_t cancelled_exited;
    /* Turns waited: a task parked behind an earlier task for its key. */
    uint32_t turn_waits;
};

struct RS_PendingStats
RS_Pending_Stats(struct RS_Pending const* index);

/** A row waits for its turn behind an earlier one (TASK_AWAIT_TURN). */
void
RS_Pending_NoteTurnWait(struct RS_Pending* index);

#endif /* SRC_GAME_RS_PENDING_H */
