/*
 * Applying config to live entities: scenery animations, npc types, and player
 * appearance.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "game/task_entity_assets.h"
#include "torirs_env.h"

/* Private to this unit, declared up front so definition order is free. */
static int
app_appearance_team(
    struct App* app,
    int const slots[APPEARANCE_SLOT_COUNT]);
static void
app_player_wanted_body(
    struct App* app,
    struct WorldEntity_Player const* player,
    int slots[12]);
static void
app_world_reconcile_player_transmog(
    struct App* app,
    struct WorldEntity_Player* player);

/*
 * LOC_ANIM: attach a sequence to the loc on a tile, the way revision 239 does.
 *
 * AT ONCE, to whatever stands on the tile's layer NOW -- and a loc change still
 * pending for the tile does not stand there yet. That is the official client's
 * order, and content has to live with it, so this client keeps it rather than
 * hiding it:
 *
 *   - A zone LOC_ADD_CHANGE / LOC_DEL does not touch the scene when it is read.
 *     It files a PENDING SPAWN (deob Statics.method5669, a class69 keyed on
 *     level, x, z and layer), and the pending pass (Statics.method6346) builds
 *     it once the new loctype's models are loaded (Statics.method8953). That
 *     pass runs in the same client cycle, right after the packet loop
 *     (client.method2036: method1844, then method172), so with the models
 *     resident the new loc is drawn on the frame that read the change. Until
 *     then the old loc stands -- for the rest of the packets read with it.
 *   - A LOC_ANIM looks that pending spawn up (Statics.method5652). If the
 *     pending spawn's NEW loctype has `deferanimchange` (class393.field4940,
 *     loc opcode 90) the sequence goes to the standing loc AND is stored on the
 *     pending spawn (class69.field666). Otherwise it goes to the standing loc
 *     (Statics.method1508: a new class104 DynamicObject on the wall, decor,
 *     centrepiece or ground decor at that tile and layer), and only when
 *     nothing stands there is it stored on the pending spawn instead.
 *   - The pending pass builds the new loc with the stored sequence in place of
 *     its `anim=` (method13799 -> method8559). A loc that took the sequence is
 *     simply replaced.
 *
 * So `loc_add` + `loc_anim` on one tile in one tick animates the loc being
 * replaced, and the new one arrives on its config animation -- unless the tile
 * was empty or the new loctype defers. The server says so out loud
 * (torirs_server_zone.c, zone_loc_anim_check); content places the loc a tick
 * before it animates it.
 *
 * "Stands there NOW" maps onto this client's pending loc changes directly. A
 * change waits as a parallel task for its config and models, as the deob's
 * waits in its pending list, and it applies to the scene only once they are
 * here; until then the scene holds exactly what the deob's holds -- the old
 * loc. So the sequence is applied to the scene synchronously, here, and the
 * change pending for the tile (app_loc_change_pending, found through the
 * pending index) is the deob's pending spawn: it is handed the sequence under
 * the deob's two conditions, and the loc it places starts on it
 * (app/app_tasks_locs.c). The deferanimchange half is judged there, once the
 * new loctype has loaded.
 *
 * Where the two differ is a change still pending past the tick that read it,
 * which the deob does only for its own model loads: by the next tick the
 * official client shows the new loc and animates it. So a change from an
 * earlier server tick (RS_ServerTick_Serial of App.server_tick) counts as
 * built, and takes the sequence itself (app_loc_change_take);
 * TORIRS_LOC_LANE_TRACE=1 logs every anim's target and every change's wait.
 *
 * Revision 239 only. The dat1 lanes reproduce the 2004-era client, whose loc
 * changes carry no sequence: there a LOC_ANIM only ever reaches the standing
 * loc, and one aimed at an empty tile is dropped.
 */
void
App_WorldSceneryAnim(
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    int loc_shape,
    int seq_id)
{
    struct World* world = NULL;
    struct Task_LocChange* pending = NULL;
    struct Task_LocChange* landed = NULL;
    int const view = WorldviewRegistry_Active(&app->worldviews);
    int const layer = World_LocShapeToLayer(loc_shape);
    int stood = 0;

    assert(app);
    /* The view the packet addresses (SET_ACTIVE_WORLD), as every zone op uses.
     * A scene still building holds nothing a sequence could attach to. */
    if( WorldviewRegistry_IsLive(&app->worldviews, view) )
    {
        struct Worldview* wv = WorldviewRegistry_Get(&app->worldviews, view);
        if( wv->world && wv->world->load_complete )
            world = wv->world;
    }
    /* One change is pending per tile and layer (the newest replaced the rest),
     * so it is both the deob's pending spawn and, read in an earlier tick,
     * the one it has built. */
    if( app->cfg.cache_kind != APP_CACHE_DAT1 )
        pending = app_loc_change_pending(app, view, scene_x, scene_z, level, layer);
    if( pending && pending->tick != RS_ServerTick_Serial(&app->server_tick) )
        landed = pending;
    /*
     * A change read in an earlier server tick that this client still holds
     * (its models are loading) stands in the deob's scene already: its
     * pending pass builds a spawn in the client cycle that read it. That loc
     * is what this sequence animates, so the change takes it outright -- and
     * the stale loc this scene still shows gets nothing, because in the
     * official client it is gone, and a sequence meant for the new model
     * posed on the old one is a glitch of its own. A landed LOC_DEL left the
     * layer empty.
     */
    if( landed )
    {
        stood = landed->change.loc_id >= 0;
        if( stood )
            app_loc_change_take(landed, seq_id);
    }
    else if( world )
        stood = app_world_scenery_anim_apply(
            app, world, scene_x, scene_z, level, loc_shape, seq_id);
    if( pending && pending != landed )
        app_loc_change_carry(pending, seq_id, stood);
    if( torirs_env_loc_lane_trace() )
        TORIRS_REPORT(
            "loc_change: anim seq=%d shape=%d at %d,%d,l%d tick=%u -> %s%s\n",
            seq_id,
            loc_shape,
            scene_x,
            scene_z,
            level,
            RS_ServerTick_Serial(&app->server_tick),
            landed ? (stood ? "landed change (taken)" : "landed delete (nothing)")
                   : (stood ? "standing loc" : "nothing standing"),
            pending && pending != landed ? ", carried by this tick's change" : "");
}

