/*
 * THE STREAM: view 0's static world swapped in before it is made, a zone at a
 * time (toridraw_scene.h has the contract). Included by toridraw_scene.c, whose
 * zone plans, keeps and sent list it uses.
 *
 * Elements. A new one (`waits`) is not drawn until its zone is SHOWN; till then
 * its `stand` is the old element drawn in its place, -1 for none. An old one
 * that stands in (`stands`) has the new one in its `stand`. Both are in the
 * element list; the new ones are in the deferred pool until their zone has
 * arrived, the old ones in view 0's static pool, moved to the new base.
 *
 * Who frees what: a zone shown frees every old element of that zone, there and
 * then; the old zones the window left go with ToriDraw_SceneStreamTurn, a few
 * elements a call; a new element removed before its zone arrived (`withdrawn`:
 * its light is still read by the zones beside it) goes when it does.
 *
 * SEAMS. A zone's own tiles and light are the same in every window that holds
 * it whole -- but at a window's edge, where the ground is not meshed to the last
 * tile, and the blend and the light stop short. So an old zone from the old
 * window's EDGE RING does not meet its neighbours beyond it, nor a new version
 * of the edge zone beside it. They are shown in one step: the edge zones all
 * together when the last of them is up, and a zone that no older version
 * stood for not before the edge zones beside it.
 */

static void
td_scene_reemit_tracks(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element,
    int id);

enum TD_StreamZone
{
    TD_STREAM_WAITING = 0,
    TD_STREAM_SENT, /* arrived, and on its way to the renderer */
    TD_STREAM_UP,   /* the renderer has it; shown from the next turn */
    TD_STREAM_SHOWN,
};

struct ToriDraw_ZoneStream
{
    /* The new elements, by zone in the renderer's order. */
    struct ToriDraw_ZonePlan* plan;
    int pool;
    /* By window index (dx + dz * size): its place in the plan, enum
     * TD_StreamZone, and whether an older version of it is on screen. */
    int* at;
    uint8_t* state;
    uint8_t* older;
    int shown;
    int up;
    /* Old zones from the old window's edge ring, not shown yet. */
    uint8_t* edge;
    int edges;
    int edges_up;
    /* The old elements by window zone: old[old_first[i] .. old_first[i + 1]);
     * and those of no zone here, the ones to go first last. */
    int* old;
    int* old_first;
    int gone;
    int* turn; /* a turn's zones to show */
    /* Carried zones. */
    uint8_t* carried;
    /* The nearest zones could be drawn once: from then on a zone that cannot
     * is black. */
    bool revealed;
    /* The facts of the window the older zones were built for. */
    struct ToriDraw_ZoneFacts facts_before;
};

static void
td_stream_free(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_ZoneStream* s = scene->stream;

    if( !s )
        return;
    TORIDRAW_FREE(s->carried);
    /* What the drawn window was built from, for the next one's keeps. */
    if( s->plan->facts.set )
    {
        td_zone_facts_release(&scene->zone_facts_drawn);
        scene->zone_facts_drawn = s->plan->facts;
        memset(&s->plan->facts, 0, sizeof(s->plan->facts));
    }
    td_zone_facts_release(&s->facts_before);
    td_zone_plan_free(s->plan);
    TORIDRAW_FREE(s->at);
    TORIDRAW_FREE(s->state);
    TORIDRAW_FREE(s->older);
    TORIDRAW_FREE(s->edge);
    TORIDRAW_FREE(s->old);
    TORIDRAW_FREE(s->old_first);
    TORIDRAW_FREE(s->turn);
    TORIDRAW_FREE(s);
    scene->stream = NULL;
    scene->stream_pool_plus1 = 0;
}

/* An old element goes: out of every renderer's hands, and its model with it. */
static void
td_stream_release_old(
    struct ToriDraw_Scene* scene,
    int id)
{
    struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);

    if( !element )
        return;
    /* Drawn for one whose own zone is another, and not shown yet. */
    if( element->stands )
    {
        struct ToriDraw_SceneElement* for_whom = td_scene_element_ptr(scene, element->stand);

        if( for_whom && for_whom->waits && for_whom->stand == id )
            for_whom->stand = -1;
    }
    if( !element->load_deferred )
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD, id, 0, 0, NULL, NULL, NULL);
    else
        element->anim_seq_id = -1; /* no renderer heard of its track */
    td_scene_free_element_id(scene, id);
}

