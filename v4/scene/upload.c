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
    MAX_PARALLEL_REQUESTS = 8,
    /* LEDGER_UPLOAD counts KB. A call costs as much as so many of them; and v3 sends a sprite by
     * drawing it, which costs as much as so many (measured on a phone: 0.04 ms a call, 0.7 ms a MB,
     * 0.3 ms a sprite). */
    CALL_KB = 64,
    DRAW_KB = 384,
    TEXTURE_KB = 64 /* 128 x 128 */
};

/* What it does next with the one that it is at. */
enum UploadAction
{
    UPLOAD_ACTION_END,
    UPLOAD_ACTION_AWAIT_TEXTURES,
    UPLOAD_ACTION_SEND_COMMAND,
    UPLOAD_ACTION_MAKE_VERTICES,
    UPLOAD_ACTION_REQUEST,
    UPLOAD_ACTION_AWAIT_REQUESTS
};

struct UploadRequestSlot
{
    struct ToriRS_IOAsk io_request;
    struct SceneUploadRequest request;
};

struct Task_SceneUpload
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* s;
    SceneId id; /* 0: all that is not up, the textures in a first round */
    SceneId at;
    bool textures;
    enum UploadAction action;

    struct SceneUpload upload; /* id 0: none, or it was taken back */
    /* ---- of a group: nothing of it is there until the textures are ---- */
    bool prepared;
    uint8_t* vertices; /* those that are made here: so many bytes */
    size_t vertices_size;
    size_t vertices_at;
    int sent_instance_count; /* of its things */
    uint32_t vertices_next;  /* how many vertices the next piece is */

    struct SceneUploadRequest next; /* that is asked for: found by choose_action */
    bool chunks_requested;          /* asked for, of a group */
    /* A few parts at a time: first the buffers that they lack, then they. */
    int round_end;   /* ends before this part */
    int with_buffer; /* those before this one have a buffer, or it is asked for */
    int sent_chunks; /* those before this one are asked for */
    struct UploadRequestSlot requests[MAX_PARALLEL_REQUESTS];
    int request_count;
    int answered_count; /* of those */
};

/* ---- the one that it is at ---- */

static void
restart_chunks(struct Task_SceneUpload* self)
{
    self->chunks_requested = false;
    self->round_end = 0;
    self->with_buffer = 0;
    self->sent_chunks = 0;
}

static void
free_group_data(struct Task_SceneUpload* self)
{
    ToriMem_Free(ToriMem_Scene(), self->vertices);
    ToriMem_Free(ToriMem_Scene(), self->upload.instances);
    ToriMem_Free(ToriMem_Scene(), self->upload.chunks);
    self->vertices = NULL;
    self->upload.instances = NULL;
    self->upload.chunks = NULL;
    self->prepared = false;
    restart_chunks(self);
}

static bool
is_group(struct Task_SceneUpload const* self)
{
    return self->upload.is_group;
}

/* False: there is nothing to do for this one, or another Task is at it. */
static bool
claim_slot(
    struct Task_SceneUpload* self,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_GetById(self->s, id);
    bool const ready = (slot->use == SLOT_ASSET && slot->u.asset.is_loaded) ||
                       (slot->use == SLOT_GROUP && slot->u.group.is_complete);

    if( !ready || slot->is_ready || slot->upload_task )
        return false;
    slot->upload_task = self;
    self->upload = (struct SceneUpload){ .id = id, .is_group = slot->use == SLOT_GROUP };
    if( slot->use == SLOT_ASSET )
    {
        self->upload.kind = slot->u.asset.kind;
        self->upload.data = slot->u.asset.data;
    }
    else
        self->upload.corner =
            (struct ToriDraw_Position){ .x = slot->u.group.corner_x, .z = slot->u.group.corner_z };
    restart_chunks(self);
    return true;
}

static void
release_slot(struct Task_SceneUpload* self)
{
    if( self->upload.id )
        SceneSlot_GetById(self->s, self->upload.id)->upload_task = NULL;
    self->upload.id = 0;
    free_group_data(self);
}

void
SceneUpload_CancelTask(struct Task_SceneUpload* sender)
{
    assert(sender);
    sender->upload.id = 0;
}

