/*
 * Building the entity overlays: health bars, hitsplats, headicons, overhead
 * chat, and their anchors.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_scroll.h"

/**
 * The three anchor points an overlay's band chooses between
 * (`Client::GetAllOverlayPositions`): the top of the subject, its middle, and
 * its feet. Screen pixels.
 *
 * `subject_live` and `ok` are deliberately two answers, not one. An npc that
 * is merely behind the camera does not project, and treating that as "the
 * subject has gone" reaped every overlay the moment its npc left the view --
 * which, with the global npc-add trigger giving every npc a name plate, meant
 * the whole table churned back to index 0 every frame.
 */
struct AppOverlayPos
{
    bool subject_live;
    bool ok;
    int top_x;
    int top_y;
    int mid_x;
    int mid_y;
    int foot_x;
    int foot_y;
};

/* Private to this unit, declared up front so definition order is free. */
static int
app_overlay_name_font(struct App* app);
static int
app_overlay_build_entity(
    struct App* app,
    int element_id,
    bool chat_shown,
    bool splats,
    struct WorldEntityFacet_Combat const* combat,
    struct WorldEntityFacet_DrawPosition const* draw_position,
    struct WorldEntityFacet_ViewPlacement const* placement,
    int actor_level,
    int font_id,
    int hitmarks_scene,
    int type_height,
    struct WorldEntityFacet_Animation const* animation,
    int footprint);
static struct AppOverlayPos
app_overlay_anchor(
    struct App* app,
    struct RS_Overlay const* item,
    int32_t overlay_node);

/*
 * The overhead health bar, as the rev-239 client draws it.
 *
 * Three things the old two-rectangle version got wrong, all of them the same
 * mistake -- treating the server's fill byte as a pixel count:
 *
 *   - The bar's span is the FRONT SPRITE's width, minus the type's padding at
 *     both ends. It runs 30..160 across cache.osrs239's 85 records. Only a
 *     type naming no sprites falls back to `width` pixels.
 *   - `width` (opcode 14) is the denominator the fill arrives as a fraction of,
 *     which is a different number from the span for `healthbar_8` and equal to
 *     it for the other 84.
 *   - A block carries a start fill, an end fill and a duration; the bar
 *     travels between them and then fades, rather than snapping to one value.
 *
 * Reference: the health-bar block of drawEntities, class381 and class66.
 *
 * Where it goes is the overhead stack's (app_internal.h): its top at
 * screen_y - (lift + height), the height its back sprite's or the
 * rectangle's 5. Returns what it adds to the lift, 0 when nothing was drawn.
 */
int
app_overlay_build_healthbar(
    struct App* app,
    struct WorldEntityFacet_Combat const* combat,
    int screen_x,
    int screen_y,
    int lift)
{
    struct RS_HealthbarType const* type =
        RS_Healthbars_TypeFor(&app->overheads.healthbars, combat->healthbar_type);
    int cycle = app->world->cycle;
    /* -1 is the common "this type has no sprites" state, and EnsureSprite
     * answers -1 for it as well -- so the pair is resolved unconditionally and
     * only the resulting scene ids are tested. */
    int front_scene = UITreeSceneBridge_EnsureSprite(&app->bridge, type->front_sprite);
    int back_scene = UITreeSceneBridge_EnsureSprite(&app->bridge, type->back_sprite);
    int front_w = 0;
    int front_h = 0;
    int back_w = 0;
    int back_h = 0;
    bool sprites = app_scene_sprite_size(app, front_scene, &front_w, &front_h) &&
                   app_scene_sprite_size(app, back_scene, &back_w, &back_h);
    int padding = 0;
    int span;
    int elapsed = cycle - combat->healthbar_start_cycle;
    int end_span;
    int drawn;
    int alpha = 255;
    int bar_x;

    /* Denominator, so a type that somehow declares 0 would divide by zero. The
     * reference has no such guard because its constructor cannot produce one;
     * ours reads a cache, so it can. */
    assert(type->width > 0);

    if( sprites )
    {
        /* The reference only accepts the padding when it fits inside the
         * sprite -- an oversized one would invert the span. */
        if( type->padding < front_w )
            padding = type->padding;
        span = front_w - padding * 2;
    }
    else
    {
        span = type->width;
    }

    end_span = combat->healthbar_end_fill * span / type->width;
    if( elapsed < 0 )
    {
        /* Not started: its hit is still in the air. The fill already on
         * screen stays, and a bar that was not up yet waits for the splat. */
        if( combat->healthbar_held_fill < 0 )
            return 0;
        drawn = combat->healthbar_held_fill * span / type->width;
    }
    else if( combat->healthbar_duration > elapsed )
    {
        int start_span = combat->healthbar_start_fill * span / type->width;
        drawn = (end_span - start_span) * elapsed / combat->healthbar_duration + start_span;
    }
    else
    {
        drawn = end_span;
        /* Past the travel, the bar fades over the tail of its persist window.
         * -1 (the constructor default, and what most records keep) never
         * fades, which is why this is not a plain subtraction. */
        if( type->fade_threshold >= 0 && type->persist_cycles > type->fade_threshold )
        {
            int remaining = combat->healthbar_duration + type->persist_cycles - elapsed;
            alpha = (remaining << 8) / (type->persist_cycles - type->fade_threshold);
        }
    }
    /* A living entity never renders as empty: any non-zero fill keeps a pixel. */
    if( combat->healthbar_end_fill > 0 && drawn < 1 )
        drawn = 1;
    if( drawn > span )
        drawn = span;
    if( drawn < 0 )
        drawn = 0;

    bar_x = screen_x - (span >> 1);

    if( !sprites )
    {
        /* `var27 += 5`, filled at y - var27 (sy - 3 with nothing below). */
        struct UITreeEntityOverlay bar = {
            .kind = UITREE_ENTITY_OVERLAY_RECT,
            .x = bar_x,
            .y = screen_y - (lift + RS_HEALTHBAR_FALLBACK_HEIGHT),
            .w = drawn,
            .h = RS_HEALTHBAR_FALLBACK_HEIGHT,
            .color = 0xFF00FF00u, /* Colour.GREEN */
        };
        app_overlay_push(app, &bar);
        bar.x = bar_x + drawn;
        bar.w = span - drawn;
        bar.color = 0xFFFF0000u; /* Colour.RED */
        app_overlay_push(app, &bar);
        return RS_HEALTHBAR_FALLBACK_HEIGHT + 2;
    }

    {
        /* Both halves are blitted at the same origin; the filled one is cut
         * off at the current fill. The full bar gets both paddings back
         * because its right edge is the sprite's own, not a cut. */
        int clip_w = (drawn == span) ? padding * 2 + drawn : padding + drawn;
        int x = bar_x - padding;
        /* `var27 += var32.field6911` (the back sprite's height), drawn at
         * y - var27: the top is sy - (h - 2) with nothing below, which for
         * the 5-px standard bar is the rectangle's sy - 3. It was centred on
         * sy (sy - h/2), a pixel low for that bar and more for a taller one. */
        int y = screen_y - (lift + back_h);
        int trans = (alpha >= 0 && alpha < 255) ? 255 - alpha : 0;
        struct UITreeEntityOverlay back = {
            .kind = UITREE_ENTITY_OVERLAY_SPRITE,
            .x = x,
            .y = y,
            .scene_id = back_scene,
            .trans = trans,
        };
        struct UITreeEntityOverlay front = {
            .kind = UITREE_ENTITY_OVERLAY_SPRITE,
            .x = x,
            .y = y,
            .scene_id = front_scene,
            .trans = trans,
            .clip_x = x,
            .clip_y = y,
            .clip_w = clip_w,
            .clip_h = front_h,
        };

        app_overlay_push(app, &back);
        if( clip_w > 0 )
            app_overlay_push(app, &front);
    }
    /* The full-width sprite's height (the reference's var32.field6911). */
    return back_h + 2;
}