int
app_world_scenery_anim_apply(
    struct App* app,
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_shape,
    int seq_id)
{
    struct WorldEntity_Scenery* scenery;
    int idx;
    assert(app);
    assert(world);
    idx = World_SceneryFindAt(world, scene_x, scene_z, level, loc_shape);
    scenery = idx >= 0 ? World_EntityPoolGet(&world->entities.scenery, idx) : NULL;
    if( !scenery )
        return 0;
    {
        if( scenery->element_id >= 0 )
        {
            struct ToriDraw_SceneElement* element;

            /* Everything below writes to this element's model -- the quarter
             * turn is un-baked in place, and app_world_apply_seq captures a
             * bind pose and then poses it every frame. A static loc's model is
             * shared with its every other placement, so it has to become this
             * element's own before any of that. */
            ToriDraw_SceneElementModelForWrite(app->scene, scenery->element_id);
            element = ToriDraw_SceneElementGet(app->scene, scenery->element_id);

            /* A loc with no config animation is built as static scenery: its
             * map orientation is baked directly into its vertices. LOC_ANIM
             * turns that same loc into the reference client's DynamicObject,
             * whose order is the opposite — animate the unrotated model, then
             * apply the loc orientation while drawing it.
             *
             * Without this conversion, translation/rotation ops from a
             * packet-attached sequence run in world axes. The Inferno's
             * angle-3 falling walls are the visible failure: their inner
             * sections move behind the flanks even though 7559 and 7560 start
             * together. Undo the baked quarter-turn once and carry it as the
             * element yaw from then on. Shape 11 already owns the extra
             * diagonal half-turn in its draw yaw, so preserve that base.
             *
             * Config-animated locs already arrive in this representation;
             * their yaw is the desired value and the guard leaves them alone.
             *
             * ...and so do config-animated CENTREPIECES, which carry their
             * turn differently: scenery_add_normal builds them unrotated and
             * applies the map orientation as the model's post_orient after
             * every pose (deob ObjectComposition -> SequenceDefinition
             * transformObjectModel: un-rotate, frame, re-rotate), with yaw 0.
             * The yaw test alone took that yaw 0 for "baked", un-baked a turn
             * that was never baked and added a draw-time yaw over the
             * post_orient: the Great Olm's head and claws (5x8 locs at angle
             * 1/3, config idle seqs, then a LOC_ANIM from the rise on) stood
             * turned out of their wall, the rock frame jutting into the arena
             * where the same model as the static cave sits flat in the recess
             * (test/raids/cox_olm_rise_compare.lua, 2026-10-13).
             */
            if( element && ToriDraw_ModelKindIsFull(element->model.kind) &&
                element->model.u.model.model &&
                element->model.u.model.model->post_orient == 0 &&
                (loc_shape == RSCACHE_LOC_SHAPE_SCENERY ||
                 loc_shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL ||
                 loc_shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION) )
            {
                int const angle = scenery->angle & 3;
                int const base_yaw = loc_shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL ? 256 : 0;
                int const wanted_yaw = base_yaw + angle * 512;

                if( angle != 0 && element->world_position.yaw == base_yaw )
                {
                    ToriDraw_ModelOrient(element->model.u.model.model, (4 - angle) & 3);
                    ToriDraw_SceneElementSetPosition(
                        app->scene,
                        scenery->element_id,
                        element->world_position.x,
                        element->world_position.y,
                        element->world_position.z,
                        wanted_yaw);
                }
            }
            app_world_apply_seq(app, scenery->element_id, seq_id);
            RedrawRequest_Raise(&app->redraw_request);
        }
    }
    /* A loc entity stood on the layer, drawn or not: that is the deob's
     * `method1508` returning true, which is what keeps a LOC_ANIM off the
     * pending spawn. */
    return 1;
}

/* Build the npc type's body and mount it on the element (the model half of a
 * retype). Returns whether a model was mounted. */
static int
app_world_npc_mount_body(
    struct App* app,
    int element_id,
    int npc_type,
    struct ToriRS_Npctype* npctype)
{
    struct ToriDraw_Model* model;
    int mounted = 0;