/* Drop the renderer's zones at (x, z) but the one tagged `but`. */
static void
td_stream_drop_older(
    struct ToriDraw_Scene* scene,
    int x,
    int z,
    uint32_t but)
{
    int kept = 0;

    for( int i = 0; i < scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent sent = scene->zones_sent[i];

        if( sent.x != x || sent.z != z || sent.tag == but )
        {
            scene->zones_sent[kept++] = sent;
            continue;
        }
        td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.tag, 0);
        td_zone_sent_release(&sent);
    }
    scene->zones_sent_count = kept;
}

/* Zone `index` is drawn as it is now from here on; what stood in for it goes. */
static void
td_stream_show(
    struct ToriDraw_Scene* scene,
    int index)
{
    struct ToriDraw_ZoneStream* s = scene->stream;
    struct ToriDraw_ZonePlan* plan = s->plan;
    int const k = s->at[index];

    assert(s->state[index] != TD_STREAM_SHOWN);
    assert(s->state[index] != TD_STREAM_WAITING);
    s->state[index] = TD_STREAM_SHOWN;
    s->shown++;
    if( s->edge[index] )
    {
        s->edge[index] = 0;
        s->edges--;
        s->edges_up--;
    }
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, plan->elements[e]);

        /* Gone, and its slot perhaps someone else's. */
        if( !element || !element->waits )
            continue;
        element->waits = false;
        element->stand = -1;
        scene->anim_list_dirty |= element->anim_seq_id != -1;
    }
    for( int o = s->old_first[index]; o < s->old_first[index + 1]; o++ )
        td_stream_release_old(scene, s->old[o]);
    if( td_scene_zones_on(scene) )
        td_stream_drop_older(
            scene,
            plan->base_x + index % plan->size,
            plan->base_z + index / plan->size,
            plan->tags[k]);
}

/* It can be drawn: from the next turn, if its edges are met (SEAMS). */
static void
td_stream_up(
    struct ToriDraw_ZoneStream* s,
    int index)
{
    s->state[index] = TD_STREAM_UP;
    s->up++;
    s->edges_up += s->edge[index];
}

/* Zone `index`, up, would meet everything beside it. */
static bool
td_stream_meets(
    struct ToriDraw_ZoneStream const* s,
    int index)
{
    int const size = s->plan->size;
    int const x = index % size;
    int const z = index / size;

    if( s->edge[index] )
        return s->edges_up == s->edges;
    if( s->older[index] )
        return true;
    for( int nz = z - 1; nz <= z + 1; nz++ )
        for( int nx = x - 1; nx <= x + 1; nx++ )
            if( nx >= 0 && nz >= 0 && nx < size && nz < size && s->edge[nx + nz * size] )
                return s->edges_up == s->edges;
    return true;
}

int
ToriDraw_SceneElementShown(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* element;

    assert(scene);
    element = td_scene_element_ptr(scene, element_id);
    if( element && element->zone_plus1 )
        return td_zone_element_shown(scene, element, element_id);
    if( !scene->stream )
        return element_id;
    return element && element->waits ? element->stand : element_id;
}

int
ToriDraw_SceneElementStandsFor(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* element;

    assert(scene);
    element = td_scene_element_ptr(scene, element_id);
    if( element && element->zone_plus1 )
        return td_zone_element_stands_for(scene, element, element_id);
    if( !scene->stream )
        return element_id;
    return element && element->stands ? element->stand : element_id;
}

bool
ToriDraw_SceneElementWaits(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* element;

    assert(scene);
    element = td_scene_element_ptr(scene, element_id);
    if( element && element->zone_plus1 )
        return !td_zone_of_element(scene, element)->shown;
    if( !scene->stream )
        return false;
    return element && element->waits;
}

bool
ToriDraw_SceneStreamZoneIsEmpty(
    struct ToriDraw_Scene const* scene,
    int zone)
{
    struct ToriDraw_ZoneStream const* s;

    assert(scene);
    s = scene->stream;
    assert(s);
    assert(zone >= 0);
    assert(zone < s->plan->zone_count);
    return s->plan->first[s->at[zone]] == s->plan->first[s->at[zone] + 1];
}

bool
ToriDraw_SceneStreamZoneIsEdge(
    struct ToriDraw_Scene const* scene,
    int zone)
{
    assert(scene);
    assert(scene->stream);
    assert(zone >= 0);
    assert(zone < scene->stream->plan->zone_count);
    return scene->stream->edge[zone] != 0;
}

