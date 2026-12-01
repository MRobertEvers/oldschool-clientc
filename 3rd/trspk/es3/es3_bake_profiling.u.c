/*
 * The rows and summaries of es3_bake_profiling.h. Included by
 * platform_web_renderer_webgl2_core.c only when TORIRS_BAKE_PROFILING is on.
 */
#include <emscripten.h>

/* Frames kept for one capture: 34 s at 120 fps. A capture that runs past it
 * keeps counting its totals and stops writing rows. */
#define ES3_BAKE_PROF_MAX_ROWS 4096u
/* Summaries kept, oldest overwritten. */
#define ES3_BAKE_PROF_MAX_CAPTURES 16u
/* Frames recorded after the drawn build is whole. */
#define ES3_BAKE_PROF_TAIL_FRAMES 30u
/* Fences in flight; more outstanding than this reads as this many. */
#define ES3_BAKE_PROF_FENCES 8u

struct ES3BakeProfRow
{
    uint32_t t_us; /* render start, from the capture's start */
    uint32_t interval_us;
    uint32_t render_us;
    uint32_t phase_us[ES3_BAKE_PROF_PHASE_COUNT];
    uint32_t phase_n[ES3_BAKE_PROF_PHASE_COUNT];
    uint32_t phase_bytes[ES3_BAKE_PROF_PHASE_COUNT];
    uint32_t budget_us;
    uint32_t unbaked_world;
    uint32_t unbaked_stage;
    uint32_t gpu_lag;
    uint32_t world_buf_mb; /* the drawn build's GPU buffer */
};

struct ES3BakeProfSummary
{
    char opened_by[16];
    uint32_t records;
    uint32_t unbaked_at_open;
    uint32_t frames;
    uint32_t swap_frame; /* the frame of the swap or END, UINT32_MAX none */
    uint32_t baked_frame; /* UINT32_MAX: never whole inside the capture */
    uint64_t swap_us;
    uint64_t baked_us;
    uint64_t phase_us[ES3_BAKE_PROF_PHASE_COUNT];
    uint64_t phase_n[ES3_BAKE_PROF_PHASE_COUNT];
    uint64_t phase_bytes[ES3_BAKE_PROF_PHASE_COUNT];
    uint32_t phase_max_us[ES3_BAKE_PROF_PHASE_COUNT];
    uint32_t interval_max_us;
    uint32_t render_max_us;
    uint32_t gpu_lag_max;
    /* frames whose interval was over 16.7 ms between swap/END and baked */
    uint32_t slow_frames;
    /* Frames that wrote the DRAWN build's buffer, and the sum of that
     * buffer's size over them: ANGLE's D3D11 backend copies the whole buffer
     * from its staging copy at the next draw after any glBufferSubData
     * (Buffer11::getBufferStorage -> updateBufferStorage(0, mSize)), so this
     * is what such a driver copies, whatever the upload's own size. */
    uint32_t up_world_frames;
    uint64_t up_world_buffer_mb;
};

static struct
{
    bool open;
    uint32_t tail; /* frames left after "baked", 0 while not baked */
    uint64_t start_us;
    uint64_t last_render_start_us;
    uint64_t render_end_us;
    struct ES3BakeProfRow current;
    struct ES3BakeProfRow rows[ES3_BAKE_PROF_MAX_ROWS];
    uint32_t row_count;
    struct ES3BakeProfSummary captures[ES3_BAKE_PROF_MAX_CAPTURES];
    uint32_t capture_count; /* ever opened */
    GLsync fences[ES3_BAKE_PROF_FENCES];
    uint32_t fence_head;
} g_es3_bake_prof;

static struct ES3BakeProfSummary*
es3_bake_prof_summary(void)
{
    assert(g_es3_bake_prof.capture_count > 0u);
    return &g_es3_bake_prof.captures[(g_es3_bake_prof.capture_count - 1u) % ES3_BAKE_PROF_MAX_CAPTURES];
}