    /* Retyping TO a model-less type must actually hide the npc. Building
     * nothing here would leave the old model mounted and the entity would keep
     * rendering as its previous form; an empty model is the retype's honest
     * result, and matches the spawn path's handling of the same content. */
    if( npctype->models_count <= 0 )
    {
        model = ToriDraw_ModelNew(0, 0, 0);
        if( model )
            ToriDraw_ModelSetBoundsCylinder(model);
    }
    else if( !app_world_npc_models_resident(app, npctype) )
    {
        /* The body is on the wire: the npc draws nothing until its body task
         * (App_EntityNpcBodyWant) mounts it -- the one rule for "no body
         * yet", the spawn's too. Keeping the old type's model drew the npc
         * as what it no longer is (FAULTS E7). Not a failure: say nothing. */
        model = ToriDraw_ModelNew(0, 0, 0);
        assert(model);
        ToriDraw_ModelSetBoundsCylinder(model);
    }
    else
    {
        model = app_world_build_npc_model(app, npc_type, npctype);
        if( !model )
            /* Unlike the models_count<=0 branch above, this is not an honest
             * "no body" result -- it's app_world_build_model failing to
             * resolve a type that DOES have models (see the matching log in
             * app_world_spawn_npc_now). Neither branch below then touches the
             * element, so it silently keeps whatever model it already had
             * (typically the 14-bit placeholder type's, for a large npc like
             * QBD that needed a same-packet TRANSFORMATION to reach its real
             * id) -- which reads in-game as "the npc never rendered" with no
             * trace of why. Log it so that's diagnosable. */
            TORIRS_ERR("npc_retype: npc %d models failed to load\n", npc_type);
    }
    /* The depth-test opt-in is a property of the npc TYPE, so a retype has to
     * re-decide it against the new type -- exactly as the spawn path does. */
    if( model )
    {
        app_model_apply_import_render_flags(model, app_npc_wants_zbuffer(npc_type, npctype));
        app_model_apply_rszbuf_two_pass(model, npctype->zbuf_off);
    }

    if( model && element_id >= 0 && ToriDraw_SceneElementIsLive(app->scene, element_id) )
    {
        struct ToriDraw_ModelHandle hnd;
        memset(&hnd, 0, sizeof(hnd));
        hnd.kind = TORIDRAWMK_MODEL;
        hnd.u.model.model = model;
        ToriDraw_SceneElementSetModel(app->scene, element_id, hnd);
        {
            struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(app->scene, element_id);
            if( el )
                el->anim_external = true;
            ToriDraw_SceneAnimListInvalidate(app->scene);
        }
        app_element_pose_after_model_swap(app, element_id);
    }
    else if( model )
    {
        ToriDraw_ModelFree(model);
        model = NULL;
    }

    mounted = model != NULL;
    return mounted;
}

