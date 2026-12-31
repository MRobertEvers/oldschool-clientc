/*
 * The Task that brings an asset or a zone onto the GPU, for a renderer that has one: the vertices,
 * then the parts, each a request to the platform (scene/commands.h, struct SceneUpload). The same
 * Task tells a new renderer everything.
 */
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "scheduler/io_queue.h"
#include "toridraw_font.h"
#include "toridraw_model.h"
#include "toridraw_sprite.h"
#include "worker/vertex_maker.h"

#include <assert.h>
#include <string.h>

enum
{
    /* Requests before the Task waits. */
    ASKS_TOGETHER = 8,
    /* LEDGER_UPLOAD counts KB. A call costs as much as so many of them; and v3 sends a sprite by
     * drawing it, which costs as much as so many (measured on a phone: 0.04 ms a call, 0.7 ms a MB,
     * 0.3 ms a sprite). */
    CALL_KB = 64,
    DRAW_KB = 384,
    TEXTURE_KB = 64 /* 128 x 128 */
};

/* What it does next with the one that it is at. */
enum Act
{
    ACT_END,
    ACT_AWAIT_TEXTURES,
    ACT_TELL,
    ACT_BAKE,
    ACT_ASK,
    ACT_AWAIT_ANSWERS
};

struct PartAsk
{
    struct ToriRS_IOAsk ask;
    struct SceneUploadPart part;
};

struct Task_SceneUpload
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
    SceneId id; /* 0: all that is not up, the textures in a first round */
    SceneId at;
    bool textures;
    enum Act act;

    struct SceneUpload what; /* id 0: none, or it was taken back */
    /* ---- of a group: nothing of it is there until the textures are ---- */
    bool prepared;
    uint8_t* vertices; /* those that are made here: so many bytes */
    size_t vertices_here;
    size_t vertices_at;
    int baked;     /* of its things */
    uint32_t bake; /* how many vertices the next piece is */

    struct SceneUploadPart next; /* that is asked for: found by next_act */
    bool opened;                 /* asked for, of a group */
    /* A few parts at a time: first the buffers that they lack, then they. */
    int round;       /* ends before this part */
    int with_buffer; /* those before this one have a buffer, or it is asked for */
    int sent;        /* those before this one are asked for */
    struct PartAsk asks[ASKS_TOGETHER];
    int asked;
    int answered; /* of those */
};

/* ---- the one that it is at ---- */

static void
begin_again(struct Task_SceneUpload* self)
{
    self->opened = false;
    self->round = 0;
    self->with_buffer = 0;
    self->sent = 0;
}

static void
forget_group(struct Task_SceneUpload* self)
{
    ToriMem_Free(ToriMem_Scene(), self->vertices);
    ToriMem_Free(ToriMem_Scene(), self->what.things);
    ToriMem_Free(ToriMem_Scene(), self->what.parts);
    self->vertices = NULL;
    self->what.things = NULL;
    self->what.parts = NULL;
    self->prepared = false;
    begin_again(self);
}

static bool
is_group(struct Task_SceneUpload const* self)
{
    return self->what.is_group;
}

/* False: there is nothing to do for this one, or another Task is at it. */
static bool
take_slot(
    struct Task_SceneUpload* self,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(self->s, id);
    bool const ready = (slot->use == SLOT_ASSET && slot->u.asset.here) ||
                       (slot->use == SLOT_GROUP && slot->u.group.ended);

    if( !ready || slot->up || slot->sender )
        return false;
    slot->sender = self;
    self->what = (struct SceneUpload){ .id = id, .is_group = slot->use == SLOT_GROUP };
    if( slot->use == SLOT_ASSET )
    {
        self->what.kind = slot->u.asset.kind;
        self->what.data = slot->u.asset.data;
    }
    else
        self->what.corner = slot->u.group.corner;
    begin_again(self);
    return true;
}

static void
let_slot_go(struct Task_SceneUpload* self)
{
    if( self->what.id )
        SceneSlot_Get(self->s, self->what.id)->sender = NULL;
    self->what.id = 0;
    forget_group(self);
}

