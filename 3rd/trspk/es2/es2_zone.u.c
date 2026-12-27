/*
 * THE ZONES' BACK END for the ES2 lanes (WebGL1, Android GLES2): the bake
 * scheduler's hooks (core/trspk_bake.h, core/trspk_zone.h "HOW A LANE
 * CONVERTS") and the draw's placement, the same on both twins. Included by
 * each core (platform_web_renderer_webgl1_core.c,
 * platform_androidarmv7_renderer_opengles2_core.c) where its zone section
 * was, after it defines:
 *
 *   ES2_ZONE_LANE            its name in the telemetry ("webgl1", "gles2")
 *   es2_zone_lane_event      (kind, json): a black-box event, or nothing
 *   es2_zone_lane_refused    (json): a refused buffer, said whatever the
 *                            telemetry says (WebGL1: the page's signal to
 *                            take this renderer down), or nothing
 *   es2_bake_report          the bake profile's sink
 *   ES2_ZONE_DEVICE          the profile's optional device hook (NULL none)
 *   ES2_ZONE_PIECE_BYTES     TRSPK_BakeCaps::piece_bytes
 *
 * What differs between the lanes is only that; the GL calls, the binding
 * table, the 16-byte vertex and its 64K pages are the ES2 core's
 * (es2_core.h).
 */

static uint64_t
es2_bake_now_us(void* ctx)
{
    (void)ctx;
    return PlatformWindow_TicksUs();
}

/* The stage was just reported prepared (the module told the scene, which
 * the job's swap waits for): the pending window's zones are up
 * (core/trspk_zone.h). Said once a window by the module. */
static void
es2_bake_stage_prepared(
    void* ctx,
    int stage_id)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    struct TRSPK_ZoneStageSummary summary;
    char json[256];
    trspk_zone_stage_summary(&renderer->bake, &summary);
    trspk_zone_stage_json(json, sizeof(json), ES2_ZONE_LANE, &summary);
    es2_zone_lane_event("gpu_stage_prepared", json);
    if( renderer->rebuild_log )
        es2_telem_line("es2_zone: stage id=%d prepared zones=%u vertices=%llu pool_mb=%llu",
            stage_id,
            summary.zones,
            (unsigned long long)summary.vertices,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

/* A zone's buffer (core/trspk_zone.h, THE BUFFERS), of this lane's vertex,
 * STATIC (written once, before it is first drawn; DYNAMIC made ANGLE's D3D11
 * backend stream every draw out of a system-memory copy), contents undefined.
 * Nothing without a context. No retained-group pages here: the static arena
 * keeps its own buffer. Made only when no free one fits: what one costs is
 * in the rebuild log. */
static uint32_t
es2_bake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool zone)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    uint64_t const bytes = (uint64_t)vertices * sizeof(struct TRSPK_VertexGLES2V16);
    GLuint buffer = 0u;
    uint64_t const t0 = renderer->rebuild_log ? es2_bake_now_us(ctx) : 0u;
    assert(zone);
    (void)zone; /* read by the assert alone */
    if( !renderer->gl_context )
        return 0u;
    glGenBuffers(1, &buffer);
    es2_bind_array_buffer(renderer, buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, NULL, GL_STATIC_DRAW);
    /* TORIRS_REBUILD_TIMING: what one creation cost this frame. */
    if( renderer->rebuild_log )
        es2_telem_line("es2_pool: made kb=%llu us=%llu frame=%u pool_mb=%llu",
            (unsigned long long)(bytes >> 10),
            (unsigned long long)(es2_bake_now_us(ctx) - t0),
            renderer->bake.frame_serial,
            (unsigned long long)((trspk_bake_pool_bytes(&renderer->bake) + bytes) >> 20));
    if( !buffer || !es2_check_error("zone buffer") )
    {
        char json[160];
        snprintf(json,
            sizeof(json),
            "{\"renderer\":\"%s\",\"ok\":0,\"bytes\":%llu,\"vertices\":%u}",
            ES2_ZONE_LANE,
            (unsigned long long)bytes,
            vertices);
        es2_zone_lane_refused(json);
        es2_bind_array_buffer(renderer, 0u);
        if( buffer )
            glDeleteBuffers(1, &buffer);
        return 0u;
    }
    return buffer;
}

static void
es2_bake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    GLuint name = (GLuint)buffer;
    if( !renderer->gl_context )
        return;
    /* The attribute cache names a buffer by its GL name, which the GL may
     * hand out again: forget it if it is this one. */
    if( renderer->bound_array_buffer == name )
        es2_bind_array_buffer(renderer, 0u);
    if( renderer->stream_buffer == name )
        renderer->stream_buffer = 0u;
    glDeleteBuffers(1, &name);
}

/* One record of a zone into the scratch, by the composing renderer's bake
 * (es2_zone_set_bake), at its zone-local position. A zone's records may be
 * baked over several frames (THE CHUNKED BAKE): the scratch keeps each
 * record inside one ES2_VBO_PAGE page however many frames it takes. */
static void
es2_bake_zone_record(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    /* Both world renderers name their bake at their Init. */
    assert(renderer->zone_record_bake);
    renderer->zone_record_bake(renderer, zone, record, vbo, triangles, vertex_base);
}

/* A piece of a zone's scratch into its buffer: vertex i at byte i * 16, a
 * glBufferSubData a scratch page (es2_buffer_sub_vbo). No error check: the
 * buffer was made and checked, and in a browser a check waits for the GPU
 * process to have done everything before it. The scratch kept every record inside one ES2_VBO_PAGE page, so
 * the buffer's pages are what a draw addresses with U16 indices. Nothing
 * without a context: the module asks again on a later frame. */