/* Mount an empty body on the npc's element: it draws nothing. */
static void
app_world_npc_mount_empty(
    struct App* app,
    int element_id)
{
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle hnd;

    if( element_id < 0 || !ToriDraw_SceneElementIsLive(app->scene, element_id) )
        return;
    model = ToriDraw_ModelNew(0, 0, 0);
    assert(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    ToriDraw_SceneElementSetModel(app->scene, element_id, hnd);
}

/* A type's whole stance set, as a spawn or a retype gives it the npc (see
 * App_WorldApplyNpcType). */
static struct WorldEntityFacet_IdleAnimations
app_npc_type_idle(
    struct ToriRS_NpcEntityFacts const* facts,
    struct ToriRS_Npctype const* npctype)
{
    return (struct WorldEntityFacet_IdleAnimations){
        .readyanim = facts->readyanim,
        .walkanim = facts->walkanim,
        /* The whole movement set, straight across. The Client-TS
         * left/right crossing (Client.ts 8460-8462) is done once, in the
         * dat1 type conversion, because rev-239 has no such swap: here
         * `walkanim_r` already means "the step toward a higher yaw" in
         * both eras (torirs_npctype_from_rscache.c). */
        .turnanim = facts->turnanim,
        .turnanim_r = facts->turnanim_r,
        .runanim = facts->runanim,
        .walkanim_b = facts->walkanim_b,
        .walkanim_r = facts->walkanim_r,
        .walkanim_l = facts->walkanim_l,
        .runanim_b = facts->runanim_b,
        .runanim_r = facts->runanim_r,
        .runanim_l = facts->runanim_l,
        .crawlanim = facts->crawlanim,
        .crawlanim_b = facts->crawlanim_b,
        .crawlanim_r = facts->crawlanim_r,
        .crawlanim_l = facts->crawlanim_l,
        /* Read off the DRAWN type. Not yet checked against the deob, which
         * takes the stance set itself off the shell (ToriRS_NpcEntityFacts). */
        .idle_anim_restart = npctype->idle_anim_restart ? 1 : 0,
    };
}

/* A type's facts as the shared rule gives them to an npc (RS_EntityNpcType):
 * the shell's size, turn speed and stances, the drawn rung's name, ops,
 * level and draw flags. The strings are `npctype`'s. */
void
app_npc_type_record(
    struct ToriRS_NpcEntityFacts const* facts,
    struct ToriRS_Npctype const* npctype,
    struct RS_EntityNpcType* out)
{
    _Static_assert(TORIRS_MENU_ACTION_SLOTS == 5, "an npc has five ops");
    out->size = facts->size;
    out->turn_speed = facts->turn_speed;
    out->idle = app_npc_type_idle(facts, npctype);
    out->name = npctype->name;
    for( int i = 0; i < 5; i++ )
        out->actions[i] = npctype->actions[i];
    out->combat_level = npctype->combat_level;
    out->alwaysontop = npctype->alwaysontop;
    out->minimap_visible = npctype->minimap_visible;
    out->interactable = npctype->interactable;
    out->no_rotation_flag = npctype->no_rotation_flag;
}

int
App_WorldNpcTypeRecord(
    struct App* app,
    int npc_type,
    int base_npc_type,
    struct RS_EntityNpcType* out)
{
    struct ToriRS_Npctype* npctype;
    struct ToriRS_NpcEntityFacts facts;

    assert(app);
    assert(out);
    npctype = npc_type >= 0 ? CacheProvider_NpctypeGet(app->provider, npc_type) : NULL;
    if( !npctype )
        return 0;
    app_npc_entity_facts(app, base_npc_type, npctype, &facts);
    app_npc_type_record(&facts, npctype, out);
    return 1;
}

void
App_WorldApplyNpcType(
    struct App* app,
    int world_idx,
    int element_id,
    int npc_type,
    int base_npc_type)
{
    struct ToriRS_Npctype* npctype;
    struct ToriRS_NpcEntityFacts facts;
    int model_mounted;

    assert(app);
    npctype = npc_type >= 0 ? CacheProvider_NpctypeGet(app->provider, npc_type) : NULL;
    if( !npctype )
    {
        /* A type to none (CHANGE_TYPE -1) or one the cache does not have:
         * the npc stays, drawing nothing (FAULTS E7: it kept the old model). */
        app_world_npc_mount_empty(app, element_id);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }
    /* Same rule as the spawn path: the rung draws the body and names the
     * ops, the shell supplies the size, turn speed and stance set.
     * See app_npc_entity_facts. */
    app_npc_entity_facts(app, base_npc_type, npctype, &facts);
    if( torirs_env_anim_debug() )
        TORIRS_LOG(
            "npc_retype: world_idx=%d element=%d type=%d\n", world_idx, element_id, npc_type);

    model_mounted = app_world_npc_mount_body(app, element_id, npc_type, npctype);

    /* The type and its facts: the shared rule (game/rs_entity_apply.h), the
     * one the headless client applies too. What the server set on the npc
     * stays (WORLD_NPC_OVERRIDE_*). */
    {
        struct RS_EntityNpcType record;

        app_npc_type_record(&facts, npctype, &record);
        RS_EntityApply_NpcRetyped(app->world, world_idx, npc_type, &record);
    }
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&app->world->entities.npc, world_idx);
        /*
         * A newly-added NPC reaches its ready pose through
         * app_world_spawn_npc_now, but a revision-239 CHANGE_TYPE keeps the
         * same scene element.  Rebind the replacement type's ready sequence
         * here as well, so the element does not spend a frame (and an
         * async-load gap) driven by the former type's idle.
         *
         * Only when there is no transient animation running, though.  That is
         * the other half of the rule World_NpcSetType now states: a one-shot
         * survives a transmog, and unconditionally stamping the new readyanim
         * on top of it would put the stomp back one layer up — which is
         * exactly how the Queen Black Dragon's return-to-sleep kept being
         * erased.  When a primary track is live, the next
         * app_world_apply_entity_anim_tracks binds it onto the new model, and
         * the readyanim takes over on its own when the sequence ends.
         *
         * This is intentionally general rather than familiar-specific.  The
         * regular entity sync will take over with the new idle/walk state on
         * the next world tick, just as it does after a normal spawn.
         */
        int const primary_live = npc && npc->animation.primary.anim_id != (uint16_t)-1 &&
                                 npc->animation.primary.anim_id != 0;

        if( model_mounted && !primary_live && element_id >= 0 &&
            ToriDraw_SceneElementIsLive(app->scene, element_id) )
            app_world_apply_seq(app, element_id, facts.readyanim);
        if( npc )
        {
            /* A body customisation outlives the transformation (deob: the
             * override is kept on the npc, not the type): mount it over the
             * type's body just mounted. */
            if( npc->body_custom.active )
                npc->body_serial++;
            /* The type's body, when it is not resident yet: an npc the
             * server named waits for it on the parallel queue. */
            if( npc->server_slot >= 0 )
                App_EntityNpcBodyWant(app, world_idx);
            /* The drawn type changed; base_npc_id -- the multinpc shell --
             * did not. A plugin keyed on the shell, which is how anything
             * tagging an npc has to be keyed, keeps its tag across this. */
            /* DRIVE_STAMP: npc_retype -- a=npc slot b=npc_id c=base_npc_id.
             * The drawn type changed and the multinpc shell did not, so a
             * verb keyed on the shell keeps matching. Unconditional, unlike
             * the plugin-host snapshot below. */
            App_DriveEvent(app, RS_EVENT_NPC_RETYPE, world_idx, npc_type, base_npc_type, 0);
            if( app->plugins )
            {
                struct ToriRS_NpcSnapshot retyped;
                app_plugin_fill_npc(app, npc, &retyped);
                PluginHost_NpcRetype(app->plugins, &retyped);
            }
            if( torirs_env_net_debug() )
                TORIRS_ERR(
                    "entity_sync: npc type replacement=%d element=%d tile=%d,%d size=%d "
                    "model=%s\n",
                    npc_type,
                    element_id,
                    npc->grid_position.x,
                    npc->grid_position.z,
                    npc->size,
                    model_mounted ? "installed" : "missing");
        }
    }
    app_sync_textures(app);
    RedrawRequest_Raise(&app->redraw_request);
}