/* Returns what its health bars add to the overhead stack's lift
 * (app_overlay_overhead_lift's `bars_lift`). */
static int
app_overlay_build_entity(
    struct App* app,
    int element_id,
    bool chat_shown,
    bool splats,
    struct WorldEntityFacet_Combat const* combat,
    struct WorldEntityFacet_DrawPosition const* draw_position,
    struct WorldEntityFacet_ViewPlacement const* placement,
    int actor_level,
    int font_id,
    int hitmarks_scene,
    int type_height,
    struct WorldEntityFacet_Animation const* animation,
    int footprint)
{
    int cycle = app->world->cycle;
    /* The deob's anchor, Actor/NPC.method3494: the type's opcode-124 height
     * or the posed model's, PLUS the shown seq's vertical offset (method1181).
     * Every overhead below projects it through method8181, i.e. from the
     * highest ground under the actor's footprint (method2869). */
    int height = app_entity_overlay_height(app, element_id, type_height) +
                 app_actor_seq_vertical_offset(app, animation);
    int screen_x, screen_y;
    int bars_lift = 0;

    /*
     * Health bar, 15px above the model top. Two sources, and they are not
     * alternatives so much as two eras:
     *
     *   - A HEADBAR block (dat2/OldSchool) names a healthbar type and carries
     *     fills relative to it. Everything about how it draws is the type's.
     *   - A legacy dat1 hitsplat block carries raw hitpoints and no type at
     *     all, so it keeps the client's own 30-wide rectangle and the
     *     `combatCycle > loopCycle + 100` window (combat_cycle is set to
     *     loopCycle + 400 on every hit -- the same 300 cycles the standard
     *     healthbar type spells as its persist window).
     */
    if( combat->healthbar_type >= 0 && combat->healthbar_end_cycle > cycle &&
        app_world_project_actor_footprint(
            app,
            placement,
            actor_level,
            (int)draw_position->x,
            (int)draw_position->z,
            footprint,
            height + 15,
            &screen_x,
            &screen_y) )
    {
        /* Above the chat line when one is up: the reference's chat takes
         * its 12 of var27 before the bars (app_overlay_bars_base_lift). */
        bars_lift = app_overlay_build_healthbar(
            app, combat, screen_x, screen_y, app_overlay_bars_base_lift(chat_shown));
    }
    else if(
        combat->healthbar_type < 0 && combat->combat_cycle > cycle + 100 &&
        combat->total_health > 0 &&
        app_world_project_actor_footprint(
            app,
            placement,
            actor_level,
            (int)draw_position->x,
            (int)draw_position->z,
            footprint,
            height + 15,
            &screen_x,
            &screen_y) )
    {
        int bar_width = RS_HEALTHBAR_DEFAULT_WIDTH;
        int filled = (combat->health * bar_width) / combat->total_health;
        if( filled > bar_width )
            filled = bar_width;
        if( filled < 0 )
            filled = 0;
        struct UITreeEntityOverlay bar = {
            .kind = UITREE_ENTITY_OVERLAY_RECT,
            .x = screen_x - (bar_width >> 1),
            .y = screen_y - 3,
            .w = filled,
            .h = RS_HEALTHBAR_FALLBACK_HEIGHT,
            .color = 0xFF00FF00u, /* Colour.GREEN */
        };
        app_overlay_push(app, &bar);
        bar.x = screen_x - (bar_width >> 1) + filled;
        bar.w = bar_width - filled;
        bar.color = 0xFFFF0000u; /* Colour.RED */
        app_overlay_push(app, &bar);
        bars_lift = RS_HEALTHBAR_FALLBACK_HEIGHT + 2;
    }

    /* Hitsplats: up to 4 concurrent, each alive for 70 cycles, positioned by
     * slot (reference nudges slots 1-3 off the centre). None for a hidden
     * player (app_overlay_build_player). */
    for( int i = 0; splats && i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        char text[UITREE_ENTITY_OVERLAY_TEXT_LEN];

        if( combat->damage_start_cycles[i] > cycle || combat->damage_cycles[i] <= cycle )
            continue;

        /*
         * The wire named a type; the CACHE decides which one is drawn.
         *
         * 34 of this cache's hitsplat records are opcode 17/18 selectors keyed
         * on the player's own settings — 5 "Hitsplat tinting" and 279 "Max hit
         * hitsplats" — so the id that arrived is a question and this is where it
         * is answered. See `game/rs_hitsplat.h`.
         *
         * Resolved HERE, per frame, rather than once when the hit landed, which
         * is where the reference resolves it too: a splat already on screen
         * re-skins the instant the setting is toggled, and resolving on receipt
         * would leave the ones in flight wearing the old answer.
         *
         * `duration` and `slot_policy` are deliberately NOT resolved — those are
         * read off the type the wire named, at the moment it arrived
         * (`task_exec_entity_info.c`), exactly as the reference reads them from
         * the unresolved type before it swaps.
         */
        int const splat_type =
            RS_Hitsplats_ResolveType(&app->overheads.hitsplats, &app->varps, combat->damage_types[i]);

        /* A resolved -1 is the cache saying "draw nothing for this hit". No
         * record in cache.osrs239 says it; it is honoured anyway, because the
         * alternative is drawing a splat the cache asked to hide. */
        if( splat_type < 0 )
            continue;

        if( !app_world_project_actor_footprint(
                app,
                placement,
                actor_level,
                (int)draw_position->x,
                (int)draw_position->z,
                footprint,
                height / 2,
                &screen_x,
                &screen_y) )
            continue;

        if( i == 1 )
            screen_y -= 20;
        else if( i == 2 )
        {
            screen_x -= 15;
            screen_y -= 10;
        }
        else if( i == 3 )
        {
            screen_x += 15;
            screen_y -= 10;
        }

        /*
         * The splat behind the number.
         *
         * Two eras, two sources, and the type index means a different thing in
         * each. dat1 packs every splat into one "hitmarks" sprite archive and
         * the damage type is the frame within it. OldSchool gives each type its
         * own *config record* naming an ordinary sprite id (group 32 — rev 239
         * damage is type 28 / sprite 1359 and block is type 26 / sprite 1358),
         * so the type is a table lookup and the resulting sprite has one frame.
         *
         * Preferring the config table means the OldSchool path works; falling
         * back to the archive means the dat1 path is untouched. Neither
         * available draws the number alone, which is what this used to do
         * always.
         */
        snprintf(text, sizeof(text), "%d", combat->damage_values[i]);
        {
            int splat_sprite = RS_Hitsplats_SpriteFor(&app->overheads.hitsplats, splat_type);
            int splat_scene = -1;
            int splat_frame = 0;
            bool from_archive = false;
            /* Client.ts's placement: the splat's top-left at (x-12, y-12) and
             * the white number centred one px left of x. */
            int splat_x = screen_x - 12;
            int text_cx = screen_x - 1;

            if( splat_sprite >= 0 )
                splat_scene = UITreeSceneBridge_EnsureSprite(&app->bridge, splat_sprite);
            if( splat_scene < 0 && hitmarks_scene > 0 )
            {
                splat_scene = hitmarks_scene;
                /* The WIRE type, not the resolved one: on the dat1 path this is
                 * a frame index into the hitmarks archive, which is a different
                 * id space from the config table. The two agree today only
                 * because a dat1 cache has no selectors to resolve. */
                splat_frame = combat->damage_types[i];
                from_archive = true;
            }

            /*
             * OldSchool's placement (deob Statics.method10685), which sizes the
             * splat around its text rather than pinning it at x-12:
             *
             *   total = 2 + body_w          (2 + text_w when there is no body)
             *   left  = x - (total >> 1)
             *   body drawn at left + 2      (its x offset cancelled, its y kept)
             *   text  left-aligned at left + 2 + (body_w - text_w) / 2
             *
             * For the 24-px damage body that is x-11, not x-12, and the number
             * sits two px right of where centring on x-1 put it. The icon, left
             * and right pieces (opcodes 3/4/6) would widen `total` too; nothing
             * here draws them yet, so they are left out of the sum as well.
             *
             * The overlay text is drawn centred (x - width/2), so the left edge
             * is reached by handing it left + text_w/2 — the same measure the
             * renderers centre with, so the two halves cancel exactly.
             *
             * `body_w` is the art's width, not the canvas's: the reference
             * keeps the sprite unpadded and reads `field6921`. Ours is padded
             * at load, and 1359's canvas is one px wider than its art, which
             * put every number of odd pixel width one px right.
             */
            if( app->overheads.hitsplats.count > 0 && !from_archive )
            {
                int body_w = 0;
                int body_trim_x = 0;
                int const text_w = font_id >= 0 ? app_measure_text_cb(app, font_id, text) : 0;
                int total;
                int left;
                int text_left;

                if( splat_scene >= 0 )
                {
                    int count = 0;
                    struct ToriDraw_Sprite** frames =
                        ToriDraw_SceneSpriteGet(app->scene, splat_scene, &count);
                    if( frames && count > 0 && frames[0] )
                    {
                        assert(frames[0]->trim_width > 0);
                        body_w = frames[0]->trim_width;
                        body_trim_x = frames[0]->crop_x + frames[0]->trim_x;
                    }
                }
                total = 2 + (body_w > 0 ? body_w : text_w);
                left = screen_x - (total >> 1);
                text_left = left + 2;
                if( body_w > 0 )
                    text_left += (body_w - text_w) / 2;
                /* The art lands at left + 2: the blit adds crop_x, and the art
                 * sits trim_x into the buffer. */
                splat_x = left + 2 - body_trim_x;
                text_cx = text_left + text_w / 2;
            }

            if( splat_scene >= 0 )
            {
                struct UITreeEntityOverlay spr = {
                    .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                    .x = splat_x,
                    .y = screen_y - 12,
                    .w = 0,
                    .h = 0,
                    .scene_id = splat_scene,
                    .atlas_index = splat_frame,
                };
                app_overlay_push(app, &spr);
            }

            if( font_id >= 0 )
            {
                /*
                 * White over a black copy one px down-right — reference draws
                 * the number twice (Client.ts:4931-4932; the deob's shadowed
                 * draw is the same offset).
                 *
                 * The baseline is the splat's top + 15 in both eras; OldSchool
                 * adds the resolved type's opcode 13 below it (deob
                 * Statics.method10685: `field5304 + var36 + 15`). cache.osrs239
                 * states 1 for damage and block and 2 for poison and most of the
                 * max-hit family, so leaving it out drew every number one or two
                 * pixels high. A dat1 cache has no table and answers 0, which is
                 * Client.ts's layout unchanged.
                 */
                int const text_dy = RS_Hitsplats_TextOffsetYFor(&app->overheads.hitsplats, splat_type);
                struct UITreeEntityOverlay num = {
                    .kind = UITREE_ENTITY_OVERLAY_TEXT,
                    .x = text_cx + 1,
                    .y = screen_y + 4 + text_dy,
                    .font_id = font_id,
                    .color = 0xFF000000u,
                };
                snprintf(num.text, sizeof(num.text), "%s", text);
                app_overlay_push(app, &num);
                num.x = text_cx;
                num.y = screen_y + 3 + text_dy;
                num.color = 0xFFFFFFFFu;
                app_overlay_push(app, &num);
            }
        }
    }
    return bars_lift;
}

