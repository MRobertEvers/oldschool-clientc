/*
 * The per-frame world step and the entity-removed drain.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "mem/torirs_mem.h"

/* The CPU texture animation's rotate buffer (app_world_frame). */
static int* g_tex_anim_scratch;

void
app_world_frame_free(void)
{
    /* No worker builds a world any more: the default palette, which that reads. */
    ToriDraw_EndBrightness();
    ToriMem_Free(ToriMem_Render(), g_tex_anim_scratch);
    g_tex_anim_scratch = NULL;
}

/* Private to this unit, declared up front so definition order is free. */
static int
app_texture_anim_on_cpu(const struct App* app);

/* Apply queued WorldEventKind_EntityRemoved: free the DYNAMIC scene element.
 * Must run before World_ResetSceneAlloc (which asserts the queue is empty) and
 * after bulk despawns in App_WorldRebuildShift — silent drops used to orphan
 * elements across ClearPool(STATIC) and climb the scene id high-water mark.
 * Parameterized over the world because every view's World feeds the one shared
 * scene: a boat view drains its own queue through here before its deck rebuild
 * (SAILING_PLAN C2), the root through the wrapper below. */
void
App_WorldDrainEntityRemovedFor(
    struct App* app,
    struct World* world)
{
    int count;

    assert(app);
    assert(world);

    count = World_EventsCount(world);
    for( int i = 0; i < count; i++ )
    {
        const struct World_Event* ev = World_EventsPeek(world, i);
        if( ev->kind == WorldEventKind_EntityRemoved && ev->element_id >= 0 )
        {
            /* An npc's removal carries the npc as it was (World_EmitNpcRemoved):
             * the pool slot is released when the removal is queued and may
             * already belong to someone else here. Every OTHER removal -- a
             * player, a projectile, a graphic, a ground stack, a loc -- has
             * none, and is not an npc despawn: it was reported as one, with
             * -1 for the npc (FAULTS E5). */
            struct WorldEntity_NPC const* going = ev->removed_npc;
            if( going )
            {
                /* DRIVE_STAMP: npc_despawn -- a=npc slot b=npc_id. The server
                 * slot, as stated (it stamped the element id, FAULTS E10). */
                APP_DRIVE_EVENT(app, RS_EVENT_NPC_DESPAWN, going->server_slot, going->npc_id, 0, 0);
                if( app->plugins )
                {
                    struct ToriRS_NpcSnapshot snap;
                    app_plugin_fill_npc_for_world(app, world, going, &snap);
                    PluginHost_NpcDespawn(app->plugins, &snap);
                }
            }
            app_entity_spotanim_drop(app, ev->element_id);
            app_seq_bind_pending_drop(app, ev->element_id);
            if( app->scene )
                ToriDraw_SceneElementRemove(app->scene, ev->element_id);
        }
        else if( ev->kind == WorldEventKind_AnimFrameSound )
            app_world_anim_frame_sound(app, ev->seq_id, ev->frame, ev->x, ev->z);
        else if( ev->kind == WorldEventKind_SeqWanted )
            app_request_entity_seq(app, ev->seq_id);
        else if( ev->kind == WorldEventKind_SpotanimStarted && ev->element_id >= 0 && app->scene )
        {
            /* The delayed map spotanim parked by its body task (app_tasks_effects.c)
             * is drawing for the first time this cycle: rewind to frame 0 and
             * hand it back to the per-element tick.
             *
             * The rewind is not redundant with parking it. A sequence that was
             * not resident at spawn binds later through seq_bind_pending, and
             * that path catches the animation up by (now - start_cycle) — a
             * span measured from SPAWN, which for a delayed spotanim is the
             * wrong origin and can land it mid-sequence or past the end. Frame
             * 0 here is what makes the start independent of when the seq
             * happened to load. */
            struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(app->scene, ev->element_id);
            if( el && el->anim_external )
            {
                el->anim_frame = 0;
                el->anim_cycle = 0;
                ToriDraw_SceneElementSetAnimExternal(app->scene, ev->element_id, false);
            }
        }
    }
    World_EventsClear(world);
}