void
SceneUpload_RemoveInstance(
    struct Task_SceneUpload* sender,
    SceneId thing)
{
    assert(sender);
    sender->upload.content_hash = 0;
    for( int i = 0; i < sender->upload.instance_count; i++ )
        if( sender->upload.instances && sender->upload.instances[i].id == thing )
            sender->upload.instances[i].id = 0;
}

/* The next one is its turn. False: there is none. */
static bool
claim_next_slot(struct Task_SceneUpload* self)
{
    struct Scene* const s = self->s;

    if( self->id )
        return self->at++ < self->id && claim_slot(self, self->id);
    while( ++self->at < s->slot_count || self->textures )
    {
        struct SceneSlot const* slot;

        if( self->at >= s->slot_count )
        {
            self->textures = false;
            self->at = 0;
            continue;
        }
        slot = SceneSlot_GetById(s, self->at);
        if( self->textures == (slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_TEXTURE) &&
            claim_slot(self, self->at) )
            return true;
    }
    return false;
}

/* ---- vertices ---- */

/* Finds room for those that did not come with their thing. */
static void
prepare_vertices(struct Task_SceneUpload* self)
{
    struct VertexMaker const* const maker = VertexMaker_GetByNumber(self->s->needs.vertex_maker);
    struct SceneUpload* const what = &self->upload;
    size_t here = 0;

    self->prepared = true;
    self->upload.vertex_maker = self->s->needs.vertex_maker;
    self->sent_instance_count = 0;
    self->vertices_at = 0;
    what->instances = Scene_ListInstances(self->s, what->id, &what->instance_count);
    what->chunks =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)what->instance_count + 1, sizeof(*what->chunks));
    assert(what->chunks);
    for( int i = 0; i < what->instance_count; i++ )
        here += what->instances[i].vertices ? 0 : maker->measure_bytes(what->instances[i].model);
    self->vertices_size = here;
}

/* Goes over things from `baked` on, up to one piece's vertices: `make`, or only counts. Returns
 * how many vertices that is; `*end`: up to which thing. */
static uint32_t
make_instance_vertices(
    struct Task_SceneUpload* self,
    bool make,
    int* end)
{
    struct VertexMaker const* const maker = VertexMaker_GetByNumber(self->upload.vertex_maker);
    struct SceneUpload const* const what = &self->upload;
    uint32_t count = 0;
    int i = self->sent_instance_count;

    if( make && !self->vertices )
    {
        self->vertices = ToriMem_Alloc(ToriMem_Scene(), self->vertices_size);
        assert(self->vertices);
    }

    for( ; i < what->instance_count; i++ )
    {
        struct ModelInstance* const thing = &what->instances[i];
        size_t const bytes = thing->id && !thing->vertices ? maker->measure_bytes(thing->model) : 0;
        uint32_t const vertices = (uint32_t)(bytes / maker->face_bytes * 3);
        struct ToriDraw_Position place = thing->place;

        if( count > 0 && count + vertices > MAX_VERTICES_PER_STEP )
            break;
        count += vertices;
        if( !make || bytes == 0 )
            continue;
        place.x -= what->corner.x;
        place.z -= what->corner.z;
        thing->vertices = self->vertices + self->vertices_at;
        maker->make_vertices(thing->model, &place, self->vertices + self->vertices_at);
        self->vertices_at += bytes;
    }
    *end = i;
    return count;
}

/* ---- parts ---- */

static int
measure_font_kb(struct ToriDraw_Font const* font)
{
    int pixels = 0;

    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        pixels += font->glyph_width[i] * font->glyph_height[i];
    return pixels * 4 / 1024;
}

static int
count_chunks(struct Task_SceneUpload const* self)
{
    if( is_group(self) )
        return self->upload.chunk_count;
    return self->upload.kind == SCENE_SPRITE ? self->upload.data.sprite.count : 1;
}

/* What the next request is taken to cost. */
static struct ToriRS_Unit
estimate_request_cost(struct Task_SceneUpload const* self)
{
    union SceneData const* const data = &self->upload.data;
    int const part = self->next.chunk;
    int kb;

    if( self->next.step == UPLOAD_PREPARE_CHUNKS )
        return (struct ToriRS_Unit){ LEDGER_LAND, (uint32_t)self->upload.instance_count + 1 };
    if( self->next.step == UPLOAD_MAKE_BUFFER )
        return (struct ToriRS_Unit){ LEDGER_BUFFER, 1 };
    kb = is_group(self)                       ? self->upload.chunks[part].kb + CALL_KB
         : self->upload.kind == SCENE_TEXTURE ? TEXTURE_KB + DRAW_KB
         : self->upload.kind == SCENE_FONT
             ? measure_font_kb(data->font) + CALL_KB
             : data->sprite.frames[part]->width * data->sprite.frames[part]->height * 4 / 1024 +
                   DRAW_KB;
    return (struct ToriRS_Unit){ LEDGER_UPLOAD, (uint32_t)kb };
}