/** Where one overlay's subject is this frame, or `ok = false` when the subject
 *  has gone -- which is the signal to reap the overlay, not to hide it. */
static struct AppOverlayPos
app_overlay_anchor(
    struct App* app,
    struct RS_Overlay const* item,
    int32_t overlay_node)
{
    struct AppOverlayPos out;
    int fine_x = 0;
    int fine_z = 0;
    int height = 0;

    assert(app);
    assert(item);

    memset(&out, 0, sizeof(out));
    if( !app->world )
        return out;

    if( item->anchor == RS_OVERLAY_ANCHOR_NPC )
    {
        struct WorldEntity_NPC* npc = World_NpcGetByServerSlot(app->world, item->uid);
        if( !npc )
            return out;
        fine_x = (int)npc->draw_position.x;
        fine_z = (int)npc->draw_position.z;
        height = app_entity_overlay_height(app, npc->element_id, -1);
        out.subject_live = true;
    }
    else if( item->anchor == RS_OVERLAY_ANCHOR_PLAYER )
    {
        struct WorldEntity_Player* pl = World_PlayerGetByServerPid(app->world, item->uid);
        if( !pl )
            return out;
        fine_x = (int)pl->draw_position.x;
        fine_z = (int)pl->draw_position.z;
        height = app_entity_overlay_height(app, pl->element_id, -1);
        out.subject_live = true;
    }
    else
    {
        int x;
        int z;
        int level;
        if( !app->world || !World_CoordToSceneTile(app->world, item->coord, &x, &z, &level) )
            return out;
        out.subject_live = true;
        /*
         * Only the plane being rendered. The coord names its own plane, but
         * the projection below samples the ground at app_cinema_level's, so a
         * pile one storey up was drawn on the floor under it -- ground items
         * arrive per zone for all four planes, and 7226 builds an overlay for
         * every tile that holds one. Live and hidden, not reaped: the tile is
         * still in the scene, and its script only rebuilds when the pile moves.
         */
        if( level != app_cinema_level(app) )
            return out;
        /*
         * A tile has no model, so all three anchors are the tile centre at
         * ground height: an "above" overlay stacks up from the floor and a
         * "below" one stacks down from it. The reference measures the loc's own
         * model here; a loc whose overlay wants to clear it says so with its
         * band and its height, which is what every static overlay in this cache
         * does (60x60 above, at the tile).
         */
        fine_x = x * 128 + item->footprint_x * 64;
        fine_z = z * 128 + item->footprint_z * 64;
        height = 0;
    }

    int lift = UITree_WidgetProjectionHeight(app->tree, overlay_node);
    if( !app_world_project(app, fine_x, fine_z, height + lift, &out.top_x, &out.top_y) )
        return out;
    if( !app_world_project(app, fine_x, fine_z, height / 2 + lift, &out.mid_x, &out.mid_y) )
        return out;
    if( !app_world_project(app, fine_x, fine_z, -15 + lift, &out.foot_x, &out.foot_y) )
        return out;
    out.ok = true;
    return out;
}

