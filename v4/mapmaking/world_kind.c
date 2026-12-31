/*
 * KIND_WORLD: v3's builder, over the records of the library of the thread that it runs on. The way
 * to a region is v3's own (its sealed tasks for a world, taken in here whole): who asks first for
 * anything of a map makes its builder, which is kept beside the map's words on the shelf, for the
 * zones. What is answered is v4's, for v4 needs less of it and one thing that is otherwise: a loc
 * without a face stands there.
 */
#include "mapmaking/world_kind.h"

#include "game/rs_loc_tasks.h"
#include "mapmaking/zone_models.h"
#include "mem/torirs_mem.h"
#include "task/kinds/task_world.c"
#include "worker/kinds.h"
#include "worker/vertex_maker.h"

/* On the game's thread the models of so many are made and lit in one piece. */
#define LOCS_A_PIECE 8

/* ---- a loc whose model has no face ---- */

/* It stands there like any other, as in the real client: it blocks and has its options. v3's
 * builder would leave it out, so until the region is made the model is said to have one. */
static _Thread_local struct WorldAssetSourceOps t_reads;
static _Thread_local struct WorldAssetSourceOps const* t_v3_reads;

static struct ToriRS_Model*
read_model_or_placeholder(
    void* user,
    int id)
{
    static vertexint_t flat[1];
    static struct ToriRS_Model seems = { .vertex_count = 1, .vertices_y = flat, .face_count = 1 };
    struct ToriRS_Model* const model = t_v3_reads->model(user, id);

    return model && (model->vertex_count == 0 || model->face_count == 0) ? &seems : model;
}

static void
keep_faceless_locs(
    struct WorldBuilder* builder,
    bool stand)
{
    if( builder->assets.ops != &t_reads )
    {
        t_v3_reads = builder->assets.ops;
        t_reads = *t_v3_reads;
        t_reads.model = read_model_or_placeholder;
    }
    builder->assets.ops = stand ? &t_reads : t_v3_reads;
}

/* ---- the region ---- */