int
ToriDraw_SceneStreamNextZone(struct ToriDraw_Scene const* scene)
{
    struct ToriDraw_ZoneStream const* s;

    assert(scene);
    s = scene->stream;
    for( int k = 0; s && k < s->plan->zone_count; k++ )
        if( s->state[s->plan->order[k]] == TD_STREAM_WAITING )
            return s->plan->order[k];
    return -1;
}

void
ToriDraw_SceneElementSetStandIn(
    struct ToriDraw_Scene* scene,
    int element_id,
    int old_element_id)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    element = td_scene_element_ptr(scene, element_id);
    assert(element);
    /* What is on screen there: the old one, or what stands in for it. */
    old_element_id = ToriDraw_SceneElementShown(scene, old_element_id);
    if( old_element_id < 0 || !td_scene_element_ptr(scene, old_element_id) )
        return;
    element->stand = old_element_id;
    element->has_stand = true;
}

bool
ToriDraw_SceneStreamOpen(struct ToriDraw_Scene const* scene)
{
    assert(scene);
    return scene->stream != NULL;
}

/* Every old element: view 0's static ones, and what of the window before had
 * not arrived. */
static bool
td_stream_is_old(
    struct ToriDraw_ZoneStream const* before,
    struct ToriDraw_SceneElement const* element,
    int pool)
{
    return element && !element->dynamic && element->pool != (uint8_t)pool &&
           (element->pool == TORIDRAW_SCENE_POOL_STATIC ||
            (before && element->pool == (uint8_t)before->pool));
}

/* The old elements by the window's zones that show them, and the rest after,
 * those of the zones nearest the window last to go. */
static void
td_stream_old_list(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZoneStream* s,
    struct ToriDraw_ZoneStream const* before,
    int pool)
{
    int const zones = s->plan->zone_count;
    int const size = s->plan->size;
    int count = 0;
    int* fill;

    s->old_first = (int*)TORIDRAW_MALLOC((size_t)(zones + 2) * sizeof(*s->old_first));
    fill = (int*)TORIDRAW_MALLOC((size_t)(zones + 1) * sizeof(*fill));
    assert(s->old_first);
    assert(fill);
    memset(fill, 0, (size_t)(zones + 1) * sizeof(*fill));
    for( int pass = 0; pass < 2; pass++ )
    {
        for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
             id = scene->elements.nodes[id].next )
        {
            struct ToriDraw_SceneElement const* element = td_scene_element_ptr(scene, id);
            int x;
            int z;
            int zone = zones;

            if( !td_stream_is_old(before, element, pool) )
                continue;
            x = td_zone_floor_div(element->world_position.x, TORIDRAW_ZONE_UNITS);
            z = td_zone_floor_div(element->world_position.z, TORIDRAW_ZONE_UNITS);
            if( x >= 0 && z >= 0 && x < size && z < size && s->older[x + z * size] )
                zone = x + z * size;
            if( pass == 0 )
                fill[zone]++;
            else
                s->old[fill[zone]++] = id;
        }
        if( pass == 1 )
            break;
        for( int i = 0; i <= zones; i++ )
        {
            int const n = fill[i];

            s->old_first[i] = count;
            fill[i] = count;
            count += n;
        }
        s->old_first[zones + 1] = count;
        s->old = (int*)TORIDRAW_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(*s->old));
        assert(s->old);
    }
    s->gone = count;
    TORIDRAW_FREE(fill);
}