/* The layer box (x, y, w, h), relative to the overlay parent, misses the
 * canvas entirely, and the layer is one whose subtree is then drawn and hit
 * nowhere. @see app_entity_overlay_layout */
static bool
app_overlay_layer_off_canvas(
    struct UITree const* tree,
    int32_t parent,
    int layer,
    int x,
    int y,
    int w,
    int h)
{
    assert(tree);
    assert(layer >= 0);
    /* The parent's XY is its screen place only when it is a root (the
     * revconfig places it as a late root sibling); anywhere else, ask nothing. */
    if( w <= 0 || h <= 0 || !tree->layer_clip_compounds || !UITree_ComponentClipsChildren(tree, layer) ||
        UITree_CompParent(tree, parent) >= 0 )
        return false;
    /* Screen box: the parent's place in the layout, then the keyboard pan
     * that lifts every resolved box (UITree_LayoutResolve). */
    int const sx = UITree_CompX(tree, parent) + x;
    int const sy = UITree_CompY(tree, parent) + y - UITree_LayoutPanY;
    return sx + w <= 0 || sy + h <= 0 || sx >= UITREE_LAYOUT_ROOT_W || sy >= UITREE_LAYOUT_ROOT_H;
}

/**
 * Move every scripted overlay's layer to where its subject is, and reap the
 * ones whose subject has gone.
 *
 * Runs immediately before the emit walk, off the PREVIOUS frame's world
 * viewport -- the same rect `app_world_project` reads, so an overlay and the
 * health bar over the same npc cannot disagree by a frame.
 */