static struct ToriDraw_Position
world_position(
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
mix_hash(
    uint32_t name,
    int value)
{
    name = (name ^ (uint32_t)value) * 0x85ebca6bu;
    return name ^ name >> 15;
}

static uint32_t
hash_placement(
    struct WorldBuildPlacement const* p,
    int zone,
    int side)
{
    uint32_t name = 0x9e3779b9u;

    name = mix_hash(name, p->pos_x - zone % side * 1024);
    name = mix_hash(name, p->pos_z - zone / side * 1024);
    name = mix_hash(name, p->level);
    name = mix_hash(name, p->loc_id);
    name = mix_hash(name, p->config_id);
    name = mix_hash(name, p->shape * 8 + p->rotation);
    return mix_hash(name, p->yaw);
}

/* v3 places both halves one after the other. */
static bool
is_second_half(
    struct WorldBuildZones const* z,
    struct WorldBuildPlacement const* p)
{
    struct WorldBuildPlacement const* const before = p - 1;

    return p > z->placements && before->loc_id == p->loc_id && before->x == p->x &&
           before->z == p->z && before->level == p->level && !is_second_half(z, before);
}

static void
write_locs(
    struct WorldBuilder const* builder,
    struct BuiltLoc* out)
{
    struct WorldBuildZones const* const z = &builder->zones;

    for( int zone = 0; zone < z->size * z->size; zone++ )
        for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
        {
            struct WorldBuildPlacement const* const p = &z->placements[z->members[m]];

            /* Every byte of what crosses is said. */
            memset(&out[m], 0, sizeof(out[m]));
            out[m].place = world_position(builder, p);
            out[m].placement_hash = hash_placement(p, zone, z->size);
            out[m].number = z->members[m];
            out[m].sequence = p->binds_seq ? p->seq_id : -1;
            out[m].second = is_second_half(z, p);
        }
}

static char const k_no_ops[5][32];

/* NULL: only how many. */
static int
write_multilocs(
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
write_map(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out)
{
    World_WireScenePut(out, builder->world);
    World_WireProvenancePut(out, builder->world);
    painter_wire_put(out, builder->paint->painter);
}

static void
free_map_bytes(void* bytes)
{
    ToriMem_Free(ToriMem_Net(), bytes);
}

/* `stays_on_thread`: the map's bytes, some megabytes, are a block of their own size. In a parcel
 * ToriMem would take 4 MB for them, whatever they are. */
static struct TaskParcel*
pack_region(
    struct WorldBuilder* builder,
    bool stays_on_thread)
{
    struct WorldBuilderBuild const* const b = &builder->build;
    struct WorldBuildZones const* const z = &builder->zones;
    size_t const firsts = (size_t)(z->size * z->size + 1) * sizeof(int32_t);
    struct BuiltRegion head = { .facts = builder->zone_facts,
                                .zone_x = b->zone_center_x,
                                .zone_z = b->zone_center_z,
                                .scene_size = b->scene_size,
                                .side = z->size,
                                .loc_count = z->member_first[z->size * z->size],
                                .multiloc_count = write_multilocs(builder, NULL) };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct ToriDraw_WireOut out;
    struct TaskParcel* part;
    uint8_t* bytes;

    World_SetLoadComplete(builder->world, true);
    /* Counted, then written where it stays: there is never a second one of it. */
    ToriDraw_WireOutCount(&out);
    write_map(builder, &out);
    head.bytes_size = (int32_t)out.at;
    head.zone_first = TaskLayout_Add(&layout, firsts);
    head.locs = TaskLayout_Add(&layout, (size_t)head.loc_count * sizeof(struct BuiltLoc));
    head.multilocs =
        TaskLayout_Add(&layout, (size_t)head.multiloc_count * sizeof(struct RS_LocChange));
    head.bytes = stays_on_thread ? 0 : TaskLayout_Add(&layout, out.at);
    part = TaskParcel_New(&layout);
    if( stays_on_thread )
    {
        bytes = ToriMem_Alloc(ToriMem_Net(), out.at);
        assert(bytes);
        TaskParcel_Lend(part, bytes, out.at, free_map_bytes);
    }
    else
        bytes = TASK_PARCEL_AT(part, head.bytes, uint8_t);
    TaskParcel_Write(part, at, &head, sizeof(head));
    TaskParcel_Write(part, head.zone_first, z->member_first, firsts);
    write_locs(builder, TASK_PARCEL_AT(part, head.locs, struct BuiltLoc));
    (void)write_multilocs(builder, TASK_PARCEL_AT(part, head.multilocs, struct RS_LocChange));
    ToriDraw_WireOutInto(&out, bytes, (size_t)head.bytes_size);
    write_map(builder, &out);
    assert(out.at == (size_t)head.bytes_size);
    WorldBuilder_RegionPutDone(builder);
    return part;
}

/* ---- a zone ---- */

struct ZoneLocRange
{
    int first;
    int end;
};

/* v3's builder makes a zone whole. Here it is shown some of its locs, as if there were no others.
 * The light comes out the same, for it is of what stands there, made or not. */
static struct ZoneLocRange
limit_zone_locs(
    struct WorldBuilder* builder,
    int zone,
    int from,
    int to)
{
    int* const range = &builder->zones.member_first[zone];
    struct ZoneLocRange const all = { range[0], range[1] };

    range[0] = all.first + from;
    range[1] = all.first + to;
    return all;
}

static void
restore_zone_locs(
    struct WorldBuilder* builder,
    int zone,
    struct ZoneLocRange all)
{
    builder->zones.member_first[zone] = all.first;
    builder->zones.member_first[zone + 1] = all.end;
}

/* v3 takes a loc that draws nothing for one whose model is missing, and says that the zones round
 * it are to be made again in the next map. Not here: `complete`, all models were there. */
static void
build_locs(
    struct WorldBuilder* builder,
    int zone,
    int from,
    int to,
    bool complete)
{
    struct WorldZoneFacts* const facts = &builder->zone_facts;
    struct WorldZoneFacts const before = *facts;
    struct ZoneLocRange const all = limit_zone_locs(builder, zone, from, to);

    WorldBuilder_ZoneMake(builder, zone);
    restore_zone_locs(builder, zone, all);
    if( complete && facts->marks.unsafe_large == before.marks.unsafe_large )
        memcpy(facts->safe, before.safe, sizeof(before.safe));
}

/* The models that the bytes say, one after the other as whoever reads them will have them: the
 * locs' in their order, then the ground's by level, z, x. */
struct VertexBuild
{
    struct ToriDraw_WireIn in;
    struct ToriDraw_Scene* scene;
    struct VertexMaker const* maker;
    uint8_t* out;
    int32_t* from; /* of each, in `out` */
    int count;
};

static void
make_model_vertices(
    struct VertexBuild* b,
    bool wanted,
    struct ToriDraw_Position const* place)
{
    struct ToriDraw_ModelHandle const model = ZoneModels_ReadNext(&b->in, b->scene);
    size_t const bytes = wanted ? b->maker->measure_bytes(model) : 0;
    int32_t* const from = &b->from[b->count++];

    if( bytes > 0 )
        b->maker->make_vertices(model, place, b->out + from[0]);
    from[1] = from[0] + (int32_t)bytes;
    if( model.kind != TORIDRAWMK_NONE )
        ToriDraw_ModelHandleFree(model);
}

static void
make_zone_vertices(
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
    struct VertexBuild b = { .scene = builder->scene, .maker = maker, .out = out, .from = from };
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

        make_model_vertices(&b, !p->binds_seq, &place);
    }
    for( int i = 0; i < 4 * 8 * 8; i++ )
        if( World_TerrainElementAt(builder->world, x0 + i % 8, z0 + i / 8 % 8, i / 64) >= 0 )
            make_model_vertices(
                &b, true, &(struct ToriDraw_Position){ .x = i % 8 * 128, .z = i / 8 % 8 * 128 });
    assert(b.in.at == b.in.size);
    assert(b.count == head.models);
}

static struct TaskParcel*
pack_zone(
    struct WorldMaker* maker,
    int zone,
    int vertex_maker)
{
    struct WorldBuilder* const builder = WorldMaker_BuilderOnly(maker);
    struct ToriDraw_WireOut* const out = WorldMaker_Out(maker);
    struct BuiltZone head = { .facts = builder->zone_facts };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct WorldZoneHead of;
    struct TaskParcel* part;

    WorldBuilder_ZonePut(builder, zone, out);
    head.bytes_size = (int32_t)out->at;
    head.bytes = TaskLayout_Add(&layout, out->at);
    memcpy(&of, out->base, sizeof(of));
    head.content = of.content;
    if( vertex_maker )
    {
        head.vertices_from = TaskLayout_Add(&layout, (size_t)(of.models + 1) * sizeof(int32_t));
        head.vertices = TaskLayout_Add(
            &layout, (size_t)of.faces * VertexMaker_GetByNumber(vertex_maker)->face_bytes);
    }
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, head.bytes, out->base, out->at);
    if( vertex_maker )
        make_zone_vertices(
            builder,
            zone,
            out,
            VertexMaker_GetByNumber(vertex_maker),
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
build_zone_step(
    struct TaskSealed* self,
    struct WorldKindState* state,
    int zone)
{
    struct WorldMaker* const maker = state->to_region.maker;
    struct WorldBuilder* builder = WorldMaker_BuilderOnly(maker);
    int const locs = builder->zones.member_first[zone + 1] - builder->zones.member_first[zone];
    int const end =
        self->away || state->next_loc + LOCS_A_PIECE > locs ? locs : state->next_loc + LOCS_A_PIECE;
    struct ZoneLocRange all;
    int count;

    if( !state->zone_begun )
    {
        state->zone_begun = true;
        count = WorldBuilder_ZoneLocs(builder, zone, WorldMaker_Ids(maker), WORLD_MAKER_IDS);
        if( count > 0 )
            return need_records(
                self, &state->to_region, count, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
    }
    if( lacking(self) )
        return TaskSealed_Lacks(self);
    if( state->next_loc == locs )
    {
        self->emit = pack_zone(
            maker, zone, TASK_PARCEL_READ_ROOT(self->in, struct WorldKindIn)->vertex_maker);
        return TORIRS_STEP_DONE;
    }
    builder = builder_of(self, &state->to_region);
    all = limit_zone_locs(builder, zone, state->next_loc, locs);
    count = WorldBuilder_ZoneModels(builder, zone, WorldMaker_Ids(maker), WORLD_MAKER_IDS);
    restore_zone_locs(builder, zone, all);
    if( count > 0 && !state->models_requested )
    {
        state->models_requested = true;
        return need_records(self, &state->to_region, count, ASSET_KIND_MODEL, 0);
    }
    build_locs(builder, zone, state->next_loc, end, count == 0);
    state->models_requested = false;
    state->next_loc = end;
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
            keep_faceless_locs(WorldMaker_BuilderOnly(to->maker), to->at != AT_REGION);
        if( to->at == AT_REGION )
            self->answers[0].kept->free = free_maker;
        return step;
    }
    if( zone != WORLD_KIND_REGION )
        return build_zone_step(self, state, zone);
    self->emit = pack_region(builder_of(self, to), !self->away);
    return TORIRS_STEP_DONE;
}

void
WorldKind_Free(void* state)
{
    TaskWorld_Free(&((struct WorldKindState*)state)->to_region);
}