static bool
es2_bake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    if( !renderer->gl_context )
        return false;
    assert(vbo->stride == sizeof(struct TRSPK_VertexGLES2V16));
    es2_bind_array_buffer(renderer, (GLuint)buffer);
    es2_buffer_sub_vbo(GL_ARRAY_BUFFER, vbo, 0u, first, end);
    return true;
}

static void
es2_bake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    if( renderer->zone_dropped )
        renderer->zone_dropped(renderer, zone);
}

/* One line a window presented ("present": its zones, those up, those sent
 * for it, the uploads and bytes of those, the buffers they took, frames from
 * the first ZONE_BEGIN) and one when it is whole ("whole": the same after
 * the present). */
static void
es2_bake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    uint64_t const pool_bytes = trspk_bake_pool_bytes(&renderer->bake);
    char line[512];
    trspk_zone_window_json(line, sizeof(line), ES2_ZONE_LANE, what, stats, pool_bytes);
    es2_zone_lane_event("gpu_zone_window", line);
    if( renderer->rebuild_log )
    {
        trspk_zone_window_text(line, sizeof(line), stats, pool_bytes);
        es2_telem_line("es2_zone: %s %s", what, line);
    }
}

void
es2_zone_set_bake(
    struct TRSPK_Renderer_ES2* renderer,
    ES2ZoneRecordBake bake,
    ES2ZoneDropped dropped)
{
    assert(renderer);
    assert(bake);
    renderer->zone_record_bake = bake;
    renderer->zone_dropped = dropped;
}

bool
es2_zone_place(
    struct TRSPK_Renderer_ES2* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_page_base,
    uint32_t* out_local_base,
    uint32_t* out_vertex_count,
    int* out_record)
{
    struct TRSPK_ZonePlacement placement;
    assert(renderer);
    assert(out_binding);
    assert(out_page_base);
    assert(out_local_base);
    assert(out_vertex_count);
    assert(out_record);
    if( !trspk_zone_place(renderer->bake.zones, element_id, anim_index, pose_id, &placement) )
        return false;
    *out_binding = ES2_ZONE_BINDING + placement.zone;
    *out_page_base = placement.vertex_base & ~(ES2_VBO_PAGE - 1u);
    *out_local_base = placement.vertex_base - *out_page_base;
    *out_vertex_count = placement.vertex_count;
    *out_record = placement.record;
    /* Inside one page: what a U16 index from the page's start reaches. */
    assert(*out_local_base + placement.vertex_count <= ES2_VBO_PAGE);
    return true;
}

bool
es2_zone_record_bake_v16(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_ZoneRecord const* baking;
    assert(renderer);
    (void)zone;
    baking = trspk_zone_record(renderer->bake.zones, record);
    return es2_bake_pose_vertices(
        renderer, vbo, triangles, vertex_base, baking->model, &baking->position, NULL, 0, false);
}

/* The constant ES2_ATTRIB_ZONE_ORIGIN for a draw from `binding`: its zone's
 * origin less the presented window's base, zero for any other binding. Only
 * sent when it changes. */
static void
es2_zone_origin_apply(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding)
{
    int x;
    int z;
    uint32_t const zone = es2_binding_is_zone(binding) ? binding - ES2_ZONE_BINDING : TRSPK_ZONE_CAP;
    if( trspk_zone_origin_next(&renderer->zone_origin, renderer->bake.zones, zone, &x, &z) )
        glVertexAttrib4f(ES2_ATTRIB_ZONE_ORIGIN, (float)x, 0.0f, (float)z, 1.0f);
}

static void
es2_bake_init(struct TRSPK_Renderer_ES2* renderer)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(&backend, 0, sizeof(backend));
    backend.ctx = renderer;
    backend.now_us = es2_bake_now_us;
    backend.scene = &renderer->scene;
    backend.stage_prepared = es2_bake_stage_prepared;
    backend.device = ES2_ZONE_DEVICE;
    backend.report = es2_bake_report;
    backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
    backend.buffer_create = es2_bake_buffer_create;
    backend.buffer_delete = es2_bake_buffer_delete;
    backend.zone_bake = es2_bake_zone_record;
    backend.zone_upload = es2_bake_zone_upload;
    backend.zone_dropped = es2_bake_zone_dropped;
    backend.zone_window = es2_bake_zone_window;
    memset(&caps, 0, sizeof(caps));
    /* Low memory too: the prebake keeps within gpu_world_cap_bytes (the low
     * cap there), zone by zone (trspk_bake.h THE STAGE). */
    caps.stage_prebake = true;
    caps.piece_bytes = ES2_ZONE_PIECE_BYTES;
    caps.vertex_bytes = (uint32_t)sizeof(struct TRSPK_VertexGLES2V16);
    /* NO CPU COPY, on both paths: nothing reads a baked vertex back (the
     * scroll is the tile's, es2_shaders.h; the painter indexes a zone's
     * buffer as the depth path does), and a GPU loss bakes every zone again
     * from its records. The job's stage decision is then GPU bytes against
     * this cap, not the heap. */
    caps.gpu_world_cap_bytes = trspk_bake_gpu_cap_bytes(caps.vertex_bytes, renderer->low_memory);
    caps.low_memory = renderer->low_memory;
    /* u8x4 not normalised is read as float: converted in the shader on
     * ANGLE's D3D11 (VERTEX_CONVERT_GPU), never on the CPU. */
    caps.layout = "16B s16x4 un8x4 s16x2 STATIC";
    /* The static world is zones (core/trspk_zone.h): a buffer each, baked
     * zone-local in the 16-byte vertex, addressed a 64K page at a time, the
     * window presented the only swap. */
    caps.zone_format = TRSPK_VERTEX_FORMAT_GLES2_V16;
    trspk_bake_init(&renderer->bake, &backend, caps);
}