void
app_entity_overlay_layout(struct App* app)
{
    assert(app);

    if( !app->tree )
        return;

    int32_t const parent = app->tree->entity_overlay_index;
    if( parent < 0 )
        return;

    /* A rebuilt tree took every overlay layer with it (see
     * game/rs_client_trigger.h). The sweep below raises the refire when it
     * finds an overlay whose layer is gone; the next frame takes it before
     * its last pump (app_frame.c), outside the walk it would invalidate and
     * ahead of the publication gate, so the scripts it queues settle before
     * that frame is published. */

    /* The parent IS the world rect: it is what clips the overlays (see
     * UITree_ComponentClipsChildren), and the App is the only thing that knows
     * the rect. A tree whose world has not been emitted yet has no rect and so
     * no overlays -- which is right, because there is nothing to anchor to. */
    {
        struct UITreeElemPosition const* pos = UITree_CompPosition(app->tree, parent);
        int const w = app->world_views.emit_valid ? app->world_views.emit_desc.w : 0;
        int const h = app->world_views.emit_valid ? app->world_views.emit_desc.h : 0;
        int const x = app->world_views.emit_valid ? app->world_views.emit_desc.x : 0;
        int const y = app->world_views.emit_valid ? app->world_views.emit_desc.y : 0;
        if( pos->kind != UIPOS_XY || pos->x != x || pos->y != y || pos->width != w ||
            pos->height != h )
            (void)UITree_SetXYBoxAt(app->tree, parent, x, y, w, h);
    }

    /* The overlay records are a CS2 revision's (RS_CS2HostTables): a CS1
     * client has none to place. */
    if( !app->host.tables )
        return;

    /* Band 1 stacks upward and band 2 downward, per subject -- two overlays on
     * one npc must not overprint. The cursors are keyed by the subject the
     * overlay names, so a second pass over the same npc continues the stack. */
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* item = RS_OverlayGet(&app->host.tables->overlay, i);
        if( !item )
            continue;

        /* Looked up once per overlay per frame and handed to the anchor,
         * which used to look the same id up again (a map probe each: the
         * id cache holds sixteen answers and a town has dozens of overlays). */
        int32_t const node = UITree_FindByComponentId(app->tree, item->component_id);
        struct AppOverlayPos anchor = app_overlay_anchor(app, item, node);
        if( !anchor.subject_live )
        {
            /*
             * The subject is GONE -- the npc despawned, or the tile fell out of
             * the rebuilt scene.
             *
             * Reaped rather than hidden, because nothing else will: an npc that
             * walked out of the scene is never coming back under the same uid,
             * and the script that made the overlay gets no event to tell it so.
             */
            if( torirs_env_overlay_script_debug() )
                TORIRS_LOG(
                    "overlay: reap #%d anchor=%d uid=%d coord=%d slot=%d\n",
                    i,
                    item->anchor,
                    item->uid,
                    item->coord,
                    item->slot);
            RS_CS2Host_OverlayReap(&app->host, i);
            continue;
        }

        if( node < 0 )
        {
            /* The layer is gone but the record is not: a tree rebuild. Every
             * overlay is in the same state, so this is raised once and acted
             * on at the top of the next pass. */
            RS_ClientTriggerRefire_Raise(&app->script_watch.trigger_refire);
            continue;
        }
        /* Projection failure is camera-owned visibility, not script-owned
         * `hide`. Leaving the old layer visible here freezes an overlay at its
         * last valid coordinates when its subject crosses the near plane. */
        if( !anchor.ok )
        {
            (void)UITree_SetProjectionHiddenAt(app->tree, node, 1);
            continue;
        }

        struct UITreeElemPosition allocation = *UITree_CompPosition(app->tree, node);
        UITree_WidgetPositionOverride(app->tree, node, &allocation);
        int const w = allocation.width;
        int const h = allocation.height;
        int x = anchor.mid_x - w / 2;
        int y = anchor.mid_y - h / 2;

        if( item->band == RS_OVERLAY_BAND_ABOVE )
        {
            x = anchor.top_x - w / 2;
            y = anchor.top_y - h;
        }
        else if( item->band == RS_OVERLAY_BAND_BELOW )
        {
            x = anchor.foot_x - w / 2;
            y = anchor.foot_y;
        }

        /* The box is the parent's, so subtract the world rect the parent sits
         * at -- the projection is in screen pixels and the layout is not. */
        x -= UITree_CompX(app->tree, parent);
        y -= UITree_CompY(app->tree, parent);

        /* Wholly off the canvas: hidden once, and not moved while it stays
         * there. Nothing such a layer holds can be drawn or hit -- the emit
         * walk's compounded clip is empty for it (UITree_LayerChildClip), a
         * pointer is never off the canvas, and its children are confined to
         * its box -- so moving it every frame only bought a layout pass and a
         * dirty mark per npc walking out of view. It is moved again, and
         * shown, on the frame it comes back. The conditions are the ones that
         * make that clip empty: a clipping layer with a box, OldSchool's
         * compounding rule. */
        if( app_overlay_layer_off_canvas(app->tree, parent, node, x, y, w, h) )
        {
            (void)UITree_SetProjectionHiddenAt(app->tree, node, 1);
            continue;
        }
        (void)UITree_SetProjectionHiddenAt(app->tree, node, 0);

        if( UITree_CompX(app->tree, node) != x || UITree_CompY(app->tree, node) != y )
        {
            /* This is a retained-tree mutation, not just a repaint request.
             * The setter clears the cached absolute box and bumps dirty_gen,
             * so the emit-retention gate cannot reuse the sprite command from
             * the previous camera angle. */
            (void)UITree_EntityOverlaySetLayerPosition(app->tree, node, x, y);
        }

        if( torirs_env_overlay_script_debug() )
        {
            int kids = 0;
            for( int32_t k = UITree_CompFirstChild(app->tree, node); k >= 0; k = UITree_CompNextSibling(app->tree, k) )
                kids++;
            TORIRS_LOG(
                "overlay: #%d anchor=%d slot=%d band=%d com=0x%08x box=%d,%d %dx%d kids=%d "
                "hide=%d\n",
                i,
                item->anchor,
                item->slot,
                item->band,
                (unsigned)item->component_id,
                x,
                y,
                w,
                h,
                kids,
                (int)UITree_CompHide(app->tree, node));
        }
    }
}