void
SceneUpload_TakeBack(struct Task_SceneUpload* sender)
{
    assert(sender);
    sender->what.id = 0;
}

void
SceneUpload_StrikeOut(
    struct Task_SceneUpload* sender,
    SceneId thing)
{
    assert(sender);
    sender->what.content = 0;
    for( int i = 0; i < sender->what.thing_count; i++ )
        if( sender->what.things && sender->what.things[i].id == thing )
            sender->what.things[i].id = 0;
}

/* The next one is its turn. False: there is none. */
static bool
next_slot(struct Task_SceneUpload* self)
{
    struct Scene* const s = self->s;

    if( self->id )
        return self->at++ < self->id && take_slot(self, self->id);
    while( ++self->at < s->slot_count || self->textures )
    {
        struct SceneSlot const* slot;

        if( self->at >= s->slot_count )
        {
            self->textures = false;
            self->at = 0;
            continue;
        }
        slot = SceneSlot_Get(s, self->at);
        if( self->textures == (slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_TEXTURE) &&
            take_slot(self, self->at) )
            return true;
    }
    return false;
}

/* ---- vertices ---- */

/* Finds room for those that did not come with their thing. */
static void
prepare_group(struct Task_SceneUpload* self)
{
    struct VertexMaker const* const maker = VertexMaker_Get(self->s->needs.vertex_maker);
    struct SceneUpload* const what = &self->what;
    size_t here = 0;

    self->prepared = true;
    self->what.vertex_maker = self->s->needs.vertex_maker;
    self->baked = 0;
    self->vertices_at = 0;
    what->things = Scene_ListThings(self->s, what->id, &what->thing_count);
    what->parts =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)what->thing_count + 1, sizeof(*what->parts));
    assert(what->parts);
    for( int i = 0; i < what->thing_count; i++ )
        here += what->things[i].vertices ? 0 : maker->bytes(what->things[i].model);
    self->vertices_here = here;
}

/* Goes over things from `baked` on, up to one piece's vertices: `make`, or only counts. Returns
 * how many vertices that is; `*end`: up to which thing. */
static uint32_t
bake_things(
    struct Task_SceneUpload* self,
    bool make,
    int* end)
{
    struct VertexMaker const* const maker = VertexMaker_Get(self->what.vertex_maker);
    struct SceneUpload const* const what = &self->what;
    uint32_t count = 0;
    int i = self->baked;

    if( make && !self->vertices )
    {
        self->vertices = ToriMem_Alloc(ToriMem_Scene(), self->vertices_here);
        assert(self->vertices);
    }

    for( ; i < what->thing_count; i++ )
    {
        struct SceneThing* const thing = &what->things[i];
        size_t const bytes = thing->id && !thing->vertices ? maker->bytes(thing->model) : 0;
        uint32_t const vertices = (uint32_t)(bytes / maker->face_bytes * 3);
        struct ToriDraw_Position place = thing->place;

        if( count > 0 && count + vertices > BAKE_AT_MOST )
            break;
        count += vertices;
        if( !make || bytes == 0 )
            continue;
        place.x -= what->corner.x;
        place.z -= what->corner.z;
        thing->vertices = self->vertices + self->vertices_at;
        maker->make(thing->model, &place, self->vertices + self->vertices_at);
        self->vertices_at += bytes;
    }
    *end = i;
    return count;
}

/* ---- parts ---- */

static int
font_kb(struct ToriDraw_Font const* font)
{
    int pixels = 0;

    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        pixels += font->glyph_width[i] * font->glyph_height[i];
    return pixels * 4 / 1024;
}

static int
part_count(struct Task_SceneUpload const* self)
{
    if( is_group(self) )
        return self->what.part_count;
    return self->what.kind == SCENE_SPRITE ? self->what.data.sprite.count : 1;
}

