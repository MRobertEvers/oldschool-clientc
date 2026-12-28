#ifndef SRC_APP_APP_TASKS_H
#define SRC_APP_APP_TASKS_H

/*
 * The families of CONTINUATIONS (app/app_continuation.h): one unit per
 * family, each the home of that family's.
 *
 * App layer only: every unit under src/app/ (and src/app.c) may include this;
 * nothing outside the layer may. app/app_internal.h includes it.
 *
 * A family declares here, in its own section, what other units of the layer
 * call into it (what the packet handlers call, the queries a later
 * packet makes), defines its kinds in its own unit from its own range in
 * game/rs_pending.h, and edits no other family's section, unit or range.
 */

#include "app/app_continuation.h"
#include "game/rs_loc_tasks.h"

/* ---- app_tasks_ground.c: ground items and widget icons ------------------- */

struct World;

/* Show the model ground row `idx` of `world` (in view `view`) selects now:
 * at once when every part is resident, otherwise by a ground task that
 * awaits it (cancelling an older one for the row). `announce`: tell the
 * plugins the row changed when it gets its element here (not for the add,
 * which announces its own spawn). */
void
app_ground_stack_show(
    struct App* app,
    struct World* world,
    int view,
    int idx,
    int announce);

/* Row `idx` of `world` is being removed: cancel its task. */
void
app_ground_stack_forget(
    struct App* app,
    struct World* world,
    int idx);

/* Is a ground task waiting for row `idx`'s model? (tests, later packets) */
int
app_ground_stack_pending(
    struct App* app,
    struct World* world,
    int idx);

/* Want the sequences, and the matrices of skeletal ones, that the locs of
 * `view`'s scene play and stand still for, and bind them as they come. */
void
App_LocSequencesWant(
    struct App* app,
    int view);

/* After a rebuild of `view` (the root or a deck), whose world is `world`:
 * every row still without a model and with no task (its loads gave up) is
 * asked for once more. Called from App_WorldViewLoadFinish, after
 * load_complete. */
void
app_ground_stacks_sweep(
    struct App* app,
    struct World* world,
    int view);

/* The CS2 host's obj-icon continuation hook
 * (RS_CS2Host.widget_obj_icon_continuation): a GRAPHIC cell whose obj is not
 * resident takes a widget-icon continuation instead of holding the script. */
void
app_cs2_widget_obj_icon_continuation(
    void* user,
    int component_id,
    int obj_id,
    int count);

/* Is a widget-icon task pending for the cell? Its obj in *out_obj_id. */
int
app_widget_icon_pending(
    struct App* app,
    int component_id,
    int* out_obj_id);

/* Widget-icon tasks pending. */
int
app_widget_icons_pending(struct App* app);

/* A logic tick: opens the tick's release of widget icons (app_tick.c). */
void
app_tasks_ground_tick(struct App* app);

/* App teardown. */
void
app_tasks_ground_free(struct App* app);

/* ---- app_tasks_effects.c: projectiles and spot animations --------------- */

/* The packet half (App_WorldSpotanimSpawn, App_WorldProjectileSpawn and
 * App_WorldScriptedProjSpawn) is declared in app.h: the World row exists at
 * once, and its body is one continuation keyed on the row's pool index and
 * spawn serial. */

/** The pending kind of a projectile's body (key RS_PendingKey_Projectile(pool
 *  index, WorldEntity_Projectile.serial)) and of a map graphic's (key
 *  RS_PendingKey_Id(pool index, WorldEntity_Spotanim.serial)). For tests and
 *  later packets that ask whether a body is still pending. */
int
App_EffectsProjectileBodyKind(void);

int
App_EffectsMapAnimBodyKind(void);

/** Hotkey 0's shot: `model_id` animated by `seq_id`, scene tiles of the
 *  active view. Returns its pool index. */
int
App_WorldModelProjectileSpawn(
    struct App* app,
    int model_id,
    int seq_id,
    int src_tile_x,
    int src_tile_z,
    int src_level,
    int tile_x,
    int tile_z,
    int target);

/* ---- app_tasks_locs.c: loc changes, loc animations, merges, zone resets,
 *      zone packets for unbuilt views ----------------------------------- */

/* The loc change and the loc merge are the tasks both clients run
 * (game/rs_loc_tasks.h: struct RS_LocChange, struct RS_LocCarry, struct
 * LocChangeContinuation); this family unit is this client's host for them. */

/* The change pending for view `view`'s tile, CACHE level and layer -- the
 * deob's pending spawn there (Statics.method5652) -- or NULL (also for a view
 * that is not live). */
struct LocChangeContinuation*
app_loc_change_pending(
    struct App* app,
    int view,
    int scene_x,
    int scene_z,
    int level,
    int layer);

/* The carried sequence (game/rs_loc_tasks.h RS_LocChange_Carry / _Take /
 * _Carried), under the names this layer reads them by. */
static inline void
app_loc_change_carry(
    struct LocChangeContinuation* pending,
    int seq_id,
    int stood)
{
    RS_LocChange_Carry(pending, seq_id, stood);
}