void
ToriDraw_SceneStreamBegin(
    struct ToriDraw_Scene* scene,
    int pool,
    int moved_tiles_x,
    int moved_tiles_z,
    int old_side,
    uint8_t const* same)
{
    struct ToriDraw_ZoneStream* before;
    struct ToriDraw_ZoneStream* s;
    struct ToriDraw_ZoneFacts facts_new;
    int zones;

    assert(scene);
    assert(pool != TORIDRAW_SCENE_POOL_STATIC);
    assert(td_scene_pool_deferred(scene, pool));
    assert(!scene->world_building);
    assert(scene->zone_window_live.set);
    before = scene->stream;
    s = (struct ToriDraw_ZoneStream*)TORIDRAW_MALLOC(sizeof(*s));
    assert(s);
    memset(s, 0, sizeof(*s));
    s->pool = pool;
    s->plan = td_zone_plan_new(scene, &scene->zone_window_live, pool, TD_ZONE_PICK_ALL);
    zones = s->plan->zone_count;
    s->at = (int*)TORIDRAW_MALLOC((size_t)zones * sizeof(*s->at));
    s->state = (uint8_t*)TORIDRAW_MALLOC((size_t)zones);
    s->older = (uint8_t*)TORIDRAW_MALLOC((size_t)zones);
    s->edge = (uint8_t*)TORIDRAW_MALLOC((size_t)zones);
    assert(s->at);
    assert(s->state);
    assert(s->older);
    assert(s->edge);
    s->turn = (int*)TORIDRAW_MALLOC((size_t)zones * sizeof(*s->turn));
    s->carried = (uint8_t*)TORIDRAW_CALLOC((size_t)zones, 1);
    assert(s->turn);
    assert(s->carried);
    memset(s->state, TD_STREAM_WAITING, (size_t)zones);
    memset(s->older, 0, (size_t)zones);
    memset(s->edge, 0, (size_t)zones);
    for( int k = 0; k < zones; k++ )
        s->at[s->plan->order[k]] = k;
    for( int i = 0; same && i < zones; i++ )
    {
        /* Where it was in the window before. */
        int const bx = i % s->plan->size + moved_tiles_x / TORIDRAW_ZONE_TILES;
        int const bz = i / s->plan->size + moved_tiles_z / TORIDRAW_ZONE_TILES;

        if( !same[i] )
            continue;
        assert(bx >= 0);
        assert(bz >= 0);
        assert(bx < old_side);
        assert(bz < old_side);
        /* Of a window itself still coming in, what it showed. */
        s->older[i] = !before || before->state[bx + bz * old_side] == TD_STREAM_SHOWN ||
                      before->older[bx + bz * old_side];
        s->edge[i] =
            s->older[i] && (bx == 0 || bz == 0 || bx == old_side - 1 || bz == old_side - 1 ||
                            (before && before->edge[bx + bz * old_side]));
        s->edges += s->edge[i];
    }

    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);

        if( !td_stream_is_old(before, element, pool) )
            continue;
        element->stands = false;
        element->waits = false;
        element->withdrawn = false;
        element->world_position.x -= moved_tiles_x * TORIDRAW_ZONE_UNITS / TORIDRAW_ZONE_TILES;
        element->world_position.z -= moved_tiles_z * TORIDRAW_ZONE_UNITS / TORIDRAW_ZONE_TILES;
    }
    for( int e = 0; e < s->plan->element_count; e++ )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, s->plan->elements[e]);
        struct ToriDraw_SceneElement* old;

        assert(element);
        element->waits = true;
        if( !element->has_stand )
        {
            element->stand = -1;
            continue;
        }
        element->has_stand = false;
        old = td_scene_element_ptr(scene, element->stand);
        assert(old);
        /* One old element for one new. */
        assert(!old->stands);
        old->stands = true;
        old->stand = s->plan->elements[e];
    }
    td_stream_old_list(scene, s, before, pool);
    memset(&scene->stream_last, 0, sizeof(scene->stream_last));
    scene->stream_last.zones = zones;
    scene->stream_last.edges = s->edges;
    for( int i = 0; i < zones; i++ )
        scene->stream_last.older += s->older[i];

    memset(&facts_new, 0, sizeof(facts_new));
    td_zone_facts_take(scene, pool, &scene->zone_window_live, &facts_new);
    td_stream_free(scene);
    s->facts_before = scene->zone_facts_drawn;
    memset(&scene->zone_facts_drawn, 0, sizeof(scene->zone_facts_drawn));
    s->plan->facts = facts_new;
    s->plan->pool = TORIDRAW_SCENE_POOL_STATIC;
    scene->stream = s;
    scene->stream_pool_plus1 = pool + 1;

    if( td_scene_zones_on(scene) )
    {
        /* The renderer keeps the zones an older version is drawn from; every
         * other one goes: those still in the window before it moves, or it
         * would be waited for whole, the rest after. */
        for( int after = 0; after < 2; after++ )
        {
            int kept = 0;

            for( int i = 0; i < scene->zones_sent_count; i++ )
            {
                struct ToriDraw_ZoneSent sent = scene->zones_sent[i];
                int const dx = sent.x - s->plan->base_x;
                int const dz = sent.z - s->plan->base_z;
                bool const inside = dx >= 0 && dz >= 0 && dx < s->plan->size && dz < s->plan->size;
                bool const drop = !inside || !sent.presented || sent.retiring ||
                                  !s->older[dx + dz * s->plan->size];

                if( drop && inside == !after )
                {
                    td_scene_emit_zone(
                        scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.tag, 0);
                    td_zone_sent_release(&sent);
                    continue;
                }
                if( !drop && !after )
                {
                    /* Two windows back: nothing says what it was built from. */
                    sent.dirty = sent.dirty || sent.older;
                    sent.older = true;
                }
                scene->zones_sent[kept++] = sent;
            }
            scene->zones_sent_count = kept;
            if( !after )
                td_scene_emit_zone(
                    scene,
                    TORIDRAW_EVENT_WORLD_PRESENT,
                    s->plan->base_x,
                    s->plan->base_z,
                    0u,
                    s->plan->size);
        }
    }
    scene->anim_list_dirty = true;
}