uint64_t
es3_bake_prof_clock(void)
{
    return PlatformWindow_TicksUs();
}

void
es3_bake_prof_add(
    enum ES3BakeProfPhase phase,
    uint64_t t0,
    uint32_t count,
    uint64_t bytes)
{
    uint64_t const now = PlatformWindow_TicksUs();
    struct ES3BakeProfRow* row = &g_es3_bake_prof.current;
    assert(phase < ES3_BAKE_PROF_PHASE_COUNT);
    row->phase_us[phase] += (uint32_t)(now > t0 ? now - t0 : 0u);
    row->phase_n[phase] += count;
    row->phase_bytes[phase] += (uint32_t)bytes;
}

void
ES3_BakeProfCount(
    enum ES3BakeProfPhase phase,
    uint32_t n)
{
    assert(phase < ES3_BAKE_PROF_PHASE_COUNT);
    g_es3_bake_prof.current.phase_n[phase] += n;
}

void
ES3_BakeProfBudget(uint64_t budget_us)
{
    g_es3_bake_prof.current.budget_us = (uint32_t)budget_us;
}

void
ES3_BakeProfRendered(uint64_t render_start_us)
{
    uint64_t const now = PlatformWindow_TicksUs();
    struct ES3BakeProfRow* row = &g_es3_bake_prof.current;
    row->render_us = (uint32_t)(now > render_start_us ? now - render_start_us : 0u);
    row->interval_us = g_es3_bake_prof.last_render_start_us && render_start_us > g_es3_bake_prof.last_render_start_us
                           ? (uint32_t)(render_start_us - g_es3_bake_prof.last_render_start_us)
                           : 0u;
    row->t_us = g_es3_bake_prof.open && render_start_us > g_es3_bake_prof.start_us
                    ? (uint32_t)(render_start_us - g_es3_bake_prof.start_us)
                    : 0u;
    g_es3_bake_prof.last_render_start_us = render_start_us;
}

/* The fences issued at the end of earlier frames that the GPU has not passed
 * yet; this frame's goes in. Only while a capture is open. */
static uint32_t
es3_bake_prof_gpu_lag(void)
{
    uint32_t pending = 0u;
    for( uint32_t i = 0u; i < ES3_BAKE_PROF_FENCES; i++ )
    {
        GLsync fence = g_es3_bake_prof.fences[i];
        GLint status = GL_UNSIGNALED;
        if( !fence )
            continue;
        glGetSynciv(fence, GL_SYNC_STATUS, (GLsizei)sizeof(status), NULL, &status);
        if( status == GL_SIGNALED )
        {
            glDeleteSync(fence);
            g_es3_bake_prof.fences[i] = NULL;
        }
        else
            pending++;
    }
    {
        uint32_t const slot = g_es3_bake_prof.fence_head % ES3_BAKE_PROF_FENCES;
        if( g_es3_bake_prof.fences[slot] )
            glDeleteSync(g_es3_bake_prof.fences[slot]);
        g_es3_bake_prof.fences[slot] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        g_es3_bake_prof.fence_head++;
    }
    return pending;
}