/* NpcBodyLand's half of a retype: the body that was on the wire is resident
 * now, so build it and mount it, and bind the type's ready pose when no
 * action track is live -- and nothing else. Re-applying the whole type here
 * (App_WorldApplyNpcType) reverted every NAME_CHANGE, BAS_CHANGE and
 * LEVEL_CHANGE the server sent after the spawn, and stamped a second
 * npc_retype event a tick or more after the op, which scriptrun never sees
 * (live lane audit, 2026-10-10). The type's fields were applied with the op. */
void
App_WorldNpcBodyLanded(
    struct App* app,
    int world_idx,
    int element_id,
    int npc_type,
    int base_npc_type)
{
    struct ToriRS_Npctype* npctype;
    struct ToriRS_NpcEntityFacts facts;
    struct WorldEntity_NPC* npc;
    int primary_live;

    assert(app);
    assert(app->world);
    npctype = CacheProvider_NpctypeGet(app->provider, npc_type);
    if( !npctype )
        return;
    if( !app_world_npc_mount_body(app, element_id, npc_type, npctype) )
        return;
    npc = World_EntityPoolGet(&app->world->entities.npc, world_idx);
    /* The server's body customisation goes back over the type's body just
     * mounted, as the retype does (FAULTS E3: a body landing after a
     * BODY_CUSTOM replaced it with the type's). */
    if( npc && npc->body_custom.active )
        npc->body_serial++;
    primary_live = npc && npc->animation.primary.anim_id != (uint16_t)-1 &&
                   npc->animation.primary.anim_id != 0;
    if( !primary_live && npc && element_id >= 0 && ToriDraw_SceneElementIsLive(app->scene, element_id) )
    {
        app_npc_entity_facts(app, base_npc_type, npctype, &facts);
        app_world_apply_seq(app, element_id, npc->idle_animations.readyanim > 0
                                                 ? npc->idle_animations.readyanim
                                                 : facts.readyanim);
    }
}

/*
 * Bring a just-mounted model to the pose the element is already holding.
 *
 * `ToriDraw_SceneElementSetModel` mounts a model at its BIND pose, and the
 * renderer poses it later in the same frame (torirs_frame's
 * ApplyAnimationResolved, and each backend's own call). In between, the model's
 * bounds cylinder is the bind pose's -- and that cylinder is the ONLY thing
 * `app_entity_model_height` reads, so it is what the overhead prayer icons, the
 * overhead chat line, the hint arrow and the health bar all hang off.
 *
 * That gap is visible because a headicon rides the APPEARANCE block: turning an
 * overhead prayer on is a model swap. The frame the prayer was enabled measured
 * the bind pose and every frame after it measured the animated one, so the icon
 * appeared at one height and snapped to another a frame later -- a jump the
 * reference cannot make, because it takes `height` from the model it has just
 * animated (ClientPlayer.getTempModel: `this.height = model.minY` after
 * getTempModel2 has applied the frame).
 *
 * It costs one extra pose per model swap and nothing per frame: the renderer's
 * own call arrives at a model already at that frame and skips.
 *
 * NPCs swap too, and far more often: a transformation, and above all an
 * attached graphic, whose merged model is rebuilt on every spot frame
 * (app_entity_sync.c). Unposed, each rebuild drew one frame of the bar at the
 * bind pose's height -- 60 px off on a greater demon, every fourth frame for
 * as long as a sanguinesti impact sat on it.
 */
void
app_element_pose_after_model_swap(
    struct App* app,
    int element_id)
{
    struct ToriDraw_SceneElement* element;

    assert(app);
    assert(app->scene);
    assert(element_id >= 0);

    element = ToriDraw_SceneElementGet(app->scene, element_id);
    assert(element);
    /* An element with no bound track is not posed by anything, so its mounted
     * bind pose IS the pose the renderer draws. */
    if( !element->animation )
        return;
    ToriDraw_SceneElementApplyAnimation(app->scene, element_id, true, element->anim_frame);
}

/*
 * Team-cape id carried by these slots (reference
 * ClientPlayer.decodeAppearance: while reading the 12 worn slots it keeps the
 * ObjType.team of every equipped obj, so the LAST non-zero one wins).
 *
 * Resolved off resident objtypes, which is safe only where the body was just
 * built from the same slots: the build refuses an appearance whose configs are
 * not all resident.
 */