/* What the next request is taken to cost. */
static struct ToriRS_Unit
next_unit(struct Task_SceneUpload const* self)
{
    union SceneData const* const data = &self->what.data;
    int const part = self->next.part;
    int kb;

    if( self->next.step == UPLOAD_OPEN )
        return (struct ToriRS_Unit){ LEDGER_LAND, (uint32_t)self->what.thing_count + 1 };
    if( self->next.step == UPLOAD_MAKE_BUFFER )
        return (struct ToriRS_Unit){ LEDGER_BUFFER, 1 };
    kb = is_group(self)                     ? self->what.parts[part].kb + CALL_KB
         : self->what.kind == SCENE_TEXTURE ? TEXTURE_KB + DRAW_KB
         : self->what.kind == SCENE_FONT
             ? font_kb(data->font) + CALL_KB
             : data->sprite.frames[part]->width * data->sprite.frames[part]->height * 4 / 1024 +
                   DRAW_KB;
    return (struct ToriRS_Unit){ LEDGER_UPLOAD, (uint32_t)kb };
}

/* Finds it. False: there is none, or not before those are answered that are asked for. For they are
 * not mixed: so the scheduler learns what each sort costs. */
static bool
find_next(struct Task_SceneUpload* self)
{
    struct SceneUpload* const what = &self->what;
    bool const sends = self->asked == 0 || self->asks[0].part.step == UPLOAD_SEND;
    int const count = part_count(self);

    if( is_group(self) && !self->opened )
    {
        self->next = (struct SceneUploadPart){ .of = what, .step = UPLOAD_OPEN };
        return true;
    }
    if( self->sent == self->round )
        self->round = count - self->sent > ASKS_TOGETHER ? self->sent + ASKS_TOGETHER : count;
    while( self->with_buffer < self->round &&
           (!is_group(self) || what->parts[self->with_buffer].has_buffer) )
        self->with_buffer++;
    if( self->with_buffer < self->round )
    {
        self->next = (struct SceneUploadPart){ .of = what,
                                               .step = UPLOAD_MAKE_BUFFER,
                                               .part = self->with_buffer };
        return self->asked == 0 || !sends;
    }
    self->next = (struct SceneUploadPart){ .of = what, .step = UPLOAD_SEND, .part = self->sent };
    return sends && self->sent < self->round;
}

static void
ask_next(
    struct Task_SceneUpload* self,
    struct ToriRS_IODoor* door)
{
    struct PartAsk* const ask = &self->asks[self->asked++];

    ask->part = self->next;
    IoQueue_PutUpload(door, &ask->ask, &ask->part, next_unit(self));
    if( self->next.step == UPLOAD_OPEN )
    {
        self->opened = true;
        self->what.held = false;
        self->what.content = SceneSlot_Get(self->s, self->what.id)->u.group.content;
    }
    else if( self->next.step == UPLOAD_MAKE_BUFFER )
        self->with_buffer++;
    else
        self->sent++;
    self->s->counts.uploads++;
    /* From here on the renderer may have something of it. */
    SceneSlot_Get(self->s, self->what.id)->told = true;
}

/* All that were asked for are answered. */
static void
take_answers(struct Task_SceneUpload* self)
{
    self->asked = 0;
    self->answered = 0;
}

/* ---- */

/* Of one that is up when its turn comes, for nothing of it is asked for. */
static bool
goes_up(struct Task_SceneUpload const* self)
{
    return self->s->needs.uploads &&
           (is_group(self) ? SceneSlot_Get(self->s, self->what.id)->u.group.kind == SCENE_STILL
                           : SceneKind_GoesUp(self->what.kind));
}

static enum Act
next_act(struct Task_SceneUpload* self)
{
    struct Scene* const s = self->s;
    enum Act const wait = self->asked > 0 ? ACT_AWAIT_ANSWERS : ACT_END;
    int end;

    if( !self->what.id || SceneSlot_Get(s, self->what.id)->up )
        return wait;
    /* The renderer has begun again since: what it had is gone, or was never done. */
    if( self->asked == 0 && (self->opened || self->sent > 0) && self->what.begin != s->begins )
        begin_again(self);
    /* Another renderer wants others, or none. */
    if( self->prepared && (!s->needs.uploads || self->what.vertex_maker != s->needs.vertex_maker) )
    {
        if( self->asked > 0 )
            return wait;
        forget_group(self);
    }
    if( self->asked == 0 && !self->opened && Scene_WaitsForTextures(s, self->what.id) )
        return ACT_AWAIT_TEXTURES;
    if( !goes_up(self) )
        return self->asked > 0 ? wait : ACT_TELL;
    if( is_group(self) && !self->prepared )
        prepare_group(self);
    if( self->asked > 0 && self->asks[0].part.step == UPLOAD_OPEN )
        return wait;
    /* It is asked whether the renderer has it still before anything is made for it. */
    if( is_group(self) && self->opened && self->what.held )
        return ACT_TELL;
    if( is_group(self) && self->opened && self->baked < self->what.thing_count )
    {
        self->bake = bake_things(self, false, &end);
        if( self->bake > 0 )
            return ACT_BAKE;
        self->baked = end;
    }
    if( self->asked < ASKS_TOGETHER && find_next(self) )
        return ACT_ASK;
    return self->asked > 0 ? wait : ACT_TELL;
}