void
App_WorldDrainEntityRemoved(struct App* app)
{
    assert(app);
    /* No world before the first root rebuild is a legitimate boot state, not
     * a caller bug — the drain is simply a no-op then. */
    if( !app->world )
        return;
    App_WorldDrainEntityRemovedFor(app, app->world);
}

/*
 * Whether the water and lava texels are scrolled on the CPU this cycle.
 *
 * The GPU renderers (GLES2, GL3, D3D9) animate a texture in the shader from a
 * per-vertex scroll rate and the scene's scroll_cycles; they upload the texels once and
 * never read them again, so ToriDraw_TextureMapAnimate's per-cycle rotate of
 * every animated texture (128 KB of traffic per 128x128 texture) was dead
 * work on those lanes. The software rasteriser samples the texels directly
 * and still needs it. TORIRS_TEXANIM_CPU=1 forces the scroll on every lane
 * (the control arm on a GPU lane). Read once.
 */
static int
app_texture_anim_on_cpu(const struct App* app)
{
    static int forced = -1;

    assert(app);
    if( forced < 0 )
    {
        char const* v = getenv("TORIRS_TEXANIM_CPU");

        forced = (v && v[0] == '1') ? 1 : 0;
    }
    if( forced )
        return 1;
    return !RenderMode_RendererAnimatesTextures(&app->render_mode);
}