static int
app_appearance_team(
    struct App* app,
    int const slots[APPEARANCE_SLOT_COUNT])
{
    int team = 0;

    for( int s = 0; s < APPEARANCE_SLOT_COUNT; s++ )
    {
        int obj_id = Appearance_SlotObj(slots[s]);
        struct ToriRS_Objtype const* obj;
        if( obj_id < 0 )
            continue;
        obj = CacheProvider_ObjtypeGet(app->provider, obj_id);
        assert(obj);
        if( obj->team != 0 )
            team = obj->team;
    }
    return team;
}

/*
 * The body the player wants right now: the appearance, with the held-item
 * override of a playing primary seq folded in (reference
 * ClientPlayer.getSequencedModel via SeqType.replaceheldleft/right, opcodes
 * 6/7 -- a woodcutting or mining seq swaps the worn item for an obj that is
 * not part of the appearance), in slot 5 (left) / slot 3 (right).
 */
static void
app_player_wanted_body(
    struct App* app,
    struct WorldEntity_Player const* player,
    int slots[12])
{
    struct WorldEntityFacet_Animation const* anim = &player->animation;

    memcpy(slots, player->appearance.slots, sizeof(player->appearance.slots));
    if( anim->primary.anim_id != (uint16_t)-1 && anim->primary.anim_id != 0 &&
        anim->primary.delay == 0 )
    {
        struct ToriDraw_Animation* prim =
            ToriDraw_SceneAnimationGet(app->scene, anim->primary.anim_id);
        if( prim && prim->frame_count > 0 )
        {
            /* Cache-sourced appearance slots -- converted here so the override
             * is in the same vocabulary as the appearance it overwrites. */
            if( prim->replaceheldright >= 0 )
                slots[3] = Appearance_FromCacheValue(prim->replaceheldright);
            if( prim->replaceheldleft >= 0 )
                slots[5] = Appearance_FromCacheValue(prim->replaceheldleft);
        }
    }
}

/*
 * A transmogged player's body: the npc's own model, nothing of the player's.
 *
 * Reference: LostCity ClientPlayer.ts getTempModel2 (`if (this.transmog !=
 * null) return this.transmog.getTempModel(...)`) and the 2019 deob
 * PlayerAppearance.getModel / getModelData (`if (npcTransformId != -1) return
 * getNpcDefinition(npcTransformId).getModel(...)`): the npc type's models,
 * recolours and scale, with no player colour, no worn item and no held-item
 * swap. NpcType.getModel transforms a multinpc first and is asked on every
 * draw, so the chain is resolved here, each frame, under this client's vars.
 * The decode leaves the worn-item team at 0 (its loop breaks on the 0xffff
 * entry before the team read), and so does this.
 *
 * Like the slot body, nothing is mounted until it is whole: the element keeps
 * its last body while PlayerTransmogLand (game/task_entity_assets.c) fetches
 * the npc config and models.
 */
static void
app_world_reconcile_player_transmog(
    struct App* app,
    struct WorldEntity_Player* player)
{
    struct ToriRS_Npctype* npctype;
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle hnd;
    int drawn;

    assert(app);
    assert(player);
    assert(player->transmog_npc_id >= 0);

    /* The shell's config is not in yet: keep the last body. */
    if( !CacheProvider_NpctypeHas(app->provider, player->transmog_npc_id) )
        return;
    drawn = App_NpctypeResolveMultiId(app, player->transmog_npc_id);
    if( drawn < 0 )
    {
        /* The multinpc selects nothing: NpcType.getModel answers null and
         * the reference draws no player at all. */
        if( player->body.npc_id == WORLD_PLAYER_BODY_HIDDEN )
            return;
        model = ToriDraw_ModelNew(0, 0, 0);
        assert(model);
        ToriDraw_ModelSetBoundsCylinder(model);
        drawn = WORLD_PLAYER_BODY_HIDDEN;
    }
    else
    {
        if( drawn == player->body.npc_id )
            return;
        npctype = CacheProvider_NpctypeGet(app->provider, drawn);
        /* A rung of the chain is still cold. */
        if( !npctype )
            return;
        if( npctype->models_count <= 0 )
        {
            model = ToriDraw_ModelNew(0, 0, 0);
            assert(model);
            ToriDraw_ModelSetBoundsCylinder(model);
        }
        else
        {
            if( !app_world_npc_models_resident(app, npctype) )
                return;
            model = app_world_build_npc_model(app, drawn, npctype);
            if( !model )
            {
                /* Resident models that do not build: the same failure the
                 * npc retype logs, and the element keeps the last body. */
                TORIRS_ERR("player_transmog: npc %d models failed to build\n", drawn);
                return;
            }
            app_model_apply_import_render_flags(model, app_npc_wants_zbuffer(drawn, npctype));
        }
        /* Still a player to the client [class52.method1206], whatever it is
         * drawn as. */
        app_model_apply_rszbuf_two_pass(model, true);
    }
    if( !ToriDraw_SceneElementIsLive(app->scene, player->element_id) )
    {
        ToriDraw_ModelFree(model);
        return;
    }

    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    ToriDraw_SceneElementSetModel(app->scene, player->element_id, hnd);
    app_element_pose_after_model_swap(app, player->element_id);