/*
 * The plugin canvas overlay, built on demand.
 *
 * A whole function for four lines because the shape has to match the world
 * list's exactly: empty it, let the pushers fill it, hand the array over. The
 * client's own drawing is NOT here, with one exception: while a script's view
 * is attached (App_ViewSplit), the watcher's badge and the runner's ghost
 * cursor go last. Otherwise only a plugin writes to this list, which is why
 * the pass that asks for it can be unconditional and still cost nothing on a
 * client with no plugins.
 *
 * The watcher's aids (app_overlay.c, camera seam2 watch_debug_aids). Declared
 * here, at their only calls, because app/app_internal.h belongs to another
 * seam's file list in that pass.
 */
int
app_overlay_build_watch_canvas(
    struct App* app,
    int count);
int
app_overlay_watch_canvas_count(
    struct App* app,
    int count);
void
app_overlay_build_watch_world(struct App* app);

int
app_build_canvas_overlays(
    struct App* app,
    struct UITreeEntityOverlay const** out_items)
{
    assert(app);
    assert(out_items);

    *out_items = OverlayStage_Items(&app->overlays, OVERLAY_SURFACE_CANVAS);
    if( app->overlays.canvas_prepared )
        return app_overlay_watch_canvas_count(app, OverlayStage_Count(&app->overlays, OVERLAY_SURFACE_CANVAS));

    app->overlays.canvas_prepared = true;
    OverlayStage_ResetCanvas(&app->overlays);
    if( app->plugins )
        PluginHost_DrawCanvas(app->plugins, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    /* The client's writers to this list, after every plugin so a plugin's
     * drawing never covers them: an op tap's popup text, and the badge and
     * the runner's ghost cursor while a script's view is attached. */
    app_overlay_build_feedback_text(app);
    return app_overlay_build_watch_canvas(app, OverlayStage_Count(&app->overlays, OVERLAY_SURFACE_CANVAS));
}

/* p12_full, the names' font (deob field3328): its scene id, -1 while it is
 * not resident (wanted through the assets table, one read however many
 * frames ask, as the hitsplat font is). */
static int
app_overlay_name_font(struct App* app)
{
    int font_cache_id = app_font_cache_id(app, APP_FONT_P12);
    int scene_id;

    if( font_cache_id < 0 )
        return -1;
    scene_id = UITreeSceneBridge_EnsureFont(&app->bridge, font_cache_id);
    if( scene_id < 0 )
        (void)Assets_Want(app->assets, AssetKey_Make(ASSET_KIND_CONFIG, font_cache_id, ASSET_CONFIG_FONT));
    return scene_id;
}

bool
app_overlay_player_drawn(
    struct App* app,
    struct WorldEntity_Player const* player)
{
    assert(app);
    assert(app->world);
    assert(player);
    if( player->hidden )
        return false;
    if( player->view_placement.view_id != WORLDVIEW_ROOT )
        return true;
    return player->drawn_scene_cycle == app->world->scene_cycle;
}

/* method1321: on the friend list and on a world (class460.method10220,
 * `world > 0`). */
static bool
app_overlay_friend_online(
    struct App* app,
    char const* name)
{
    int index = RS_Social_FriendIndex(&app->social, name);

    return index >= 0 && RS_Social_FriendWorld(&app->social, index) > 0;
}

/* method1363 / method1309: in the friends chat channel's member list
 * (Statics.field1130, the FriendsChatManager). */
static bool
app_overlay_in_friends_chat(
    struct App* app,
    char const* name)
{
    struct RS_FriendsChat const* fc;

    assert(app->host.tables);
    fc = &app->host.tables->friends_chat;
    if( !fc->in_channel )
        return false;
    for( int i = 0; i < fc->member_count; i++ )
    {
        if( RS_FriendsChat_NamesEqual(fc->members[i].name, name) )
            return true;
    }
    return false;
}

/*
 * The name over a player's head (deob Statics.method6709): projected at the
 * actor's height + 15 like the bars, `var27 += 4`, the display name (field531
 * .method35, the name as sent) in p12_full centred on the anchor, white over
 * a black shadow one px down-right (class671.method14554 with shadow 0), its
 * baseline at the anchor minus var27, then `var27 += 18`. The lift moves
 * whether or not the text could be drawn, as the reference's does.
 */
static int
app_overlay_build_player_name(
    struct App* app,
    struct WorldEntity_Player const* player,
    int lift,
    int name_font)
{
    int screen_x, screen_y;
    int const baseline = app_overlay_player_name_lift(&lift);

    if( name_font < 0 || !World_PlayerName(app->world, player)[0] )
        return lift;
    if( !app_world_project_actor_footprint(
            app,
            &player->view_placement,
            player->grid_position.level,
            (int)player->draw_position.x,
            (int)player->draw_position.z,
            0,
            app_entity_overlay_height(app, player->element_id, -1) +
                app_actor_seq_vertical_offset(app, &player->animation) + 15,
            &screen_x,
            &screen_y) )
        return lift;
    {
        struct UITreeEntityOverlay shadow = {
            .kind = UITREE_ENTITY_OVERLAY_TEXT,
            .x = screen_x + 1,
            .y = screen_y - baseline + 1,
            .font_id = name_font,
            .color = 0xFF000000u,
        };
        struct UITreeEntityOverlay text;

        snprintf(shadow.text, sizeof(shadow.text), "%s", World_PlayerName(app->world, player));
        app_overlay_push(app, &shadow);
        text = shadow;
        text.x = screen_x;
        text.y = screen_y - baseline;
        text.color = 0xFFFFFFFFu;
        app_overlay_push(app, &text);
    }
    return lift;
}

int
app_overlay_build_player(
    struct App* app,
    struct WorldEntity_Player const* player,
    struct AppOverheadAssets const* assets)
{
    bool const chat_shown = app_overlay_chat_shown(&player->chat);
    int lift;