static void
es3_bake_prof_close(void)
{
    struct ES3BakeProfSummary* s = es3_bake_prof_summary();
    double const to_baked_ms =
        s->baked_frame != UINT32_MAX && s->baked_us >= s->swap_us ? (double)(s->baked_us - s->swap_us) / 1000.0 : -1.0;
    g_es3_bake_prof.open = false;
    for( uint32_t i = 0u; i < ES3_BAKE_PROF_FENCES; i++ )
        if( g_es3_bake_prof.fences[i] )
        {
            glDeleteSync(g_es3_bake_prof.fences[i]);
            g_es3_bake_prof.fences[i] = NULL;
        }
    ToriPlatformWeb_Telemetry(
        "bake_profile",
        "{\"by\":\"%s\",\"records\":%u,\"unbaked\":%u,\"frames\":%u,\"to_baked_ms\":%.1f,\"slow\":%u,"
        "\"on_draw\":[%.1f,%llu,%.1f],\"prefill\":[%.1f,%llu,%.1f],\"up_world\":[%.1f,%llu,%.1f,%.1f],"
        "\"up_stage\":[%.1f,%llu,%.1f],\"up_groups\":[%.1f,%.1f],\"draw\":[%.1f,%.1f],"
        "\"interval_max\":%.1f,\"render_max\":%.1f,\"gpu_lag_max\":%u,\"up_world_frames\":%u,\"d3d11_copy_mb\":%llu}",
        s->opened_by,
        s->records,
        s->unbaked_at_open,
        s->frames,
        to_baked_ms,
        s->slow_frames,
        (double)s->phase_us[ES3_BAKE_PROF_ON_DRAW] / 1000.0,
        (unsigned long long)s->phase_n[ES3_BAKE_PROF_ON_DRAW],
        (double)s->phase_max_us[ES3_BAKE_PROF_ON_DRAW] / 1000.0,
        (double)s->phase_us[ES3_BAKE_PROF_PREFILL] / 1000.0,
        (unsigned long long)s->phase_n[ES3_BAKE_PROF_PREFILL],
        (double)s->phase_max_us[ES3_BAKE_PROF_PREFILL] / 1000.0,
        (double)s->phase_us[ES3_BAKE_PROF_UP_WORLD] / 1000.0,
        (unsigned long long)s->phase_n[ES3_BAKE_PROF_UP_WORLD],
        (double)s->phase_max_us[ES3_BAKE_PROF_UP_WORLD] / 1000.0,
        (double)s->phase_bytes[ES3_BAKE_PROF_UP_WORLD] / 1048576.0,
        (double)s->phase_us[ES3_BAKE_PROF_UP_STAGE] / 1000.0,
        (unsigned long long)s->phase_n[ES3_BAKE_PROF_UP_STAGE],
        (double)s->phase_bytes[ES3_BAKE_PROF_UP_STAGE] / 1048576.0,
        (double)s->phase_us[ES3_BAKE_PROF_UP_GROUPS] / 1000.0,
        (double)s->phase_max_us[ES3_BAKE_PROF_UP_GROUPS] / 1000.0,
        (double)s->phase_us[ES3_BAKE_PROF_DRAW] / 1000.0,
        (double)s->phase_max_us[ES3_BAKE_PROF_DRAW] / 1000.0,
        (double)s->interval_max_us / 1000.0,
        (double)s->render_max_us / 1000.0,
        s->gpu_lag_max,
        s->up_world_frames,
        (unsigned long long)s->up_world_buffer_mb);
}

void
ES3_BakeProfFrameEnd(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3BakeProfRow* row = &g_es3_bake_prof.current;
    assert(renderer);
    if( g_es3_bake_prof.open )
    {
        struct ES3BakeProfSummary* s = es3_bake_prof_summary();
        row->unbaked_world = renderer->build.world.unbaked;
        row->unbaked_stage = trspk_world_build_stage_open(&renderer->build) ? renderer->build.stage.unbaked : 0u;
        row->gpu_lag = renderer->gl_context ? es3_bake_prof_gpu_lag() : 0u;
        row->world_buf_mb = (uint32_t)(((uint64_t)renderer->world_gpu.vertex_capacity * renderer->vertex_size) >> 20);
        if( row->phase_n[ES3_BAKE_PROF_UP_WORLD] > 0u )
        {
            s->up_world_frames++;
            s->up_world_buffer_mb += row->world_buf_mb;
        }
        for( uint32_t p = 0u; p < ES3_BAKE_PROF_PHASE_COUNT; p++ )
        {
            s->phase_us[p] += row->phase_us[p];
            s->phase_n[p] += row->phase_n[p];
            s->phase_bytes[p] += row->phase_bytes[p];
            if( row->phase_us[p] > s->phase_max_us[p] )
                s->phase_max_us[p] = row->phase_us[p];
        }
        if( s->frames > 0u && row->interval_us > s->interval_max_us )
            s->interval_max_us = row->interval_us;
        if( row->render_us > s->render_max_us )
            s->render_max_us = row->render_us;
        if( row->gpu_lag > s->gpu_lag_max )
            s->gpu_lag_max = row->gpu_lag;
        if( s->swap_frame != UINT32_MAX && s->baked_frame == UINT32_MAX && row->interval_us > 16667u )
            s->slow_frames++;
        if( g_es3_bake_prof.row_count < ES3_BAKE_PROF_MAX_ROWS )
            g_es3_bake_prof.rows[g_es3_bake_prof.row_count++] = *row;
        s->frames++;
        if( g_es3_bake_prof.tail > 0u && --g_es3_bake_prof.tail == 0u )
            es3_bake_prof_close();
    }
    memset(row, 0, sizeof(*row));
}