/* A zone's records are its elements that have a model now, whatever their
 * loads are waiting for. */
static void
td_stream_note_waiting(struct ToriDraw_Scene* scene);

static bool
td_stream_member(struct ToriDraw_SceneElement const* element)
{
    return element && element->waits && td_zone_element_sendable(element);
}

void
ToriDraw_SceneStreamZoneArrived(
    struct ToriDraw_Scene* scene,
    int zone)
{
    struct ToriDraw_ZoneStream* s;
    struct ToriDraw_ZonePlan* plan;
    int k;
    int records;
    int held;

    assert(scene);
    s = scene->stream;
    assert(s);
    plan = s->plan;
    assert(zone >= 0);
    assert(zone < plan->zone_count);
    assert(s->state[zone] == TD_STREAM_WAITING);
    k = s->at[zone];
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        int const id = plan->elements[e];
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);

        /* Every element of a waiting zone is there: a removed one is only
         * withdrawn. */
        assert(element);
        assert(element->waits);
        element->pool = TORIDRAW_SCENE_POOL_STATIC;
        element->pending_zone_add = false;
        if( element->withdrawn )
        {
            td_stream_release_old(scene, id);
            continue;
        }
        element->load_deferred = false;
        element->pending_zone_add = td_stream_member(element);
    }
    if( !td_scene_zones_on(scene) )
    {
        for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
        {
            struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, plan->elements[e]);

            if( element && element->waits )
                element->pending_zone_add = false;
        }
        td_stream_up(s, zone);
        td_stream_note_waiting(scene);
        return;
    }

    records = td_zone_plan_members(scene, plan, k);
    {
        /* The keep rule judges against the window the held zone was built
         * for. */
        struct ToriDraw_ZoneFacts const drawn = scene->zone_facts_drawn;

        scene->zone_facts_drawn = s->facts_before;
        held = td_zone_reusable(scene, plan, k, records);
        scene->zone_facts_drawn = drawn;
    }
    s->state[zone] = TD_STREAM_SENT;
    scene->stream_last.kept += held >= 0;
    if( held >= 0 )
        td_zone_emit_keep(scene, plan, k, held);
    else
        td_zone_plan_emit(scene, plan, k, records);
    /* Its last event says it joins the window that is drawn (render/
     * torirs_render.h, ZONE_END and ZONE_KEEP). */
    {
        struct ToriDraw_Event* last = &scene->event_queue.events[scene->event_queue.count - 1];

        assert(last->kind == TORIDRAW_EVENT_ZONE_KEEP || last->kind == TORIDRAW_EVENT_ZONE_END);
        last->zone.size = 1;
    }
    {
        int const at = td_zones_sent_find(
            scene,
            plan->base_x + zone % plan->size,
            plan->base_z + zone / plan->size,
            plan->tags[k]);

        assert(at >= 0);
        scene->zones_sent[at].presented = true;
        scene->zones_sent[at].older = false;
    }
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, plan->elements[e]);

        if( !element || !element->waits )
            continue;
        element->pending_zone_add = false;
        td_scene_reemit_tracks(scene, element, plan->elements[e]);
    }
    /* Kept: the renderer's zone names the new elements from the next frame it
     * draws. */
    if( held >= 0 )
        td_stream_up(s, zone);
    td_stream_note_waiting(scene);
}

