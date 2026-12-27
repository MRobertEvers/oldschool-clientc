/*
 * THE ZONES' BACK END for the ES3 lanes (WebGL2, Android GLES3): the bake
 * scheduler's hooks (core/trspk_bake.h, core/trspk_zone.h "HOW A LANE
 * CONVERTS") and the draw's placement, the same on both twins. Included by
 * each core (platform_web_renderer_webgl2_core.c,
 * platform_androidarmv7_renderer_opengles3_core.c) where its zone section
 * was, after it defines:
 *
 *   ES3_ZONE_LANE            its name in the telemetry ("webgl2", "gles3")
 *   es3_zone_lane_event      (kind, json): a black-box event, or nothing
 *   es3_zone_lane_refused    (json): a refused buffer, said whatever the
 *                            telemetry says (WebGL2: the page's signal to
 *                            take this renderer down), or nothing
 *   es3_bake_report          the bake profile's sink
 *   ES3_ZONE_GPU_LAG, ES3_ZONE_DEVICE
 *                            the profile's optional hooks (NULL for none)
 *   ES3_ZONE_PIECE_BYTES     TRSPK_BakeCaps::piece_bytes
 *
 * What differs between the lanes is only that; the GL calls, the binding
 * table and the vertex are the ES3 core's (es3_core.h).
 */

static uint64_t
es3_bake_now_us(void* ctx)
{
    (void)ctx;
    return PlatformWindow_TicksUs();
}

/* The pending window's zones are up (core/trspk_zone.h). Said once a window
 * by the module. */
static void
es3_bake_stage_prepared(
    void* ctx,
    int stage_id)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    struct TRSPK_ZoneStageSummary summary;
    char json[256];
    trspk_zone_stage_summary(&renderer->bake, &summary);
    trspk_zone_stage_json(json, sizeof(json), ES3_ZONE_LANE, &summary);
    es3_zone_lane_event("gpu_stage_prepared", json);
    if( renderer->rebuild_log )
        es3_telem_line("es3_zone: stage id=%d prepared zones=%u vertices=%llu pool_mb=%llu",
            stage_id,
            summary.zones,
            (unsigned long long)summary.vertices,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

/* THE GPU POOL's buffers (core/trspk_bake.h): `vertices` of this lane's
 * vertex -- a zone's or a static-group page -- STATIC (a zone is written
 * once and drawn for as long as it is presented; DYNAMIC made ANGLE's D3D11
 * backend stream every draw's vertex range out of a system-memory copy),
 * contents undefined -- WebGL zero-fills it. Nothing without a context. A
 * zone's buffer is made only when no free one fits (THE BUFFERS): what one
 * costs is in the rebuild log. */
static uint32_t
es3_bake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool zone)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    /* A zone holds the world vertex, a page the static group's. */
    uint64_t const bytes = (uint64_t)vertices * (zone ? renderer->vertex_size : renderer->group_vertex_size);
    GLuint buffer = 0u;
    uint64_t const t0 = renderer->rebuild_log ? es3_bake_now_us(ctx) : 0u;
    char const* const test_mb = torirs_env_gpu_pool_test_mb();
    if( !renderer->gl_context )
        return 0u;
    /* TORIRS_GPU_POOL_TEST_MB: refused as the GL would refuse it (the page's
     * degrade path, torirs_web_gpu_degrade, is tested with it). */
    if( !test_mb || trspk_bake_pool_bytes(&renderer->bake) + bytes <= ((uint64_t)atoi(test_mb) << 20) )
    {
        glGenBuffers(1, &buffer);
        es3_bind_array_buffer(renderer, buffer);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, NULL, GL_STATIC_DRAW);
    }
    /* TORIRS_REBUILD_TIMING: what one creation cost this frame. */
    if( renderer->rebuild_log && zone )
        es3_telem_line("es3_pool: made kb=%llu us=%llu frame=%u pool_mb=%llu",
            (unsigned long long)(bytes >> 10),
            (unsigned long long)(es3_bake_now_us(ctx) - t0),
            renderer->bake.frame_serial,
            (unsigned long long)((trspk_bake_pool_bytes(&renderer->bake) + bytes) >> 20));
    if( !buffer || !es3_check_error("pool buffer") )
    {
        char json[160];
        snprintf(json,
            sizeof(json),
            "{\"renderer\":\"%s\",\"ok\":0,\"bytes\":%llu,\"vertices\":%u}",
            ES3_ZONE_LANE,
            (unsigned long long)bytes,
            vertices);
        es3_zone_lane_refused(json);
        es3_bind_array_buffer(renderer, 0u);
        if( buffer )
            glDeleteBuffers(1, &buffer);
        return 0u;
    }
    /* A zone's buffer is said by the window's telemetry (gpu_zone_window),
     * not one line each. */
    return buffer;
}