void
app_world_frame(
    struct App* app,
    int cycles,
    float frame_cycles)
{
    struct World* world = app->world;

    /*
     * World entities (sailing, SAILING_PLAN C1): one interpolation step for
     * every live view's boats — root first, nested views via the worklist —
     * with heights re-sampled from the terrain under each hull.
     *
     * Ahead of the world gate, not behind it, because this call is what
     * advances the cycle clock that WORLDENTITY_INFO stamps its targets
     * with. The deob bumps client.field742 unconditionally in doCycle; gate
     * it and a rebuild — exactly when boats are arriving — freezes the clock
     * while packets keep stamping targets against it, so every segment that
     * lands during the gap shares one enqueue cycle and the whole backlog
     * expires the instant the clock moves again. The walk below is a no-op
     * when no entity is live, which is the boot case this gate covers.
     */
    Wevs_Frame(&app->wevs, frame_cycles, &app->worldviews);
    /* The bob rides the same clock Wevs_Frame just advanced. */
    app_wev_advance_bobs(app);

    if( !WorldLoadState_Active(&app->world_load) || !app->world_views.emit_valid || !world )
        return;

    /* Mirror the local pid so the render cycle's dynamic pass can register the
     * local player first (reference addPlayers(true) precedence). */
    world->local_pid = app->esync.local_pid;
    /* The seqs and spotanims this frame's tasks made resident, in World's
     * table before the cycle reads them. */
    App_WorldSeqSync(app);
    /* A varp a client script wrote (or one the pump has not flushed yet):
     * the npcs it retypes are drawn as their new rung this frame. */
    App_EntityNpcRetypeFlush(app);

    /*
     * Movement, then the cycle work -- rev-239's steady-state order, where a
     * rendered frame runs client.method2324 -> method1894 and the logic loop
     * then runs method3606 -> method3520 for the cycles that elapsed.
     *
     * Movement is integrated here rather than inside World_Cycle because one
     * call of this covers however much of a 20ms cycle the frame actually
     * took. Advancing per whole cycle instead rounds every frame's travel down,
     * which is what made a player following a moving NPC drift back and then
     * lurch forward. Ahead of World_Cycle so the painter dynamics it publishes
     * describe where the actors are now, not where they were a frame ago.
     */
    World_MoversAdvance(world, frame_cycles);
    /* Membership before registration (SAILING_PLAN C5.1): the actors have just
     * been moved, and the paint pass after World_Cycle has to already know which of
     * them belong to a deck rather than to the mainland. */
    app_wev_route_actors(app);
    app_effects_curves_give(app, world, cycles);
    World_Cycle(world, cycles);
    app_world_sync_actor_spotanims(app);
    WorldPaint_RegisterDynamics(app->world_builder->paint);
    app_wev_cycle_views(app, cycles);
    App_WorldDrainEntityRemoved(app);

    app_world_sync_positions(app);
    /* Exactly one of these does anything: the follow cam returns early while a
     * cutscene is up, and the cinema cam returns early when one is not. A
     * CAM_SMOOTHRESET's glide is the follow cam's. */
    /* Per attached view (the runner camera split): each camera follows the
     * same player its own way, and a cutscene's scripted camera -- cam_script,
     * shared -- takes every one of them (owner decision 2). */
    /* The scripted camera walks once a 20 ms cycle, as client.java's doCycle
     * (method2548) walks it, so its pace is the game's and not the frame
     * rate's: `cycles` steps here, none on a frame that ran no cycle. The
     * shake's sine advances on the same clock (`field1013[i]++`). */
    for( int c = 0; c < cycles; c++ )
        CamScript_ShakeAdvance(&app->cam_script);
    /* One roll a frame, before anything of the frame is projected: the picture,
     * what is drawn over it and every view of it stand on the same one
     * (App_WorldPictureCamera). Rolled whether or not the frame is drawn. */
    CamScript_RollShake(&app->cam_script);
    CamScript_GlideFrameBegin(&app->cam_script);
    for( int view = 0; view < app->world_views.split.view_count; view++ )
    {
        app->world_views.frame = &app->world_views.views[view];
        app_world_camera_cinema(app, cycles);
        app_world_camera_follow(app, cycles, frame_cycles);
    }
    app_world_camera_smooth_reset_end(app);
    app->world_views.frame = App_RunnerView(app);
    /* Publish the orbit angles to the CS2 host (CAM_GETANGLE_XA/YA, CAM_GETYAW)
     * and take back anything CAM_FORCEANGLE snapped since the last tick. Both
     * sides speak the reference's orbitCameraPitch/Yaw units, which is what
     * app->world_views.frame->orbit.pitch and app->world_views.frame->orbit.yaw already hold, so no conversion is
     * involved. Order matters: mirror first, then apply a force, so a snap issued this tick is not
     * read back as "the camera moved there on its own". */
    /* CAM_GETANGLE / CAM_GETYAW answer for the PRESENTED view (what the
     * player sees; the only view headless). A CAM_FORCEANGLE takes every
     * view, as every scripted camera does. */
    RS_CS2Host_SetCameraAngles(
        &app->host, App_PresentedView(app)->orbit.pitch, App_PresentedView(app)->orbit.yaw);
    {
        int forced_pitch, forced_yaw;
        if( RS_CS2Host_TakeCameraForce(&app->host, &forced_pitch, &forced_yaw) )
        {
            for( int view = 0; view < app->world_views.split.view_count; view++ )
            {
                app->world_views.views[view].orbit.pitch = forced_pitch;
                app->world_views.views[view].orbit.yaw = forced_yaw & 0x7ff;
                app->world_views.views[view].orbit.pitch_velocity = 0;
                app->world_views.views[view].orbit.yaw_velocity = 0;
            }
        }
    }
    /* Lit colours back on every tinted body before anything below reads or
     * snapshots one (app_entity_sync.c, player TINT); the npc fade's alphas
     * first, as it went on last. */
    app_world_revert_npc_transparency(app);
    app_world_revert_player_tints(app);
    app_world_sync_entity_animations(app);
    /*
     * TORIRS_ELEMENT_ALIAS_CHECK=1: assert that no two live world entities
     * reference the same scene element.
     *
     * Scene element ids are recycled, and three separate subsystems key off
     * them -- the model (EntitySpotanim), the animation (AppSeqBindPending)
     * and the POSITION written every frame from the entity that owns the
     * element. If a despawn ever leaves an entity holding an id that has since
     * been handed to somebody else, both write to it: the survivor's model gets
     * swapped, its animation replaced, and it is dragged around by the other
     * entity's movement. "I called my familiar and the Queen's head moved with
     * me" is that last symptom. The first two are fixed by identity checks; this
     * detector is what proves whether the underlying aliasing still happens.
     */
    if( app->world && torirs_env_element_alias_check() )
    {
        struct World_EntityPool* pools[2] = { &app->world->entities.player,
                                              &app->world->entities.npc };
        static int seen_element[8192];
        static int seen_kind[8192];
        static int stamp = 0;
        stamp++;
        for( int k = 0; k < 2; k++ )
        {
            for( int i = World_EntityPoolHead(pools[k]); i != WORLD_ENTITY_NIL;
                 i = World_EntityPoolNext(pools[k], i) )
            {
                /* Both entity structs open with `int element_id`. */
                int const el = *(int const*)World_EntityPoolGet(pools[k], i);
                if( el < 0 || el >= (int)(sizeof(seen_element) / sizeof(seen_element[0])) )
                    continue;
                if( seen_element[el] == stamp )
                    TORIRS_LOG(
                        "element_alias: element=%d claimed by TWO live entities "
                        "(kinds %d and %d) -- position/model/anim will fight\n",
                        el,
                        seen_kind[el],
                        k);
                seen_element[el] = stamp;
                seen_kind[el] = k;
            }
        }
    }
    app_world_sync_npc_bodies(app);
    app_world_sync_entity_spotanims(app);
    /* Last: the tint goes onto whatever body (or body + graphic) is mounted. */
    app_world_sync_player_tints(app);
    app_world_sync_npc_tints(app);
    app_world_sync_npc_transparency(app);
    app_world_sync_player_transparency(app);

    /* Expire P_LOCMERGE markers once the ride window ends. */
    {
        struct World_EntityPool* pool = &world->entities.player;
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Player* p = World_EntityPoolGet(pool, i);
            if( !p || p->loc_merge_id < 0 )
                continue;
            if( world->cycle < p->loc_start_cycle || world->cycle >= p->loc_stop_cycle )
                p->loc_merge_id = -1;
        }
    }

    for( int c = 0; c < cycles; c++ )
        app_world_tick_animations(app);

    /* Texture scroll (water/lava): dat2 texture defs carry direction/speed;
     * the map advances them per elapsed cycle (v1 runescape.c:3893). Counted
     * here for every renderer, so water runs at one speed whatever draws it
     * and however many frames are drawn. */
    if( cycles > 0 )
        ToriDraw_SceneTexState(app->scene)->scroll_cycles += (uint32_t)cycles;
    if( cycles > 0 && app_texture_anim_on_cpu(app) )
    {
        struct ToriDraw_TextureState* tex_state = ToriDraw_SceneTexState(app->scene);
        /* The rotate buffer is the caller's now -- see the header. Made the
         * first time textures animate on the CPU and kept (every cycle needs
         * it); a lane that never animates them carries none of its 64 KB.
         * app_world_frame_free ends it. */
        if( !g_tex_anim_scratch )
        {
            g_tex_anim_scratch = ToriMem_Alloc(
                ToriMem_Render(), TORIDRAW_TEXTURE_ANIM_SCRATCH_INTS * sizeof(*g_tex_anim_scratch));
            assert(g_tex_anim_scratch);
        }
        int* const tex_anim_scratch = g_tex_anim_scratch;
        if( tex_state )
            ToriDraw_TextureMapAnimate(
                &tex_state->texture_map,
                cycles,
                tex_anim_scratch,
                TORIDRAW_TEXTURE_ANIM_SCRATCH_INTS);
    }

    RedrawRequest_Raise(&app->redraw_request);
}