void
ES3_BakeProfWorldEvent(
    char const* kind,
    uint32_t records,
    uint32_t unbaked)
{
    struct ES3BakeProfSummary* s;
    uint64_t now;
    bool opens;
    assert(kind);
    now = PlatformWindow_TicksUs();
    opens = strcmp(kind, "stage_begin") == 0 || strcmp(kind, "swap") == 0 || strcmp(kind, "end") == 0;
    if( !g_es3_bake_prof.open && opens )
    {
        g_es3_bake_prof.open = true;
        g_es3_bake_prof.tail = 0u;
        g_es3_bake_prof.start_us = now;
        g_es3_bake_prof.row_count = 0u;
        g_es3_bake_prof.capture_count++;
        s = es3_bake_prof_summary();
        memset(s, 0, sizeof(*s));
        snprintf(s->opened_by, sizeof(s->opened_by), "%s", kind);
        s->swap_frame = UINT32_MAX;
        s->baked_frame = UINT32_MAX;
    }
    if( !g_es3_bake_prof.open )
        return;
    s = es3_bake_prof_summary();
    if( (strcmp(kind, "swap") == 0 || strcmp(kind, "end") == 0) && s->swap_frame == UINT32_MAX )
    {
        s->swap_frame = s->frames;
        s->swap_us = now;
        s->records = records;
        s->unbaked_at_open = unbaked;
        /* Whole at the swap: nothing will say "baked" for it. */
        if( unbaked == 0u )
        {
            s->baked_frame = s->frames;
            s->baked_us = now;
            g_es3_bake_prof.tail = ES3_BAKE_PROF_TAIL_FRAMES;
        }
    }
    if( strcmp(kind, "baked") == 0 && s->swap_frame != UINT32_MAX && s->baked_frame == UINT32_MAX )
    {
        s->baked_frame = s->frames;
        s->baked_us = now;
        g_es3_bake_prof.tail = ES3_BAKE_PROF_TAIL_FRAMES;
    }
}

/* The page's read: every summary and, when `with_rows`, the latest capture's
 * rows (one array per frame, columns named in "cols"). malloc'd; the caller
 * frees it. Poll without rows: with them it is ~1 MB of text. */