/* What a build would make of `element` is what `old` is. */
static bool
td_stream_takes(
    struct ToriDraw_SceneElement const* element,
    struct ToriDraw_SceneElement const* old)
{
    return old && !old->written && ToriDraw_ModelKindIsFull(old->model.kind) &&
           old->world_position.x == element->world_position.x &&
           old->world_position.y == element->world_position.y &&
           old->world_position.z == element->world_position.z;
}

static void
td_stream_take(
    struct ToriDraw_SceneElement* element,
    struct ToriDraw_SceneElement* old)
{
    assert(!ToriDraw_ModelKindIsFull(element->model.kind));
    element->model = old->model;
    element->animation = old->animation;
    element->secondary_animation = old->secondary_animation;
    element->skeletal_animation = old->skeletal_animation;
    element->posed_track = old->posed_track;
    element->posed_track2 = old->posed_track2;
    element->skeletal_play_frames = old->skeletal_play_frames;
    element->anim_seq_id = old->anim_seq_id;
    element->anim_frame = old->anim_frame;
    element->anim_cycle = old->anim_cycle;
    element->anim2_seq_id = old->anim2_seq_id;
    element->anim2_frame = old->anim2_frame;
    element->model_revision = old->model_revision;
    element->posed_frame = old->posed_frame;
    element->posed_frame2 = old->posed_frame2;
    element->posed_primary = old->posed_primary;
    element->is_skeletal = old->is_skeletal;
    element->anim_external = old->anim_external;
    element->anim_loop = old->anim_loop;
    element->seq_late = old->seq_late;
    element->world_position = old->world_position;
    old->model.kind = TORIDRAWMK_NONE;
    old->model.u.model.model = NULL;
}

bool
ToriDraw_SceneStreamZoneCarry(
    struct ToriDraw_Scene* scene,
    int zone)
{
    struct ToriDraw_ZoneStream* s;
    struct ToriDraw_ZonePlan* plan;
    int k;
    int x;
    int z;

    assert(scene);
    s = scene->stream;
    assert(s);
    plan = s->plan;
    assert(zone >= 0);
    assert(zone < plan->zone_count);
    assert(s->state[zone] == TD_STREAM_WAITING);
    k = s->at[zone];
    x = plan->base_x + zone % plan->size;
    z = plan->base_z + zone / plan->size;
    if( !s->older[zone] || s->edge[zone] || !scene->zone_reuse_rule || !s->facts_before.set ||
        !plan->facts.set ||
        !scene->zone_reuse_rule(s->facts_before.bytes, plan->facts.bytes, x, z) )
        return false;
    /* The renderer must be able to keep it too, or it would be drawn from
     * nothing while it is sent again. */
    if( td_scene_zones_on(scene) )
    {
        int const held = td_zones_sent_held(scene, x, z);

        if( scene->zone_reuse_off || held < 0 || scene->zones_sent[held].dirty ||
            scene->zones_sent[held].lost_add )
            return false;
    }
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement const* element =
            td_scene_element_ptr(scene, plan->elements[e]);

        if( element->stand < 0 ||
            !td_stream_takes(element, td_scene_element_ptr(scene, element->stand)) )
            return false;
    }
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, plan->elements[e]);

        td_stream_take(element, td_scene_element_ptr(scene, element->stand));
    }
    s->carried[zone] = 1;
    scene->stream_last.carried++;
    ToriDraw_SceneStreamZoneArrived(scene, zone);
    /* Its old elements have nothing to draw any more. */
    if( s->state[zone] == TD_STREAM_UP )
    {
        s->up--;
        td_stream_show(scene, zone);
    }
    return true;
}

void
ToriDraw_SceneStreamFacts(
    struct ToriDraw_Scene* scene,
    void const* facts,
    size_t bytes)
{
    struct ToriDraw_ZoneFacts* now;

    assert(scene);
    assert(scene->stream);
    assert(facts);
    now = &scene->stream->plan->facts;
    if( !now->set )
        return;
    assert(now->size == bytes);
    memcpy(now->bytes, facts, bytes);
}

void
ToriDraw_SceneStreamZoneUp(
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct ToriDraw_ZoneStream* s;
    int dx;
    int dz;
    int index;

    assert(scene);
    s = scene->stream;
    if( !s )
        return;
    dx = zone_x - s->plan->base_x;
    dz = zone_z - s->plan->base_z;
    if( dx < 0 || dz < 0 || dx >= s->plan->size || dz >= s->plan->size )
        return;
    index = dx + dz * s->plan->size;
    if( s->state[index] == TD_STREAM_SENT && s->plan->tags[s->at[index]] == tag )
        td_stream_up(s, index);
}