static inline void
app_loc_change_take(
    struct LocChangeContinuation* landed,
    int seq_id)
{
    RS_LocChange_Take(landed, seq_id);
}

static inline int
app_loc_change_carried(
    struct LocChangeContinuation const* task,
    int* out_seq_id)
{
    return RS_LocChange_Carried(task, out_seq_id);
}

/* App_WorldLocChangeOps for a varp's re-place of a standing multiloc: a change
 * already pending for the tile and layer is newer and is kept. */
void
app_world_loc_refresh_ops(
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle,
    int op_flags,
    const char ops[5][32]);

/* ---- app_tasks_entities.c: entity bodies and animations ----------------- */

struct WorldEntity_NPC;

/** The key an npc's tasks are listed under: its server slot and spawn
 *  serial. */
struct RS_PendingKey
App_EntityNpcKey(struct WorldEntity_NPC const* npc);

/** Is a body task pending for `npc`? */
int
App_EntityNpcBodyPending(
    struct App* app,
    struct WorldEntity_NPC const* npc);

/** Bind `seq_id` onto element `element_id` once resident, catching up from
 *  world cycle `start_cycle` (a continuation; replaces an earlier one for
 *  the element). */
void
App_SeqBindContinuation(
    struct App* app,
    int element_id,
    int seq_id,
    int start_cycle);

/** Cancel the element's deferred bind, if it has one. */
void
App_EntitySeqBindCancel(
    struct App* app,
    int element_id);

/** Is a deferred bind pending for the element as it is now? */
int
App_EntitySeqBindPending(
    struct App* app,
    int element_id);

/** app_varp_transforms.c: resolve and apply now every npc retype a varp
 *  change wanted (World.npc_retype_wanted), once the scene is built. */
void
App_EntityNpcRetypeFlush(struct App* app);

/** The packet pump is about to run a packet of `packet_type`: the retypes are
 *  flushed first, unless it is another var write (several make one). */
void
App_EntityNpcRetypeBeforePacket(
    struct App* app,
    int packet_type);

/** app_world_seq.c: bind a resident sequence (1: bound or unbindable). */
int
app_world_try_bind_seq(
    struct App* app,
    int element_id,
    int seq_id,
    int start_cycle);

/* ---- app_tasks_if_assets.c: interface models, chatheads, inventory icons - */

/** Make the task that loads and composites `com_id`'s head (IF_SETMODEL,
 *  IF_SETOBJECT, IF_SETNPCHEAD(_ACTIVE), IF_SETPLAYERHEAD), from the head
 *  entry the store holds for it now; an older one is cancelled. The entry is
 *  pending again until the task lands. */
void
App_IfModelContinuation(
    struct App* app,
    int com_id);

/** Cancel `com_id`'s head task, if one is pending (its entry is about to be
 *  replaced or forgotten). */
void
App_IfModelCancel(
    struct App* app,
    int com_id);

/** Load and composite head (`kind`, `npc_id`) -- the npc, obj or model id;
 *  ignored for the player's head -- for a caller with no component, which
 *  binds the composite itself once the bridge has it: a continuation keyed
 *  on what it loads, added once however often it is asked for while on its
 *  way. `component_id` is -1 (a component's head is App_IfModelContinuation's). */
void
app_if_model_loose_continuation(
    struct App* app,
    enum UIIfHeadKind kind,
    int component_id,
    int npc_id);

/** Is the loose head (`kind`, `id`) on its way (app_if_model_loose_continuation)? */
bool
App_IfModelLoosePending(
    struct App const* app,
    enum UIIfHeadKind kind,
    int id);

/** Is a head task pending for `com_id`'s entry? */
bool
App_IfModelPending(
    struct App const* app,
    int com_id);

/** Container `container_id` changed: every slot holding an item that has no
 *  icon gets a task to bake it (unless one for that item is pending), and a
 *  pending one whose slot no longer wants it is cancelled. The want raised
 *  when a slot changes -- nothing scans the inventories when a pass is due. */
void
App_InvIconsContinuation(
    struct App* app,
    int container_id);

/** Inventory icons still to land. */
int
App_InvIconsPending(struct App const* app);

/** A checkpoint put the inventories back without telling anyone: want every
 *  container's icons again. */
void
App_IfAssetsAfterRestore(struct App* app);

/** Make this family the filler of the scene bridge's sprite reservations
 *  (UITreeSceneBridge_BindSprite): each is one SpriteFillContinuation. After the
 *  bridge and the pending index exist. */
void
App_IfAssetsBindBridge(struct App* app);

/** Is a fill pending for sprite `cache_graphic_id`'s reservation? */
bool
App_SpriteFillPending(
    struct App const* app,
    int cache_graphic_id);

/** Sprite fills pending (listed, not cancelled). */
int
App_SpriteFillsPending(struct App const* app);

/** A logout cancelled every pending task, the bridge's sprite fills with
 *  them; the bridge outlives the session and still holds the reservations, so
 *  each unfilled one is wanted again. */
void
App_IfAssetsAfterLogout(struct App* app);

/* ---- app_tasks_mounts.c: the visual parts of interface mounts, player
 *      models -------------------------------------------------------------- */

