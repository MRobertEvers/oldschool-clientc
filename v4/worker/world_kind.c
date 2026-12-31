/*
 * KIND_WORLD: v3's builder, over the records of the library of the thread that it runs on. The way
 * to a region is v3's own (its sealed tasks for a world, taken in here whole): who asks first for
 * anything of a map makes its builder, which is kept beside the map's words on the shelf, for the
 * zones. What is answered is v4's, for v4 needs less of it and one thing that is otherwise: a loc
 * without a face stands there.
 */
#include "worker/world_kind.h"

#include "game/rs_loc_tasks.h"
#include "task/kinds/task_world.c"
#include "worker/kinds.h"
#include "worker/vertex_maker.h"
#include "worker/zone_models.h"

/* On the game's thread the models of so many are made and lit in one piece. */
#define LOCS_A_PIECE 8

/* ---- a loc whose model has no face ---- */

/* It stands there like any other, as in the real client: it blocks and has its options. v3's
 * builder would leave it out, so until the region is made the model is said to have one. */
static _Thread_local struct WorldAssetSourceOps t_reads;
static _Thread_local struct WorldAssetSourceOps const* t_v3_reads;

static struct ToriRS_Model*
read_model(
    void* user,
    int id)
{
    static vertexint_t flat[1];
    static struct ToriRS_Model seems = { .vertex_count = 1, .vertices_y = flat, .face_count = 1 };
    struct ToriRS_Model* const model = t_v3_reads->model(user, id);

    return model && (model->vertex_count == 0 || model->face_count == 0) ? &seems : model;
}

static void
let_faceless_stand(
    struct WorldBuilder* builder,
    bool stand)
{
    if( builder->assets.ops != &t_reads )
    {
        t_v3_reads = builder->assets.ops;
        t_reads = *t_v3_reads;
        t_reads.model = read_model;
    }
    builder->assets.ops = stand ? &t_reads : t_v3_reads;
}

/* ---- the region ---- */

static struct ToriDraw_Position
place_of(
    struct WorldBuilder const* builder,
    struct WorldBuildPlacement const* p)
{
    return (struct ToriDraw_Position){
        .x = p->pos_x + builder->world->_base_tile_x * 128,
        .y = p->pos_y,
        .z = p->pos_z + builder->world->_base_tile_z * 128,
        .yaw = p->yaw,
    };
}

static uint32_t
mix(
    uint32_t name,
    int value)
{
    name = (name ^ (uint32_t)value) * 0x85ebca6bu;
    return name ^ name >> 15;
}

static uint32_t
name_of(
    struct WorldBuildPlacement const* p,
    int zone,
    int side)
{
    uint32_t name = 0x9e3779b9u;

    name = mix(name, p->pos_x - zone % side * 1024);
    name = mix(name, p->pos_z - zone / side * 1024);
    name = mix(name, p->level);
    name = mix(name, p->loc_id);
    name = mix(name, p->config_id);
    name = mix(name, p->shape * 8 + p->rotation);
    return mix(name, p->yaw);
}

/* v3 places both halves one after the other. */
static bool
is_second(
    struct WorldBuildZones const* z,
    struct WorldBuildPlacement const* p)
{
    struct WorldBuildPlacement const* const before = p - 1;

    return p > z->placements && before->loc_id == p->loc_id && before->x == p->x &&
           before->z == p->z && before->level == p->level && !is_second(z, before);
}

static void
put_locs(
    struct WorldBuilder const* builder,
    struct MadeLoc* out)
{
    struct WorldBuildZones const* const z = &builder->zones;

    for( int zone = 0; zone < z->size * z->size; zone++ )
        for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
        {
            struct WorldBuildPlacement const* const p = &z->placements[z->members[m]];

            /* Every byte of what crosses is said. */
            memset(&out[m], 0, sizeof(out[m]));
            out[m].place = place_of(builder, p);
            out[m].name = name_of(p, zone, z->size);
            out[m].number = z->members[m];
            out[m].sequence = p->binds_seq ? p->seq_id : -1;
            out[m].second = is_second(z, p);
        }
}

static char const k_no_ops[5][32];

/* NULL: only how many. */
static int
put_multilocs(
    struct WorldBuilder* builder,
    struct RS_LocChange* out)
{
    struct World_EntityPool const* const pool = &builder->world->entities.scenery;
    int count = 0;

