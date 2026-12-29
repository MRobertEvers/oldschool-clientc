#include "task/kinds/task_world.h"

#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_maker.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

enum
{
    /* To the region. */
    AT_WINDOW = 0,
    AT_RECORDS,
    AT_GROUND,
    AT_FACTS,
    AT_BUILD,
    AT_REGION,
    /* A zone's own way from there. */
    AT_LOCS,
    AT_LOCS_AGAIN,
    AT_MODELS,
    AT_MADE,
};

/* ---- what is needed ------------------------------------------------------- */

static struct TaskWorldWindow const*
window_of(struct TaskSealed const* self)
{
    return TASK_PARCEL_READ_ROOT(self->answers[0].parcel, struct TaskWorldWindow);
}

/* `count` records of one kind, in the maker's ids. */
static enum ToriRS_TaskStep
need_records(
    struct TaskSealed* self,
    struct TaskWorldState const* state,
    int count,
    int kind,
    int variant)
{
    struct CacheLibraryNeed head = { .cache = window_of(self)->need.cache,
                                     .what = CACHE_LIBRARY_RECORDS,
                                     .record_count = count };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    int const* const ids = WorldMaker_Ids(state->maker);
    struct CacheLibraryRecord* records;

    assert(count > 0);
    assert(count <= WORLD_MAKER_IDS);
    head.records = TaskLayout_Add(&layout, (size_t)count * sizeof(*records));
    self->need = TaskParcel_New(&layout);
    TaskParcel_Write(self->need, at, &head, sizeof(head));
    records = TASK_PARCEL_AT(self->need, head.records, struct CacheLibraryRecord);
    for( int i = 0; i < count; i++ )
        records[i] = (struct CacheLibraryRecord){ kind, ids[i], variant };
    return TORIRS_STEP_WAIT;
}

static enum ToriRS_TaskStep
need_window(struct TaskSealed* self)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(struct CacheLibraryNeed));

    self->need = TaskParcel_New(&layout);
    TaskParcel_Write(self->need, at, &window_of(self)->need, sizeof(struct CacheLibraryNeed));
    return TORIRS_STEP_WAIT;
}

/* What this loop's store lacks, that the client has and could not put there: made
 * without, it would be another world. */
static int
lacking(struct TaskSealed* self)
{
    struct CacheLibraryHave const* const have =
        self->have ? TASK_PARCEL_READ_ROOT(self->have, struct CacheLibraryHave) : NULL;

    if( !have || have->missing == 0 )
        return 0;
    self->lacks = have->missing_kind + 1;
    return 1;
}

/* ---- to the region -------------------------------------------------------- */

static struct WorldBuilder*
builder_of(
    struct TaskSealed const* self,
    struct TaskWorldState const* state)
{
    /* One that needed no record has no library, and reads none. */
    if( !self->library )
        return WorldMaker_BuilderOnly(state->maker);
    return WorldMaker_Builder(state->maker, self->library);
}

static int
one_unit(void* userdata)
{
    (void)userdata;
    return 1;
}

/* Kept with a window in a maker's place: it cannot be made in this loop. */
static int const k_no_maker = 0;

static void
free_nothing(void* value)
{
    (void)value;
}

/* The window's tasks after this one end at once. */
static enum ToriRS_TaskStep
give_up(struct TaskSealed* self)
{
    struct TaskKept* const kept = self->answers[0].kept;

    assert(!kept->value);
    *kept = (struct TaskKept){ .value = (void*)&k_no_maker, .free = free_nothing };
    return TaskSealed_Lacks(self);
}

/* The region is there: the maker is kept for the zones. */
static void
keep(
    struct TaskSealed* self,
    struct TaskWorldState* state)
{
    struct TaskKept* const kept = self->answers[0].kept;

    assert(!kept->value);
    *kept = (struct TaskKept){ .value = state->maker, .free = WorldMaker_Free };
    state->own = 0;
    state->at = AT_REGION;
}

/* A step towards a builder that has the window's region. */
static enum ToriRS_TaskStep
to_region(
    struct TaskSealed* self,
    struct TaskWorldState* state)
{
    if( state->at == AT_WINDOW )
    {
        /* Taken down: nobody wants it any more. */
        if( self->answers[0].status != TASK_OK )
            return TaskSealed_Fail(self);
        if( self->answers[0].kept->value == &k_no_maker )
            return TaskSealed_Lacks(self);
        if( self->answers[0].kept->value )
        {
            state->maker = self->answers[0].kept->value;
            state->at = AT_REGION;
            return TORIRS_STEP_MORE;
        }
        if( self->answers[0].making )
            return TaskSealed_WaitForKept(self);
        self->making = 1;
        state->at = AT_RECORDS;
        return need_window(self);
    }
    if( state->at == AT_RECORDS )
    {
        if( lacking(self) )
            return give_up(self);
        state->maker = WorldMaker_New(self->answers[0].parcel, self->have);
        state->own = 1;
        state->at = AT_GROUND;
    }
    if( state->at == AT_GROUND && WorldBuilder_AtLocs(builder_of(self, state)) )
    {
        int const count = WorldBuilder_RegionWants(
            builder_of(self, state), WorldMaker_Ids(state->maker), WORLD_MAKER_IDS);

        /* How high each stands, of those nobody has seen. */
        state->at = AT_FACTS;
        if( count > 0 )
            return need_records(self, state, count, ASSET_KIND_MODEL, 0);
        state->at = AT_BUILD;
    }
    if( state->at == AT_FACTS )
    {
        if( lacking(self) )
            return give_up(self);
        state->at = AT_BUILD;
    }
    assert(state->at == AT_GROUND || state->at == AT_BUILD);
    if( WorldBuilder_BuildStep(builder_of(self, state), one_unit, NULL) )
        keep(self, state);
    return TORIRS_STEP_MORE;
}