static void
es3_bake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    GLuint name = (GLuint)buffer;
    if( !renderer->gl_context )
        return;
    /* A deleted buffer lives on while a vertex array still names it, and a
     * recycled name would match the array's cache (es3_bind_stream_vao): an
     * array naming it goes with it, and is made again on its next draw. */
    for( uint32_t binding = 0u; binding < ES3_BINDING_COUNT; binding++ )
    {
        if( !renderer->vao_world[binding] || renderer->vao_world_buffer[binding] != name )
            continue;
        if( renderer->vao_bound == renderer->vao_world[binding] )
            es3_bind_vao(renderer, 0u);
        glDeleteVertexArrays(1, &renderer->vao_world[binding]);
        renderer->vao_world[binding] = 0u;
        renderer->vao_world_buffer[binding] = 0u;
    }
    if( renderer->bound_array_buffer == name )
        es3_bind_array_buffer(renderer, 0u);
    glDeleteBuffers(1, &name);
    if( renderer->rebuild_log )
        es3_telem_line("es3_pool: deleted frame=%u pool_mb=%llu",
            renderer->bake.frame_serial,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

/* The world vertex's attributes as this lane specifies them
 * (es3_specify_world_layout_*), for the bake profile: every one a format
 * ANGLE's D3D11 backend binds without conversion. */
static char const*
es3_bake_layout(enum TRSPK_VertexFormat format)
{
    if( format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA )
        return "16B i16x4 un8x4 i16x2 + projector 32B i16x4 un8x4 i16x4 i16x4 i16x2 STATIC";
    if( format == TRSPK_VERTEX_FORMAT_ES3_OS235SAILING )
        return "32B f32x3 un8x4 f32x2 u8x4 i8x1 STATIC";
    return "16B i16x4 un8x4 i16x2 STATIC";
}

/* One record of a zone into the scratch, by the composing renderer's bake
 * (es3_zone_set_bake), at its zone-local position. A zone's records may be
 * baked over several frames (THE CHUNKED BAKE): the bake is per record. */
static void
es3_bake_zone_record(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    /* Every world renderer names its bake at its Init. */
    assert(renderer->zone_record_bake);
    renderer->zone_record_bake(renderer, zone, record, vbo, triangles, vertex_base);
}

/* A piece of a zone's scratch into its buffer: a run a scratch page
 * (es3_buffer_sub_vbo). Nothing without a context: the module asks again on a
 * later frame. No error check: the buffer was made and checked
 * (es3_bake_buffer_create), and in a browser a check waits for the GPU process
 * to have done everything before it. */
static bool
es3_bake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    if( !renderer->gl_context )
        return false;
    es3_bind_array_buffer(renderer, (GLuint)buffer);
    es3_buffer_sub_vbo(GL_ARRAY_BUFFER, vbo, first, end, 0u);
    return true;
}

static void
es3_bake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    if( renderer->zone_dropped )
        renderer->zone_dropped(renderer, zone);
}

/* One line a window presented ("present": its zones, those up, those sent
 * for it, the uploads and bytes of those, the buffers they took, frames from
 * the first ZONE_BEGIN) and one when it is whole ("whole": the same after
 * the present). */
static void
es3_bake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    uint64_t const pool_bytes = trspk_bake_pool_bytes(&renderer->bake);
    char line[512];
    trspk_zone_window_json(line, sizeof(line), ES3_ZONE_LANE, what, stats, pool_bytes);
    es3_zone_lane_event("gpu_zone_window", line);
    if( renderer->rebuild_log )
    {
        trspk_zone_window_text(line, sizeof(line), stats, pool_bytes);
        es3_telem_line("es3_zone: %s %s", what, line);
    }
}