/* Finds it. False: there is none, or not before those are answered that are asked for. For they are
 * not mixed: so the scheduler learns what each sort costs. */
static bool
find_next_request(struct Task_SceneUpload* self)
{
    struct SceneUpload* const what = &self->upload;
    bool const sends =
        self->request_count == 0 || self->requests[0].request.step == UPLOAD_SEND_CHUNK;
    int const count = count_chunks(self);

    if( is_group(self) && !self->chunks_requested )
    {
        self->next = (struct SceneUploadRequest){ .upload = what, .step = UPLOAD_PREPARE_CHUNKS };
        return true;
    }
    if( self->sent_chunks == self->round_end )
        self->round_end = count - self->sent_chunks > MAX_PARALLEL_REQUESTS
                              ? self->sent_chunks + MAX_PARALLEL_REQUESTS
                              : count;
    while( self->with_buffer < self->round_end &&
           (!is_group(self) || what->chunks[self->with_buffer].has_buffer) )
        self->with_buffer++;
    if( self->with_buffer < self->round_end )
    {
        self->next = (struct SceneUploadRequest){ .upload = what,
                                                  .step = UPLOAD_MAKE_BUFFER,
                                                  .chunk = self->with_buffer };
        return self->request_count == 0 || !sends;
    }
    self->next = (struct SceneUploadRequest){ .upload = what,
                                              .step = UPLOAD_SEND_CHUNK,
                                              .chunk = self->sent_chunks };
    return sends && self->sent_chunks < self->round_end;
}

static void
queue_next_request(
    struct Task_SceneUpload* self,
    struct ToriRS_IODoor* door)
{
    struct UploadRequestSlot* const ask = &self->requests[self->request_count++];

    ask->request = self->next;
    IoQueue_PutUpload(door, &ask->io_request, &ask->request, estimate_request_cost(self));
    if( self->next.step == UPLOAD_PREPARE_CHUNKS )
    {
        self->chunks_requested = true;
        self->upload.was_cached = false;
        self->upload.content_hash =
            SceneSlot_GetById(self->s, self->upload.id)->u.group.content_hash;
    }
    else if( self->next.step == UPLOAD_MAKE_BUFFER )
        self->with_buffer++;
    else
        self->sent_chunks++;
    self->s->counts.uploads++;
    /* From here on the renderer may have something of it. */
    SceneSlot_GetById(self->s, self->upload.id)->is_sent = true;
}

/* All that were asked for are answered. */
static void
clear_requests(struct Task_SceneUpload* self)
{
    self->request_count = 0;
    self->answered_count = 0;
}

/* ---- */

/* Of one that is up when its turn comes, for nothing of it is asked for. */
static bool
needs_upload(struct Task_SceneUpload const* self)
{
    return self->s->needs.uploads &&
           (is_group(self)
                ? SceneSlot_GetById(self->s, self->upload.id)->u.group.kind == SCENE_GROUP_STATIC
                : SceneKind_IsUploaded(self->upload.kind));
}