    for( int i = 0; i < pool->count; i++ )
    {
        struct WorldEntity_Scenery const* loc;

        if( !World_EntityPoolIsActive(pool, i) )
            continue;
        loc = World_EntityPoolAt(pool, i);
        if( WorldAssets_Location(&builder->assets, loc->loc_id)->transform_count <= 0 )
            continue;
        if( out )
            RS_LocChange_Fill(
                &out[count],
                loc->grid_position.x,
                loc->grid_position.z,
                loc->grid_position.level,
                loc->loc_id,
                loc->shape,
                loc->angle,
                0x1f,
                k_no_ops);
        count++;
    }
    for( int i = 0; i < WorldBuilder_HiddenLocCount(builder); i++, count++ )
    {
        struct WorldBuilderHiddenLoc const* const loc = WorldBuilder_HiddenLocGet(builder, i);

        if( out )
            RS_LocChange_Fill(
                &out[count],
                loc->scene_x,
                loc->scene_z,
                loc->level,
                loc->loc_id,
                loc->shape,
                loc->angle,
                0x1f,
                k_no_ops);
    }
    return count;
}

static void
put_map(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out)
{
    World_WireScenePut(out, builder->world);
    World_WireProvenancePut(out, builder->world);
    painter_wire_put(out, builder->paint->painter);
}

static struct TaskParcel*
made_region(struct WorldBuilder* builder)
{
    struct WorldBuilderBuild const* const b = &builder->build;
    struct WorldBuildZones const* const z = &builder->zones;
    size_t const firsts = (size_t)(z->size * z->size + 1) * sizeof(int32_t);
    struct MadeRegion head = { .facts = builder->zone_facts,
                               .zone_x = b->zone_center_x,
                               .zone_z = b->zone_center_z,
                               .scene_size = b->scene_size,
                               .side = z->size,
                               .loc_count = z->member_first[z->size * z->size],
                               .multiloc_count = put_multilocs(builder, NULL) };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct ToriDraw_WireOut out;
    struct TaskParcel* part;

    World_SetLoadComplete(builder->world, true);
    /* Counted, then written where it stays: there is never a second one of it. */
    ToriDraw_WireOutCount(&out);
    put_map(builder, &out);
    head.bytes_size = (int32_t)out.at;
    head.zone_first = TaskLayout_Add(&layout, firsts);
    head.locs = TaskLayout_Add(&layout, (size_t)head.loc_count * sizeof(struct MadeLoc));
    head.multilocs =
        TaskLayout_Add(&layout, (size_t)head.multiloc_count * sizeof(struct RS_LocChange));
    head.bytes = TaskLayout_Add(&layout, out.at);
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    TaskParcel_Write(part, head.zone_first, z->member_first, firsts);
    put_locs(builder, TASK_PARCEL_AT(part, head.locs, struct MadeLoc));
    (void)put_multilocs(builder, TASK_PARCEL_AT(part, head.multilocs, struct RS_LocChange));
    ToriDraw_WireOutInto(&out, TASK_PARCEL_AT(part, head.bytes, uint8_t), (size_t)head.bytes_size);
    put_map(builder, &out);
    assert(out.at == (size_t)head.bytes_size);
    WorldBuilder_RegionPutDone(builder);
    return part;
}

/* ---- a zone ---- */

struct Shown
{
    int first;
    int end;
};

/* v3's builder makes a zone whole. Here it is shown some of its locs, as if there were no others.
 * The light comes out the same, for it is of what stands there, made or not. */
static struct Shown
show_locs(
    struct WorldBuilder* builder,
    int zone,
    int from,
    int to)
{
    int* const range = &builder->zones.member_first[zone];
    struct Shown const all = { range[0], range[1] };

    range[0] = all.first + from;
    range[1] = all.first + to;
    return all;
}

static void
show_all(
    struct WorldBuilder* builder,
    int zone,
    struct Shown all)
{
    builder->zones.member_first[zone] = all.first;
    builder->zones.member_first[zone + 1] = all.end;
}

/* v3 takes a loc that draws nothing for one whose model is missing, and says that the zones round
 * it are to be made again in the next map. Not here: `complete`, all models were there. */
static void
make_locs(
    struct WorldBuilder* builder,
    int zone,
    int from,
    int to,
    bool complete)
{
    struct WorldZoneFacts* const facts = &builder->zone_facts;
    struct WorldZoneFacts const before = *facts;
    struct Shown const all = show_locs(builder, zone, from, to);

    WorldBuilder_ZoneMake(builder, zone);
    show_all(builder, zone, all);
    if( complete && facts->marks.unsafe_large == before.marks.unsafe_large )
        memcpy(facts->safe, before.safe, sizeof(before.safe));
}