    assert(app);
    assert(player);
    assert(assets);
    /* deob Statics.method6709: the chat line, then the bars, then the icons,
     * each above the last (app_overlay_overhead_lift). The hidden flag
     * (class60.field551) is read after the bars: its `return` comes before
     * the skull, the prayer icon, the hint arrow on the player and the splats
     * (method10685 is the method's last call), so a hidden player keeps only
     * its bars and its chat line. */
    lift = app_overlay_build_entity(
        app,
        player->element_id,
        chat_shown,
        !player->hidden,
        &player->combat,
        &player->draw_position,
        &player->view_placement,
        player->grid_position.level,
        assets->font_id,
        assets->hitmarks_scene,
        -1,
        &player->animation,
        0);
    lift = app_overlay_overhead_lift(chat_shown, lift);
    /* The name, between the bars and the icons, over a player put in the
     * scene this pass (a hidden one never is). */
    {
        int const mask = app->host.client.draw_player_names;

        if( mask != 0 && app_overlay_player_drawn(app, player) )
        {
            bool const is_local = app->world->local_pid >= 0 && player->server_pid == app->world->local_pid;
            bool const friend_online = !is_local && app_overlay_friend_online(app, World_PlayerName(app->world, player));
            /* A CS1 revision has no friends chat (RS_CS2HostTables). */
            bool const member =
                !is_local && app->host.tables && app_overlay_in_friends_chat(app, World_PlayerName(app->world, player));

            if( app_overlay_player_name_shown(mask, is_local, friend_online, member) )
                lift = app_overlay_build_player_name(app, player, lift, assets->name_font);
        }
    }
    if( player->hidden )
        return lift;
    return app_overlay_build_player_headicons(
        app,
        app_entity_overlay_height(app, player->element_id, -1) +
            app_actor_seq_vertical_offset(app, &player->animation),
        0,
        player->skull_icon,
        player->headicon,
        lift,
        &player->draw_position,
        &player->view_placement,
        player->grid_position.level,
        assets->headicons_scene,
        assets->pk_scene);
}

int
app_build_entity_overlays(
    struct App* app,
    struct UITreeEntityOverlay const** out_items)
{
    struct World* world = app->world;
    struct World_EntityPool* pool;
    int font_id;
    int hitmarks_scene;

    OverlayStage_ResetWorld(&app->overlays);
    /* The in-scene tile markers are the same frame's drawing, split from the
     * list above only by when it has to reach the raster, so they empty with
     * it. Emptied here and not in the frame build: a frame that reuses a
     * RETAINED overlay list never reaches this function, and both lists have
     * to survive that together or a marker outlives the overlays it was
     * drawn beside. No stage under plugins=none: only a plugin stages one. */
    if( app->tile_marks )
        app_world_tile_marks_reset(app);
    app_world_overlay_marks_reset();
    *out_items = OverlayStage_Items(&app->overlays, OVERLAY_SURFACE_WORLD);
    if( !world || !world->load_complete || !app->world_views.emit_valid )
        return 0;