static enum UploadAction
choose_action(struct Task_SceneUpload* self)
{
    struct Scene* const s = self->s;
    enum UploadAction const wait =
        self->request_count > 0 ? UPLOAD_ACTION_AWAIT_REQUESTS : UPLOAD_ACTION_END;
    int end;

    if( !self->upload.id || SceneSlot_GetById(s, self->upload.id)->is_ready )
        return wait;
    /* The renderer has begun again since: what it had is gone, or was never done. */
    if( self->request_count == 0 && (self->chunks_requested || self->sent_chunks > 0) &&
        self->upload.reset_number != s->reset_count )
        restart_chunks(self);
    /* Another renderer wants others, or none. */
    if( self->prepared &&
        (!s->needs.uploads || self->upload.vertex_maker != s->needs.vertex_maker) )
    {
        if( self->request_count > 0 )
            return wait;
        free_group_data(self);
    }
    if( self->request_count == 0 && !self->chunks_requested &&
        Scene_MustWaitForTextures(s, self->upload.id) )
        return UPLOAD_ACTION_AWAIT_TEXTURES;
    if( !needs_upload(self) )
        return self->request_count > 0 ? wait : UPLOAD_ACTION_SEND_COMMAND;
    if( is_group(self) && !self->prepared )
        prepare_vertices(self);
    if( self->request_count > 0 && self->requests[0].request.step == UPLOAD_PREPARE_CHUNKS )
        return wait;
    /* It is asked whether the renderer has it still before anything is made for it. */
    if( is_group(self) && self->chunks_requested && self->upload.was_cached )
        return UPLOAD_ACTION_SEND_COMMAND;
    if( is_group(self) && self->chunks_requested &&
        self->sent_instance_count < self->upload.instance_count )
    {
        self->vertices_next = make_instance_vertices(self, false, &end);
        if( self->vertices_next > 0 )
            return UPLOAD_ACTION_MAKE_VERTICES;
        self->sent_instance_count = end;
    }
    if( self->request_count < MAX_PARALLEL_REQUESTS && find_next_request(self) )
        return UPLOAD_ACTION_REQUEST;
    return self->request_count > 0 ? wait : UPLOAD_ACTION_SEND_COMMAND;
}

/* It is there. */
static void
finish_upload(struct Task_SceneUpload* self)
{
    struct Scene* const s = self->s;
    struct SceneSlot const* const slot = SceneSlot_GetById(s, self->upload.id);

    if( slot->use == SLOT_GROUP && !needs_upload(self) )
    {
        Scene_SendGroup(s, self->upload.id);
        return;
    }
    s->counts.cached_groups += self->upload.was_cached;
    Scene_MarkReady(s, self->upload.id);
}

/* After a turn's wait things may be otherwise: then it is not done. */
static bool
is_still_next(
    struct Task_SceneUpload* self,
    enum UploadAction act)
{
    return choose_action(self) == act;
}

static enum ToriRS_TaskStep
upload_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_SceneUpload* const self = (struct Task_SceneUpload*)task;

    PT_BEGIN(&self->pt);
    while( claim_next_slot(self) )
    {
        while( (self->action = choose_action(self)) != UPLOAD_ACTION_END )
            if( self->action == UPLOAD_ACTION_AWAIT_TEXTURES )
                TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &self->s->textures_ready);
            else if( self->action == UPLOAD_ACTION_SEND_COMMAND )
            {
                TASK_YIELD_BEFORE(self, LEDGER_SMALL, 1);
                if( is_still_next(self, UPLOAD_ACTION_SEND_COMMAND) )
                    finish_upload(self);
            }
            else if( self->action == UPLOAD_ACTION_MAKE_VERTICES )
            {
                TASK_YIELD_BEFORE(self, LEDGER_BAKE, self->vertices_next);
                if( is_still_next(self, UPLOAD_ACTION_MAKE_VERTICES) )
                {
                    (void)make_instance_vertices(self, true, &self->sent_instance_count);
                    self->s->counts.vertex_steps++;
                }
            }
            else if( self->action == UPLOAD_ACTION_REQUEST )
            {
                TASK_YIELD_BEFORE(
                    self, estimate_request_cost(self).kind, estimate_request_cost(self).amount);
                if( is_still_next(self, UPLOAD_ACTION_REQUEST) )
                    queue_next_request(self, pass->door);
            }
            else
            {
                for( self->answered_count = 0; self->answered_count < self->request_count;
                     self->answered_count++ )
                {
                    if( ToriRS_Trigger_Primed(
                            &self->requests[self->answered_count].io_request.landed) )
                        TASK_AWAIT_READ(self, &self->requests[self->answered_count].io_request);
                    ToriRS_IO_ClearItem(&self->requests[self->answered_count].io_request.item);
                }
                clear_requests(self);
            }
        release_slot(self);
    }
    PT_END(&self->pt);
}

static void
upload_free(struct ToriRS_Task* task)
{
    struct Task_SceneUpload* const self = (struct Task_SceneUpload*)task;

    for( int i = 0; i < MAX_PARALLEL_REQUESTS; i++ )
        ToriRS_IO_Drop(&self->requests[i].io_request, task->completed);
    release_slot(self);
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