/* It is there. */
static void
finish(struct Task_SceneUpload* self)
{
    struct Scene* const s = self->s;
    struct SceneSlot const* const slot = SceneSlot_Get(s, self->what.id);

    if( slot->use == SLOT_GROUP && !goes_up(self) )
    {
        Scene_TellGroup(s, self->what.id);
        return;
    }
    s->counts.held += self->what.held;
    Scene_ComeUp(s, self->what.id);
}

/* After a turn's wait things may be otherwise: then it is not done. */
static bool
is_next(
    struct Task_SceneUpload* self,
    enum Act act)
{
    return next_act(self) == act;
}

static enum ToriRS_TaskStep
upload_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneUpload* const self = (struct Task_SceneUpload*)task;

    PT_BEGIN(&self->pt);
    while( next_slot(self) )
    {
        while( (self->act = next_act(self)) != ACT_END )
            if( self->act == ACT_AWAIT_TEXTURES )
                TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &self->s->textures_here);
            else if( self->act == ACT_TELL )
            {
                TASK_YIELD_BEFORE(self, LEDGER_SMALL, 1);
                if( is_next(self, ACT_TELL) )
                    finish(self);
            }
            else if( self->act == ACT_BAKE )
            {
                TASK_YIELD_BEFORE(self, LEDGER_BAKE, self->bake);
                if( is_next(self, ACT_BAKE) )
                {
                    (void)bake_things(self, true, &self->baked);
                    self->s->counts.bakes++;
                }
            }
            else if( self->act == ACT_ASK )
            {
                TASK_YIELD_BEFORE(self, next_unit(self).kind, next_unit(self).amount);
                if( is_next(self, ACT_ASK) )
                    ask_next(self, pass->door);
            }
            else
            {
                for( self->answered = 0; self->answered < self->asked; self->answered++ )
                {
                    if( ToriRS_Trigger_Primed(&self->asks[self->answered].ask.landed) )
                        TASK_AWAIT_READ(self, &self->asks[self->answered].ask);
                    ToriRS_IO_ClearItem(&self->asks[self->answered].ask.item);
                }
                take_answers(self);
            }
        let_slot_go(self);
    }
    PT_END(&self->pt);
}

static void
upload_free(struct ToriRS_Task* task)
{
    struct Task_SceneUpload* const self = (struct Task_SceneUpload*)task;

    for( int i = 0; i < ASKS_TOGETHER; i++ )
        ToriRS_IO_Drop(&self->asks[i].ask, task->completed);
    let_slot_go(self);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable const k_upload = { .step = upload_step, .free = upload_free };

static struct ToriRS_Task*
new_upload(
    struct Scene* s,
    SceneId id)
{
    struct Task_SceneUpload* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(s);
    self->task.vtable = &k_upload;
    strcpy(self->task.name, "SceneUpload");
    self->s = s;
    self->id = id;
    self->at = id ? id - 1 : 0;
    self->textures = !id;
    PT_INIT(&self->pt);
    return &self->task;
}

struct ToriRS_Task*
CreateTask_SceneUploadAll(struct Scene* s)
{
    return new_upload(s, 0);
}

struct ToriRS_Task*
CreateTask_SceneUpload(
    struct Scene* s,
    SceneId id)
{
    assert(id > 0);
    return new_upload(s, id);
}