/* The models that the bytes say, one after the other as whoever reads them will have them: the
 * locs' in their order, then the ground's by level, z, x. */
struct Baking
{
    struct ToriDraw_WireIn in;
    struct ToriDraw_Scene* scene;
    struct VertexMaker const* maker;
    uint8_t* out;
    int32_t* from; /* of each, in `out` */
    int count;
};

static void
bake_next(
    struct Baking* b,
    bool wanted,
    struct ToriDraw_Position const* place)
{
    struct ToriDraw_ModelHandle const model = ZoneModels_ReadNext(&b->in, b->scene);
    size_t const bytes = wanted ? b->maker->bytes(model) : 0;
    int32_t* const from = &b->from[b->count++];

    if( bytes > 0 )
        b->maker->make(model, place, b->out + from[0]);
    from[1] = from[0] + (int32_t)bytes;
    if( model.kind != TORIDRAWMK_NONE )
        ToriDraw_ModelHandleFree(model);
}

static void
bake_zone(
    struct WorldBuilder* builder,
    int zone,
    struct ToriDraw_WireOut const* bytes,
    struct VertexMaker const* maker,
    uint8_t* out,
    int32_t* from)
{
    struct WorldBuildZones const* const z = &builder->zones;
    int const x0 = zone % z->size * 8;
    int const z0 = zone / z->size * 8;
    struct Baking b = { .scene = builder->scene, .maker = maker, .out = out, .from = from };
    struct WorldZoneHead head;

    from[0] = 0; /* a parcel comes with what was there before */
    ToriDraw_WireIn(&b.in, bytes->base, bytes->at);
    ToriDraw_WireGet(&b.in, &head, sizeof(head));
    (void)ToriDraw_WireTake(&b.in, (size_t)head.models * sizeof(int32_t));
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* const p = &z->placements[z->members[m]];
        struct ToriDraw_Position const place = {
            .x = p->pos_x - x0 * 128, .y = p->pos_y, .z = p->pos_z - z0 * 128, .yaw = p->yaw
        };

        bake_next(&b, !p->binds_seq, &place);
    }
    for( int i = 0; i < 4 * 8 * 8; i++ )
        if( World_TerrainElementAt(builder->world, x0 + i % 8, z0 + i / 8 % 8, i / 64) >= 0 )
            bake_next(
                &b, true, &(struct ToriDraw_Position){ .x = i % 8 * 128, .z = i / 8 % 8 * 128 });
    assert(b.in.at == b.in.size);
    assert(b.count == head.models);
}

static uint64_t
mix_wide(
    uint64_t sum,
    int value)
{
    sum = (sum ^ (uint32_t)value) * 0xff51afd7ed558ccdull;
    return sum ^ sum >> 32;
}

/* v3's number (WorldZoneHead.content) is of the models alone. Where each stands is in the region,
 * and it is in the vertices. The same models do stand at another height when a zone is no longer at
 * the edge of its map, and the same water lies on other tiles. */
static uint64_t
content_of(
    struct WorldBuilder const* builder,
    int zone,
    uint64_t of_models)
{
    struct WorldBuildZones const* const z = &builder->zones;
    int const x0 = zone % z->size * 8;
    int const z0 = zone / z->size * 8;
    uint64_t sum = of_models;

    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* const p = &z->placements[z->members[m]];

        sum = mix_wide(sum, p->pos_x - x0 * 128);
        sum = mix_wide(sum, p->pos_y);
        sum = mix_wide(sum, p->pos_z - z0 * 128);
        sum = mix_wide(sum, p->yaw * 2 + p->binds_seq);
    }
    for( int i = 0; i < 4 * 8 * 8; i++ )
        if( World_TerrainElementAt(builder->world, x0 + i % 8, z0 + i / 8 % 8, i / 64) >= 0 )
            sum = mix_wide(sum, i);
    return sum ? sum : 1;
}