    player->body.npc_id = drawn;
    player->team = 0;
    app_sync_textures(app);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * TORIRS_HELD_DEBUG: one line each time a player's wanted body changes from
 * the one it wears -- the primary seq, its delay, the two hand slots wanted
 * and worn -- and whether the parts are resident. Printed once per distinct
 * (player, wanted hands, worn hands), not every frame the body waits.
 */
static int
app_held_debug_enabled(void)
{
    static int enabled = -1;

    if( enabled < 0 )
        enabled = getenv("TORIRS_HELD_DEBUG") != NULL;
    return enabled;
}

static void
app_held_debug(
    struct App* app,
    struct WorldEntity_Player const* player,
    int const slots[12])
{
    static int last[5] = { -1, -1, -1, -1, -1 };
    int key[5];

    if( !app_held_debug_enabled() )
        return;
    key[0] = player->element_id;
    key[1] = slots[3];
    key[2] = slots[5];
    key[3] = player->body.slots[3];
    key[4] = player->body.slots[5];
    if( memcmp(key, last, sizeof(key)) == 0 )
        return;
    memcpy(last, key, sizeof(key));
    fprintf(
        stderr,
        "held: cycle=%d element=%d seq=%d delay=%d want r=%d l=%d worn r=%d l=%d "
        "appearance_resident=%d wanted_resident=%d\n",
        (int)app->world->cycle,
        player->element_id,
        player->animation.primary.anim_id == (uint16_t)-1 ? -1 : (int)player->animation.primary.anim_id,
        (int)player->animation.primary.delay,
        slots[3],
        slots[5],
        player->body.slots[3],
        player->body.slots[5],
        PlayerModel_AppearanceResident(app->provider, player->appearance.slots, player->gender),
        PlayerModel_AppearanceResident(app->provider, slots, player->gender));
}

/*
 * A wanted body the reconcile cannot build: fetch what it lacks.
 *
 * The fetches that bring a body's parts are asked for when something NAMES
 * them -- the appearance block (PlayerBodyLand), the seq that swaps an obj
 * into the hands (PlayerHeldLand) -- and land long before the body is built
 * again. In between, the parts can LEAVE the provider: the model cache keeps
 * only the most recently used at each world build
 * (CacheProvider_TrimDerivedCaches), and a body merged into one model never
 * touches its source models again; a live content reload drops every obj
 * record (CacheProvider_InvalidateArchive). Nothing named them since, so
 * nothing asked again, and the body could never be rebuilt: a phone session
 * hours long swung its pickaxe and its axe with an empty hand (2026-11-29) --
 * the seq's held obj fetched and resident, the appearance under it not, so
 * the last whole body, empty-handed, stayed on.
 *
 * So the reconcile, which is where "this body cannot be built" is known, asks
 * for the appearance and the wanted body itself. Through
 * EntityAssets_WantPlayerBody: nothing when resident, nothing when the same
 * fetch is in flight, and every part one assets-table entry shared with any
 * other fetch. Asked once per distinct (wanted body, appearance, gender,
 * drop revision): a fetch that lands and leaves a part missing (a record the
 * cache does not hold) is not asked again every frame, and a part evicted
 * after it landed moves the revision and is.
 */
static void
app_player_body_ask(
    struct App* app,
    struct WorldEntity_Player* player,
    int const slots[12])
{
    uint64_t const drops = CacheProvider_AssetDropRevision(app->provider);

    assert(app);
    assert(player);
    assert(slots);
    if( player->body_ask.asked && player->body_ask.drop_revision == drops &&
        player->body_ask.gender == player->gender &&
        memcmp(player->body_ask.slots, slots, sizeof(player->body_ask.slots)) == 0 &&
        memcmp(player->body_ask.appearance,
               player->appearance.slots,
               sizeof(player->body_ask.appearance)) == 0 )
        return;
    player->body_ask.asked = 1;
    player->body_ask.drop_revision = drops;
    player->body_ask.gender = player->gender;
    memcpy(player->body_ask.slots, slots, sizeof(player->body_ask.slots));
    memcpy(player->body_ask.appearance, player->appearance.slots, sizeof(player->body_ask.appearance));

    (void)EntityAssets_WantPlayerBody(app, player->appearance.slots, player->gender, NULL, 0);
    if( memcmp(slots, player->appearance.slots, sizeof(player->appearance.slots)) != 0 )
        (void)EntityAssets_WantPlayerBody(app, slots, player->gender, NULL, 0);
    if( app_held_debug_enabled() )
        fprintf(
            stderr,
            "held: asked cycle=%d element=%d r=%d l=%d drop_revision=%llu\n",
            (int)app->world->cycle,
            player->element_id,
            slots[3],
            slots[5],
            (unsigned long long)drops);
}

void
app_world_reconcile_player_body(
    struct App* app,
    struct WorldEntity_Player* player)
{
    int slots[12];
    struct ToriDraw_Model* model;
    struct ToriDraw_ModelHandle hnd;

    assert(app);
    assert(player);