EMSCRIPTEN_KEEPALIVE char*
torirs_bake_profile_json(int with_rows)
{
    static char const* const phase_names[ES3_BAKE_PROF_PHASE_COUNT] = {
        "on_draw", "prefill", "up_world", "up_stage", "up_groups", "draw", "held"
    };
    size_t const cap = 4096u + (size_t)ES3_BAKE_PROF_MAX_CAPTURES * 1024u + (size_t)(with_rows ? g_es3_bake_prof.row_count : 0u) * 300u;
    char* out = malloc(cap);
    size_t at = 0u;
    uint32_t const first =
        g_es3_bake_prof.capture_count > ES3_BAKE_PROF_MAX_CAPTURES ? g_es3_bake_prof.capture_count - ES3_BAKE_PROF_MAX_CAPTURES : 0u;
    assert(out);
#define ES3BP_PUT(...) at += (size_t)snprintf(out + at, at < cap ? cap - at : 0u, __VA_ARGS__)
    ES3BP_PUT("{\"open\":%d,\"captures\":[", g_es3_bake_prof.open ? 1 : 0);
    for( uint32_t c = first; c < g_es3_bake_prof.capture_count; c++ )
    {
        struct ES3BakeProfSummary const* s = &g_es3_bake_prof.captures[c % ES3_BAKE_PROF_MAX_CAPTURES];
        ES3BP_PUT(
            "%s{\"n\":%u,\"by\":\"%s\",\"records\":%u,\"unbaked\":%u,\"frames\":%u,\"swap_frame\":%d,"
            "\"baked_frame\":%d,\"to_baked_ms\":%.2f,\"slow\":%u,\"interval_max_ms\":%.2f,\"render_max_ms\":%.2f,"
            "\"gpu_lag_max\":%u,\"up_world_frames\":%u,\"d3d11_copy_mb\":%llu",
            c == first ? "" : ",",
            c + 1u,
            s->opened_by,
            s->records,
            s->unbaked_at_open,
            s->frames,
            s->swap_frame == UINT32_MAX ? -1 : (int)s->swap_frame,
            s->baked_frame == UINT32_MAX ? -1 : (int)s->baked_frame,
            s->baked_frame != UINT32_MAX && s->baked_us >= s->swap_us ? (double)(s->baked_us - s->swap_us) / 1000.0 : -1.0,
            s->slow_frames,
            (double)s->interval_max_us / 1000.0,
            (double)s->render_max_us / 1000.0,
            s->gpu_lag_max,
            s->up_world_frames,
            (unsigned long long)s->up_world_buffer_mb);
        for( uint32_t p = 0u; p < ES3_BAKE_PROF_PHASE_COUNT; p++ )
            ES3BP_PUT(
                ",\"%s\":{\"ms\":%.2f,\"n\":%llu,\"mb\":%.2f,\"max_ms\":%.2f}",
                phase_names[p],
                (double)s->phase_us[p] / 1000.0,
                (unsigned long long)s->phase_n[p],
                (double)s->phase_bytes[p] / 1048576.0,
                (double)s->phase_max_us[p] / 1000.0);
        ES3BP_PUT("}");
    }
    ES3BP_PUT(
        "],\"cols\":[\"t_us\",\"interval_us\",\"render_us\",\"budget_us\",\"unbaked_world\",\"unbaked_stage\","
        "\"gpu_lag\",\"world_buf_mb\"");
    for( uint32_t p = 0u; p < ES3_BAKE_PROF_PHASE_COUNT; p++ )
        ES3BP_PUT(",\"%s_us\",\"%s_n\",\"%s_bytes\"", phase_names[p], phase_names[p], phase_names[p]);
    ES3BP_PUT("],\"rows\":[");
    for( uint32_t r = 0u; with_rows && r < g_es3_bake_prof.row_count; r++ )
    {
        struct ES3BakeProfRow const* row = &g_es3_bake_prof.rows[r];
        ES3BP_PUT(
            "%s[%u,%u,%u,%u,%u,%u,%u,%u",
            r ? "," : "",
            row->t_us,
            row->interval_us,
            row->render_us,
            row->budget_us,
            row->unbaked_world,
            row->unbaked_stage,
            row->gpu_lag,
            row->world_buf_mb);
        for( uint32_t p = 0u; p < ES3_BAKE_PROF_PHASE_COUNT; p++ )
            ES3BP_PUT(",%u,%u,%u", row->phase_us[p], row->phase_n[p], row->phase_bytes[p]);
        ES3BP_PUT("]");
    }
    ES3BP_PUT("]}");
#undef ES3BP_PUT
    assert(at < cap);
    return out;
}