struct UIIfPlayerModel;

/* The family's kinds (game/rs_pending.h, RS_PENDING_KINDS_MOUNTS_*). */
enum AppMountsContinuationKind
{
    /* A player-model widget's build (IF_SETPLAYERMODEL_*): key
     * RS_PendingKey_Component(widget, its close serial). */
    APP_CONTINUATION_IF_PLAYER_MODEL_BUILD = RS_PENDING_KINDS_MOUNTS_FIRST,
    /* A mounted widget's model, its active model, and the default avatar on
     * a player-preview widget: key RS_PendingKey_Component(the node's
     * component id, its group's close serial). */
    APP_CONTINUATION_MOUNT_MODEL,
    APP_CONTINUATION_MOUNT_ACTIVE_MODEL,
    APP_CONTINUATION_MOUNT_AVATAR,
    /* SpawnContinuation's parallel kinds (app/app_world_spawn.c): a developer
     * spawn, RS_PendingKey_Id(its serial, 0) in its view; a plugin object's
     * model, RS_PendingKey_Id(its handle, 0). */
    APP_CONTINUATION_SPAWN,
    APP_CONTINUATION_SPAWN_PLUGIN_OBJECT,
};
_Static_assert((int)APP_CONTINUATION_SPAWN_PLUGIN_OBJECT <= (int)RS_PENDING_KINDS_MOUNTS_LAST, "mounts kinds fit the range");

/* The most model widgets one slot mount bakes (a dat1 slot holds a few). */
#define APP_MOUNT_SUBTREE_MODELS_MAX 256

/** Build the composition `model` now holds, when its parts are here, into its
 *  scene slot: a continuation. A newer composition's build replaces it. */
void
App_IfPlayerModelBuildContinuation(
    struct App* app,
    struct UIIfPlayerModel const* model);

/** Group `group` has just been mounted: each model its widgets show that is
 *  not here (a model, an active model, the default avatar) is bound when it
 *  arrives, by one continuation a model; the worn and backpack icons not
 *  baked yet are wanted (App_InvIconsContinuation). Returns how many model tasks it
 *  added (0 when all of it is here). */
int
App_MountVisualsContinuation(
    struct App* app,
    int group);

/** The same for every model node of the root the boot has just built
 *  (IF_OPENTOP, the title, a display-mode remount). An old-format (dat1) slot
 *  mount's are App_SlotVisualsContinuation's, declared beside CreateTask_SlotMount
 *  (engine/uitree_builder/task_slot_mount.h) for the engine's slot mount. */
int
App_RootVisualsContinuation(struct App* app);

/** A new root is being built over the old tree: cancel every pending mount
 *  model task. */
void
App_MountsTreeCleared(struct App* app);

/** Group `group` was closed (unloaded): cancel its pending visual tasks. */
void
App_MountsGroupClosed(
    struct App* app,
    int group);

/* ---- app_tasks_scripts.c: visual script operations ---------------------- */

/* Give the CS2 host this family's visual hooks and the assets table its
 * required reads wait through. */
void
app_tasks_scripts_bind_host(struct App* app);

/* The CS2 host's visual hooks (RS_CS2Host.widget_loc_model_continuation,
 * widget_obj_model_continuation, pack_models_continuation, widget_visual_cancel): each adds
 * one continuation that waits for the asset and binds it. */
void
app_cs2_widget_loc_model_continuation(
    void* user,
    int component_id,
    int loc_id);
void
app_cs2_widget_obj_model_continuation(
    void* user,
    int component_id,
    int obj_id,
    int count,
    int num_mode);
void
app_cs2_pack_models_continuation(
    void* user,
    int group_id);
void
app_cs2_widget_visual_cancel(
    void* user,
    int component_id);

/* RS_CS2Host.worldmap_continuation: one World Map continuation for the tree's
 * world map element, unless one is pending for it (WorldMapContinuation). */
void
app_cs2_worldmap_continuation(void* user);

/* Is a World Map continuation pending for the tree's world map element (or,
 * with none in the tree, the element-less one)? For tests and the trace. */
bool
App_WorldMapContinuationPending(struct App* app);

/* Is a script's visual task of `kind` (enum AppScriptContinuationKind) pending for
 * `component_id`? For tests and later packets. */
bool
App_ScriptVisualPending(
    struct App* app,
    int kind,
    int component_id);

enum AppScriptContinuationKind
{
    /* cc_setlocmodel / if_setlocmodel: the loc's config, then its models. */
    APP_CONTINUATION_SCRIPT_LOC_MODEL = RS_PENDING_KINDS_SCRIPTS_FIRST,
    /* cc_setobject on a MODEL widget: the obj's 3D interface model. */
    APP_CONTINUATION_SCRIPT_OBJ_MODEL,
    /* A pack a script baked (the COMPONENT yield): its models. Keyed on the
     * group's root component. */
    APP_CONTINUATION_SCRIPT_PACK_MODELS,
    /* A world map op: the map's composite half. Keyed on the world map
     * element (WorldMapContinuation). */
    APP_CONTINUATION_WORLDMAP,
};

#endif /* SRC_APP_APP_TASKS_H */