    font_id = app_hitsplat_font_scene_id(app);
    hitmarks_scene = UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_HITMARKS);
    /*
     * Older caches ship one `headicons` pack holding prayer icons and the PK
     * skull together; OldSchool split it, and rev 230 has no `headicons`
     * archive at all — only `headicons_prayer`, `headicons_pk` and
     * `headicons_hint`. The prayer icons keep their indices across the split
     * (0 melee, 1 missiles, 2 magic, 3 retribution, 4 smite, 5 redemption), so
     * the split pack is a drop-in for the overhead pass. Without this the whole
     * feature is silently dead on a modern cache: the mask arrives, the slot is
     * -1, and nothing draws.
     */
    int headicons_scene =
        UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_HEADICONS);
    if( headicons_scene <= 0 )
        headicons_scene =
            UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_HEADICONS_PRAYER);
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
        struct ToriRS_Npctype* npctype;
        int anchor;
        int footprint;
        if( !npc || npc->multinpc_hidden || npc->element_id < 0 )
            continue;
        /* Only the npc branch can carry an overhead-height override; the
         * reference reads it off the NpcComposition, which players have no
         * equivalent of (Actor.getLogicalHeight is unconditional there). */
        npctype = CacheProvider_NpctypeGet(app->provider, npc->npc_id);
        anchor = app_entity_overlay_height(app, npc->element_id, npctype ? npctype->height : -1) +
                 app_actor_seq_vertical_offset(app, &npc->animation);
        footprint = npctype ? npctype->footprint_size : 0;
        (void)app_overlay_build_entity(
            app,
            npc->element_id,
            app_overlay_chat_shown(&npc->chat),
            true,
            &npc->combat,
            &npc->draw_position,
            &npc->view_placement,
            -1,
            font_id,
            hitmarks_scene,
            npctype ? npctype->height : -1,
            &npc->animation,
            npctype ? npctype->footprint_size : 0);
        app_overlay_build_npc_headicon(
            app,
            anchor,
            footprint,
            npctype,
            npc,
            &npc->draw_position,
            &npc->view_placement,
            headicons_scene,
            APP_HEADICONS_PRAYER_GROUP);
    }

    pool = &world->entities.player;
    {
        /* The overhead stack's lift (deob var27) the hinted player's icons
         * leave, for its arrow: computed with the stack, below. */
        struct WorldEntity_Player const* hinted =
            app->hint_arrow.type == RS_HINT_ARROW_PLAYER
                ? World_PlayerGetByServerPid(world, app->hint_arrow.target)
                : NULL;
        struct AppOverheadAssets const assets = {
            .font_id = font_id,
            .hitmarks_scene = hitmarks_scene,
            .headicons_scene = headicons_scene,
            .pk_scene = UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_HEADICONS_PK),
            /* Wanted only while some name can show. */
            .name_font = app->host.client.draw_player_names != 0 ? app_overlay_name_font(app) : -1,
        };
        int hint_lift = 0;

        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
            int lift;

            if( !player || player->element_id < 0 )
                continue;
            lift = app_overlay_build_player(app, player, &assets);
            if( player == hinted )
                hint_lift = lift;
        }

        /* One arrow, after every entity, so it layers over the health bars
         * and splats of whatever it is pointing at. */
        app_overlay_build_hint_arrow(app, hint_lift);
    }

    /* Overhead chat is a second pass so it layers above every entity's health
     * bar and hitsplats (reference draws chatX/chatY after the entity loop).
     * It uses b12, the bold chat font, not the p11 hitsplat font. */
    {
        int chat_font = app_minimenu_font_scene_id(app);

        pool = &world->entities.npc;
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
            struct ToriRS_Npctype* npctype;
            if( !npc || npc->multinpc_hidden || npc->element_id < 0 )
                continue;
            npctype = CacheProvider_NpctypeGet(app->provider, npc->npc_id);
            app_overlay_build_chat(
                app,
                app_entity_overlay_height(app, npc->element_id, npctype ? npctype->height : -1) +
                    app_actor_seq_vertical_offset(app, &npc->animation),
                npctype ? npctype->footprint_size : 0,
                &npc->chat,
                &npc->draw_position,
                &npc->view_placement,
                -1,
                chat_font);
        }

        pool = &world->entities.player;
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
            if( !player || player->element_id < 0 )
                continue;
            app_overlay_build_chat(
                app,
                app_entity_overlay_height(app, player->element_id, -1) +
                    app_actor_seq_vertical_offset(app, &player->animation),
                0,
                &player->chat,
                &player->draw_position,
                &player->view_placement,
                player->grid_position.level,
                chat_font);
        }
    }

    /* The side-apps' world marks, in registration order: the debug hover
     * footprint, the hovered loc's painter footprint in red
     * (app_tool_hover_footprint.c); then the map editor's previews and its
     * own latch, in green (app_mapeditor_overlay.c) -- separate from the
     * hover mark so a select-tool session and TORIRS_HOVER_FOOTPRINT can be
     * on at once without one drawing over the other's meaning. Last so the
     * outline layers above bars/splats/chat. */
    SideApps_DrawWorldOverlay(app->side_apps, app_side_app_host(app));
    /* What the script's runner just pressed, outlined in the watcher's own
     * projection (a no-op with one view). */
    app_overlay_build_watch_world(app);

    /*
     * Plugins last, so their marks layer above every built-in in this pass.
     *
     * This whole layer is hoisted to just above the 3D world by
     * emit_hoist_entity_overlays, which puts plugin drawing exactly where a
     * RuneLite scene overlay sits: over the world, under the interfaces, the
     * cross, the hover line and the minimenu. It costs nothing when no plugin
     * subscribed, and the items land in the pool the built-ins have already
     * taken what they need from -- so a crowded scene clips the plugin, never
     * a health bar.
     */
    PluginHost_DrawWorld(app->plugins, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    app_plugin_test_tile_mark(app);

    /* TORIRS_OVERLAY_DEBUG=1: the primitives this frame, plus the two assets
     * they need — a missing p11 (font -1) or hitmarks pack is the usual
     * reason a hit lands but nothing is drawn. */
    if( torirs_env_overlay_debug() && app->overlays.world_count > 0 )
    {
        TORIRS_LOG(
            "overlay: %d items font=%d hitmarks=%d\n",
            app->overlays.world_count,
            font_id,
            hitmarks_scene);
        for( int i = 0; i < app->overlays.world_count; i++ )
        {
            struct UITreeEntityOverlay const* item = &app->overlays.world[i];
            /* scene/clip/trans are printed because a SPRITE primitive carries
             * no w/h -- it blits at the sprite's own size -- so without them a
             * health bar's line says nothing about how wide it came out. */
            TORIRS_LOG(
                "  overlay[%d] kind=%d at %d,%d %dx%d scene=%d clip=%d,%d %dx%d "
                "trans=%d \"%s\"\n",
                i,
                item->kind,
                item->x,
                item->y,
                item->w,
                item->h,
                item->scene_id,
                item->clip_x,
                item->clip_y,
                item->clip_w,
                item->clip_h,
                item->trans,
                item->text);
        }
    }
    return app->overlays.world_count;
}