static struct TaskParcel*
made_zone(
    struct WorldMaker* maker,
    int zone,
    int vertex_maker)
{
    struct WorldBuilder* const builder = WorldMaker_BuilderOnly(maker);
    struct ToriDraw_WireOut* const out = WorldMaker_Out(maker);
    struct MadeZone head = { .facts = builder->zone_facts };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct WorldZoneHead of;
    struct TaskParcel* part;

    WorldBuilder_ZonePut(builder, zone, out);
    head.bytes_size = (int32_t)out->at;
    head.bytes = TaskLayout_Add(&layout, out->at);
    memcpy(&of, out->base, sizeof(of));
    head.content = content_of(builder, zone, of.content);
    if( vertex_maker )
    {
        head.vertices_from = TaskLayout_Add(&layout, (size_t)(of.models + 1) * sizeof(int32_t));
        head.vertices =
            TaskLayout_Add(&layout, (size_t)of.faces * VertexMaker_Get(vertex_maker)->face_bytes);
    }
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, head.bytes, out->base, out->at);
    if( vertex_maker )
        bake_zone(
            builder,
            zone,
            out,
            VertexMaker_Get(vertex_maker),
            TASK_PARCEL_AT(part, head.vertices, uint8_t),
            TASK_PARCEL_AT(part, head.vertices_from, int32_t));
    TaskParcel_Write(part, at, &head, sizeof(head));
    WorldMaker_OutDone(maker);
    WorldBuilder_ZonePutDone(builder, zone);
    return part;
}

/* The configs of its locs, then some of them after others, each time with the models that are
 * needed for the rest: those of another zone, of which these were to be copies, may have gone
 * meanwhile. What was just asked for and is not there is nowhere. */
static enum ToriRS_TaskStep
zone_step(
    struct TaskSealed* self,
    struct WorldKindState* state,
    int zone)
{
    struct WorldMaker* const maker = state->to_region.maker;
    struct WorldBuilder* builder = WorldMaker_BuilderOnly(maker);
    int const locs = builder->zones.member_first[zone + 1] - builder->zones.member_first[zone];
    int const end =
        self->away || state->next + LOCS_A_PIECE > locs ? locs : state->next + LOCS_A_PIECE;
    struct Shown all;
    int count;

    if( !state->begun )
    {
        state->begun = true;
        count = WorldBuilder_ZoneLocs(builder, zone, WorldMaker_Ids(maker), WORLD_MAKER_IDS);
        if( count > 0 )
            return need_records(
                self, &state->to_region, count, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
    }
    if( lacking(self) )
        return TaskSealed_Lacks(self);
    if( state->next == locs )
    {
        self->emit = made_zone(
            maker, zone, TASK_PARCEL_READ_ROOT(self->in, struct WorldKindIn)->vertex_maker);
        return TORIRS_STEP_DONE;
    }
    builder = builder_of(self, &state->to_region);
    all = show_locs(builder, zone, state->next, locs);
    count = WorldBuilder_ZoneModels(builder, zone, WorldMaker_Ids(maker), WORLD_MAKER_IDS);
    show_all(builder, zone, all);
    if( count > 0 && !state->asked )
    {
        state->asked = true;
        return need_records(self, &state->to_region, count, ASSET_KIND_MODEL, 0);
    }
    make_locs(builder, zone, state->next, end, count == 0);
    state->asked = false;
    state->next = end;
    return TORIRS_STEP_MORE;
}

/* ---- both ---- */

/* With what lighting has left on this thread for its next model. */
static void
free_maker(void* maker)
{
    WorldMaker_Free(maker);
    ToriDraw_NormalsPoolDrain();
}

enum ToriRS_TaskStep
WorldKind_Begin(struct TaskSealed* self)
{
    TaskSealed_Ask(self, TASK_PARCEL_READ_ROOT(self->in, struct WorldKindIn)->window);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
WorldKind_Step(struct TaskSealed* self)
{
    int const zone = TASK_PARCEL_READ_ROOT(self->in, struct WorldKindIn)->zone;
    struct WorldKindState* const state = self->state;
    struct TaskWorldState* const to = &state->to_region;
    enum ToriRS_TaskStep step;

    if( to->at != AT_REGION )
    {
        step = to_region(self, to);
        if( to->maker && step != TORIRS_STEP_DONE )
            let_faceless_stand(WorldMaker_BuilderOnly(to->maker), to->at != AT_REGION);
        if( to->at == AT_REGION )
            self->answers[0].kept->free = free_maker;
        return step;
    }
    if( zone != WORLD_KIND_REGION )
        return zone_step(self, state, zone);
    self->emit = made_region(builder_of(self, to));
    return TORIRS_STEP_DONE;
}

void
WorldKind_Free(void* state)
{
    TaskWorld_Free(&((struct WorldKindState*)state)->to_region);
}