/* ---- the region ----------------------------------------------------------- */

static struct TaskParcel*
region_part(
    struct TaskSealed const* self,
    struct TaskWorldState const* state)
{
    struct WorldBuilder* const builder = builder_of(self, state);
    struct TaskParcel const* const said = WorldMaker_Have(state->maker);
    struct CacheLibraryHave const* const have =
        TASK_PARCEL_READ_ROOT(said, struct CacheLibraryHave);
    struct TaskWorldRegionOut head = { .loc_count = have->loc_count,
                                       .elements = builder->zones.placement_count,
                                       .units = builder->build.units,
                                       .rounds = have->rounds,
                                       .failed = have->failed,
                                       .models = have->model_count };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct ToriDraw_WireOut out;
    struct TaskParcel* part;

    /* Counted, then written where it stays: there is never a second one of it. */
    ToriDraw_WireOutCount(&out);
    WorldBuilder_RegionPut(builder, &out);
    head.size = (int32_t)out.at;
    head.bytes = TaskLayout_Add(&layout, out.at);
    head.locs = TaskLayout_Add(&layout, (size_t)have->loc_count * sizeof(int32_t));
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    ToriDraw_WireOutInto(
        &out, TASK_PARCEL_AT(part, head.bytes, uint8_t), (size_t)head.size);
    WorldBuilder_RegionPut(builder, &out);
    assert(out.at == (size_t)head.size);
    WorldBuilder_RegionPutDone(builder);
    TaskParcel_Write(
        part,
        head.locs,
        TASK_PARCEL_READ_AT(said, have->locs, void),
        (size_t)have->loc_count * sizeof(int32_t));
    return part;
}

enum ToriRS_TaskStep
TaskWorldRegion_Begin(struct TaskSealed* self)
{
    TaskSealed_Ask(self, TASK_PARCEL_READ_ROOT(self->in, struct TaskWorldRegionIn)->window);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskWorldRegion_Step(struct TaskSealed* self)
{
    struct TaskWorldState* const state = self->state;

    if( state->at != AT_REGION )
        return to_region(self, state);
    self->emit = region_part(self, state);
    return TORIRS_STEP_DONE;
}

/* ---- a zone --------------------------------------------------------------- */

static struct TaskParcel*
zone_part(
    struct WorldMaker* maker,
    int zone)
{
    struct TaskWorldZoneOut head = { 0 };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct ToriDraw_WireOut* const out = WorldMaker_Out(maker);
    struct TaskParcel* part;

    WorldBuilder_ZonePut(WorldMaker_BuilderOnly(maker), zone, out);
    head.size = (int32_t)out->at;
    head.bytes = TaskLayout_Add(&layout, out->at);
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    TaskParcel_Write(part, head.bytes, out->base, out->at);
    WorldMaker_OutDone(maker);
    return part;
}

enum ToriRS_TaskStep
TaskWorldZone_Begin(struct TaskSealed* self)
{
    TaskSealed_Ask(self, TASK_PARCEL_READ_ROOT(self->in, struct TaskWorldZoneIn)->window);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskWorldZone_Step(struct TaskSealed* self)
{
    struct TaskWorldState* const state = self->state;
    struct TaskWorldZoneIn const* const in =
        TASK_PARCEL_READ_ROOT(self->in, struct TaskWorldZoneIn);
    int count;

    if( state->at < AT_REGION )
        return to_region(self, state);
    if( state->at == AT_REGION )
    {
        count = WorldBuilder_ZoneLocs(
            WorldMaker_BuilderOnly(state->maker),
            in->zone,
            WorldMaker_Ids(state->maker),
            WORLD_MAKER_IDS);
        state->at = AT_LOCS;
        /* None: tiles alone, or all made when its neighbours were lit. */
        if( count > 0 )
            return need_records(self, state, count, ASSET_KIND_CONFIG, ASSET_CONFIG_LOC);
    }
    if( state->at >= AT_LOCS && state->at < AT_MODELS )
    {
        if( lacking(self) )
            return TaskSealed_Lacks(self);
        count = WorldBuilder_ZoneModels(
            builder_of(self, state), in->zone, WorldMaker_Ids(state->maker), WORLD_MAKER_IDS);
        /* Asked again once they came: another zone may have been let go, and
         * with it the last copy of what this one was to be copied from. What is
         * asked for twice and not there is nowhere. */
        state->at++;
        if( count > 0 )
            return need_records(self, state, count, ASSET_KIND_MODEL, 0);
        state->at = AT_MODELS;
    }
    if( state->at == AT_MODELS )
    {
        if( lacking(self) )
            return TaskSealed_Lacks(self);
        WorldBuilder_ZoneMake(builder_of(self, state), in->zone);
        state->at = AT_MADE;
        return TORIRS_STEP_MORE;
    }
    assert(state->at == AT_MADE);
    self->emit = zone_part(state->maker, in->zone);
    WorldBuilder_ZonePutDone(WorldMaker_BuilderOnly(state->maker), in->zone);
    return TORIRS_STEP_DONE;
}

/* ---- both ----------------------------------------------------------------- */

void
TaskWorld_Free(void* state)
{
    struct TaskWorldState* const self = state;

    if( self->own )
        WorldMaker_Free(self->maker);
}

void
TaskWorld_Prepare(void)
{
    WorldBuilder_PrepareStatics();
    ToriDraw_PrepareStatics();
}