void
es3_zone_set_bake(
    struct TRSPK_Renderer_ES3* renderer,
    ES3ZoneRecordBake bake,
    ES3ZoneDropped dropped)
{
    assert(renderer);
    assert(bake);
    renderer->zone_record_bake = bake;
    renderer->zone_dropped = dropped;
}

bool
es3_zone_place(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_vertex_base,
    uint32_t* out_vertex_count,
    int* out_record)
{
    struct TRSPK_ZonePlacement placement;
    assert(renderer);
    assert(out_binding);
    assert(out_vertex_base);
    assert(out_vertex_count);
    assert(out_record);
    if( !trspk_zone_place(renderer->bake.zones, element_id, anim_index, pose_id, &placement) )
        return false;
    *out_binding = ES3_ZONE_BINDING + placement.zone;
    *out_vertex_base = placement.vertex_base;
    *out_vertex_count = placement.vertex_count;
    *out_record = placement.record;
    return true;
}

void
es3_zone_record_bake_os1(
    struct TRSPK_Renderer_ES3* renderer,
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
    (void)es3_bake_pose_vertices_os1(
        renderer, vbo, triangles, vertex_base, baking->model, &baking->position, NULL, 0, false);
}

/* The constant ES3_ATTRIB_ZONE_ORIGIN for a draw from `binding`: its zone's
 * origin less the presented window's base, zero for any other binding. Only
 * sent when it changes. */
static void
es3_zone_origin_apply(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding)
{
    uint32_t zone = TRSPK_ZONE_CAP;
    int x;
    int z;
    if( es3_binding_is_zone(binding) )
        zone = binding - ES3_ZONE_BINDING;
    else if( es3_binding_is_zone_projector(binding) )
        zone = binding - ES3_ZONE_PROJECTOR_BINDING;
    if( trspk_zone_origin_next(&renderer->zone_origin, renderer->bake.zones, zone, &x, &z) )
        glVertexAttrib4f(ES3_ATTRIB_ZONE_ORIGIN, (float)x, 0.0f, (float)z, 0.0f);
}

/* What changes the scheduler's plan on this lane. The GPU world cap is the
 * world pass's to say (es3_init_gl). A phone's GL driver renames (copies) a
 * buffer the GPU is still reading when it is written: no zone or page buffer
 * a frame may be drawing from is written (the zones' free list and the
 * pool's hold, core/trspk_bake.h). */
static void
es3_bake_init(struct TRSPK_Renderer_ES3* renderer)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(&backend, 0, sizeof(backend));
    backend.ctx = renderer;
    backend.now_us = es3_bake_now_us;
    backend.scene = &renderer->scene;
    backend.stage_prepared = es3_bake_stage_prepared;
    backend.report = es3_bake_report;
    backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
    backend.gpu_lag = ES3_ZONE_GPU_LAG;
    backend.device = ES3_ZONE_DEVICE;
    backend.buffer_create = es3_bake_buffer_create;
    backend.buffer_delete = es3_bake_buffer_delete;
    backend.zone_bake = es3_bake_zone_record;
    backend.zone_upload = es3_bake_zone_upload;
    backend.zone_dropped = es3_bake_zone_dropped;
    backend.zone_window = es3_bake_zone_window;
    memset(&caps, 0, sizeof(caps));
    /* Low memory too: the prebake keeps within gpu_world_cap_bytes (the low
     * cap there), zone by zone (trspk_bake.h THE STAGE). */
    caps.stage_prebake = true;
    caps.piece_bytes = ES3_ZONE_PIECE_BYTES;
    caps.vertex_bytes = renderer->vertex_size;
    caps.page_vertex_bytes = renderer->group_vertex_size;
    caps.layout = es3_bake_layout(renderer->vertex_format);
    caps.zone_format = renderer->vertex_format;
    caps.low_memory = renderer->low_memory;
    trspk_bake_init(&renderer->bake, &backend, caps);
}