bool
ToriDraw_SceneStreamTurn(
    struct ToriDraw_Scene* scene,
    int near_zone_x,
    int near_zone_z,
    int max_frees)
{
    struct ToriDraw_ZoneStream* s;
    int size;

    assert(scene);
    assert(max_frees > 0);
    s = scene->stream;
    if( !s )
        return true;
    size = s->plan->size;
    if( s->up > 0 )
    {
        /* Which of them, before any is shown: the edge zones go together, and
         * with them what waited beside them. */
        int n = 0;

        for( int i = 0; i < s->plan->zone_count; i++ )
            if( s->state[i] == TD_STREAM_UP && td_stream_meets(s, i) )
                s->turn[n++] = i;
        for( int i = 0; i < n; i++ )
        {
            s->up--;
            td_stream_show(scene, s->turn[i]);
        }
    }
    if( !s->revealed )
    {
        bool covered = true;

        for( int dz = near_zone_z - 1; dz <= near_zone_z + 1; dz++ )
            for( int dx = near_zone_x - 1; dx <= near_zone_x + 1; dx++ )
                if( dx >= 0 && dz >= 0 && dx < size && dz < size &&
                    s->state[dx + dz * size] != TD_STREAM_SHOWN && !s->older[dx + dz * size] )
                    covered = false;
        s->revealed = covered;
    }
    while( s->gone > s->old_first[s->plan->zone_count] && max_frees-- > 0 )
        td_stream_release_old(scene, s->old[--s->gone]);
    if( s->shown < s->plan->zone_count || s->gone > s->old_first[s->plan->zone_count] )
        return false;
    td_stream_free(scene);
    return true;
}

bool
ToriDraw_SceneStreamRevealed(struct ToriDraw_Scene const* scene)
{
    assert(scene);
    return !scene->stream || scene->stream->revealed;
}

/* It has arrived and is shown as soon as the renderer has it, or already could
 * be: not one that waits for its neighbours' (SEAMS). */
static bool
td_stream_on_its_way(
    struct ToriDraw_ZoneStream const* s,
    int zone)
{
    return s->state[zone] == TD_STREAM_SENT ||
           (s->state[zone] == TD_STREAM_UP && td_stream_meets(s, zone));
}

bool
ToriDraw_SceneStreamZoneOnItsWay(
    struct ToriDraw_Scene const* scene,
    int zone)
{
    assert(scene);
    if( !scene->stream )
        return false;
    assert(zone >= 0);
    assert(zone < scene->stream->plan->zone_count);
    return td_stream_on_its_way(scene->stream, zone);
}

struct ToriDraw_StreamStats
ToriDraw_SceneStreamLast(struct ToriDraw_Scene const* scene)
{
    assert(scene);
    return scene->stream_last;
}

/* The most zones in hand and not shown, noted as each arrives. */
static void
td_stream_note_waiting(struct ToriDraw_Scene* scene)
{
    int const zones = scene->stream->plan->zone_count;
    int waiting = 0;
    int held = 0;

    for( int i = 0; i < zones; i++ )
    {
        uint8_t const state = scene->stream->state[i];

        if( state != TD_STREAM_SENT && state != TD_STREAM_UP )
            continue;
        held++;
        waiting += state == TD_STREAM_SENT || td_stream_meets(scene->stream, i);
    }
    if( waiting > scene->stream_last.waiting_max )
        scene->stream_last.waiting_max = waiting;
    if( held > scene->stream_last.held_max )
        scene->stream_last.held_max = held;
}

/* The renderer that had the zones is gone (ToriDraw_SceneRendererGone): what
 * has arrived is shown, and sent whole to the next one with the rest of view
 * 0's static pool. */
static void
td_stream_renderer_gone(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_ZoneStream* s = scene->stream;
    bool const off = scene->renderer_resources_off;

    if( !s )
        return;
    scene->renderer_resources_off = true;
    for( int i = 0; i < s->plan->zone_count; i++ )
        if( s->state[i] == TD_STREAM_SENT || s->state[i] == TD_STREAM_UP )
        {
            if( s->state[i] == TD_STREAM_SENT )
                td_stream_up(s, i);
            s->up--;
            td_stream_show(scene, i);
        }
    scene->renderer_resources_off = off;
}