    /* Player.transformedSize(): the transmog npc type's size -- the type the
     * appearance names, not the multinpc rung it resolves to (deob
     * `getNpcDefinition(npcTransformId).size`) -- or 1. Read by the next
     * placement (World_PlayerPathJump), so a config still loading answers 1,
     * as a missing definition would. */
    player->transmog_size = 1;
    if( player->transmog_npc_id >= 0 )
    {
        /* NULL: the npc config is not resident yet (CacheProvider_NpctypeHas
         * is the same lookup). */
        struct ToriRS_Npctype* shell =
            CacheProvider_NpctypeGet(app->provider, player->transmog_npc_id);
        if( shell && shell->size > 1 )
            player->transmog_size = shell->size;
    }

    if( player->transmog_npc_id >= 0 )
    {
        app_world_reconcile_player_transmog(app, player);
        return;
    }

    app_player_wanted_body(app, player, slots);
    /* A body still built from an npc is never the wanted one, whatever the
     * slots say: the transmog ended and the player's own body goes back. */
    if( player->body.npc_id == WORLD_PLAYER_BODY_FROM_SLOTS &&
        memcmp(slots, player->body.slots, sizeof(slots)) == 0 &&
        memcmp(player->appearance.colors, player->body.colors, sizeof(player->body.colors)) ==
            0 &&
        player->gender == player->body.gender )
        return;
    app_held_debug(app, player, slots);

    /* Not yet while any part is still loading (PlayerBodyLand /
     * PlayerHeldLand are fetching it): the element keeps the last whole body,
     * and the next frame looks again. The appearance itself must be whole too
     * when a held item stands in for part of it -- the team below reads its
     * configs, and the override ends back on it. A part that is not resident
     * and that no fetch is bringing is asked for here: see
     * app_player_body_ask. */
    if( !PlayerModel_AppearanceResident(app->provider, player->appearance.slots, player->gender) ||
        !PlayerModel_AppearanceResident(app->provider, slots, player->gender) )
    {
        app_player_body_ask(app, player, slots);
        return;
    }
    model = PlayerModel_BuildFromAppearance(
        app->provider, slots, player->appearance.colors, player->gender);
    if( !model )
        return;
    app_model_apply_rszbuf_two_pass(model, true);
    if( !ToriDraw_SceneElementIsLive(app->scene, player->element_id) )
    {
        ToriDraw_ModelFree(model);
        return;
    }

    /* SceneElementSetModel disposes the previous model; the element's
     * animation binding survives, so the current seq keeps driving the new
     * model. */
    memset(&hnd, 0, sizeof(hnd));
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = model;
    ToriDraw_SceneElementSetModel(app->scene, player->element_id, hnd);
    app_element_pose_after_model_swap(app, player->element_id);
    if( app_held_debug_enabled() )
    {
        struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(app->scene, player->element_id);
        fprintf(
            stderr,
            "held: mounted cycle=%d element=%d r=%d l=%d bound_anim=%p anim_frame=%d\n",
            (int)app->world->cycle,
            player->element_id,
            slots[3],
            slots[5],
            (void*)el->animation,
            (int)el->anim_frame);
    }

    memcpy(player->body.slots, slots, sizeof(slots));
    memcpy(player->body.colors, player->appearance.colors, sizeof(player->body.colors));
    player->body.gender = player->gender;
    player->body.npc_id = WORLD_PLAYER_BODY_FROM_SLOTS;
    /* Every obj config of the appearance is resident (checked above). */
    player->team = app_appearance_team(app, player->appearance.slots);
    /* An npc mirroring the local player draws this body too. */
    if( player == app_local_player(app) )
        App_WorldNpcMirrorsRemount(app);
    app_sync_textures(app);
    RedrawRequest_Raise(&app->redraw_request);
}

void
App_WorldApplyPlayerAppearance(
    struct App* app,
    int world_idx,
    struct PktPlayerAppearance const* appearance)
{
    assert(app);
    assert(appearance);

    /* The entity already holds it (RS_EntityApply_PlayerAppearance: slots,
     * colours, stances, name, headicons, the transmog npc). Data only: the
     * body is derived from it by app_world_reconcile_player_body on the next
     * frame, once whole. */
    {
        /* Local player's real name now known: sync it to the chatbox so the
         * public-chat local echo shows the login name instead of the default
         * "Player". The reference echoes with this.localPlayer.name
         * (Client.ts:3405-3417); the server echoes the same name through
         * PLAYER_INFO CHAT, so the two must match. */
        if( appearance->name[0] )
        {
            int local_idx = -1;
            if( RS_EntitySync_FindPlayer(
                    &app->esync,
                    app->esync.local_pid >= 0 ? app->esync.local_pid : 2047,
                    &local_idx,
                    NULL) &&
                local_idx == world_idx )
            {
                strncpy(app->chat.username, appearance->name, sizeof(app->chat.username) - 1);
                /* Same string to the CS2 host, which answers CHAT_PLAYERNAME
                 * with it — clientscript 223 builds the chatbox input line
                 * from that op, so the two spellings have one source. */
                snprintf(
                    app->host.local_player_name,
                    sizeof(app->host.local_player_name),
                    "%s",
                    appearance->name);
            }
        }
    }
    RedrawRequest_Raise(&app->redraw_request);
}
