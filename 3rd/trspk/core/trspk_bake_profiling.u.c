/*
 * The rows and summaries of trspk_bake_profiling.h. Included by trspk_bake.c
 * only when TORIRS_BAKE_PROFILING is on.
 */
#include <stdio.h>

/* Frames kept for one capture: 34 s at 120 fps. A capture that runs past it
 * keeps counting its totals and stops writing rows. */
#define TRSPK_BAKE_PROF_MAX_ROWS 4096u
/* Summaries kept, oldest overwritten. */
#define TRSPK_BAKE_PROF_MAX_CAPTURES 16u
/* Frames recorded after the presented window is whole. */
#define TRSPK_BAKE_PROF_TAIL_FRAMES 30u
/* Frames remembered while no capture is open, and how far back a capture
 * reaches into them: its "rebuild" figures run from 1 s before it opens --
 * before the REBUILD packet, which comes ~0.1 s ahead of the stage's first
 * zone (the job's gather) -- to the window whole. */
#define TRSPK_BAKE_PROF_PREROLL 256u
#define TRSPK_BAKE_PROF_PREROLL_US 1000000u

struct TRSPK_BakeProfRow
{
    uint32_t t_us; /* render start, from the capture's start */
    uint32_t interval_us;
    uint32_t render_us;
    uint32_t phase_us[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint32_t phase_n[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint32_t phase_bytes[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint32_t budget_us;
    uint32_t queued_zones; /* zones waiting for the bake */
    uint32_t queued_kvertices;
    uint32_t gpu_lag;
    uint32_t zone_buf_mb; /* the zones' buffers and the free list's */
};

struct TRSPK_BakeProfSummary
{
    char opened_by[16];
    uint32_t records; /* the presented window's zones */
    uint32_t unbaked_at_open; /* of them, not up at the present */
    uint32_t frames;
    uint32_t swap_frame; /* the frame of the present, UINT32_MAX none */
    uint32_t baked_frame; /* UINT32_MAX: never whole inside the capture */
    uint64_t swap_us;
    uint64_t baked_us;
    uint64_t phase_us[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint64_t phase_n[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint64_t phase_bytes[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint32_t phase_max_us[TRSPK_BAKE_PROF_PHASE_COUNT];
    uint32_t interval_max_us;
    uint32_t render_max_us;
    uint32_t gpu_lag_max;
    /* frames whose interval was over 16.7 ms between the present and whole */
    uint32_t slow_frames;
    /* the whole rebuild: from TRSPK_BAKE_PROF_PREROLL_US before the capture
     * opened to baked, the longest interval and those over 16.7 ms */
    uint32_t rebuild_max_us;
    uint32_t rebuild_slow;
    /* Frames that uploaded a zone. */
    uint32_t up_zone_frames;
    /* The frames right after one that uploaded a zone, and the others, from
     * the present to whole: where a back end that re-syncs a written buffer
     * at its next draw pays it. */
    uint32_t after_write_frames;
    uint64_t after_write_interval_us;
    uint64_t after_write_draw_us;
    uint32_t other_frames;
    uint64_t other_interval_us;
    uint64_t other_draw_us;
};

static struct
{
    /* The host's bake_profile bit, read once a frame (trspk_bake_prof_ask). */
    bool on;
    /* What the profile did since the host last asked: its self-meter. */
    uint32_t hooks;
    uint32_t clock_reads;
    bool open;
    uint32_t tail; /* frames left after "baked", 0 while not baked */
    uint64_t start_us;
    uint64_t last_render_start_us;
    struct TRSPK_BakeProfRow current;
    struct TRSPK_BakeProfRow rows[TRSPK_BAKE_PROF_MAX_ROWS];
    uint32_t row_count;
    struct TRSPK_BakeProfSummary captures[TRSPK_BAKE_PROF_MAX_CAPTURES];
    uint32_t capture_count; /* ever opened */
    struct TRSPK_Bake* bake; /* the active renderer's: its clock */
    bool wrote_zone; /* the last frame uploaded a zone */
    uint64_t pre_start_us[TRSPK_BAKE_PROF_PREROLL];
    uint32_t pre_interval_us[TRSPK_BAKE_PROF_PREROLL];
    uint32_t pre_count;
} g_trspk_bake_prof;

static struct TRSPK_BakeProfSummary*
trspk_bake_prof_summary(void)
{
    assert(g_trspk_bake_prof.capture_count > 0u);
    return &g_trspk_bake_prof.captures[(g_trspk_bake_prof.capture_count - 1u) % TRSPK_BAKE_PROF_MAX_CAPTURES];
}

/* Ask the host whether the profile is on, handing it the hooks and clock
 * reads since the last ask. Turned off, an open capture is dropped: it would
 * close on frames it never saw. */
static void
trspk_bake_prof_ask(struct TRSPK_Bake* bake)
{
    bool const on = bake->backend.prof_on
                        ? bake->backend.prof_on(bake->backend.ctx, g_trspk_bake_prof.hooks, g_trspk_bake_prof.clock_reads)
                        : true;
    g_trspk_bake_prof.hooks = 0u;
    g_trspk_bake_prof.clock_reads = 0u;
    if( !on && g_trspk_bake_prof.open )
    {
        g_trspk_bake_prof.open = false;
        g_trspk_bake_prof.tail = 0u;
    }
    g_trspk_bake_prof.on = on;
}

void
trspk_bake_prof_attach(struct TRSPK_Bake* bake)
{
    assert(bake);
    g_trspk_bake_prof.bake = bake;
    trspk_bake_prof_ask(bake);
}

uint64_t
trspk_bake_prof_clock(void)
{
    struct TRSPK_Bake const* bake = g_trspk_bake_prof.bake;
    if( !g_trspk_bake_prof.on || !bake )
        return 0u;
    g_trspk_bake_prof.clock_reads++;
    return bake->backend.now_us(bake->backend.ctx);
}

void
trspk_bake_prof_add(
    enum TRSPK_BakeProfPhase phase,
    uint64_t t0,
    uint32_t count,
    uint64_t bytes)
{
    uint64_t now;
    struct TRSPK_BakeProfRow* row = &g_trspk_bake_prof.current;
    assert(phase < TRSPK_BAKE_PROF_PHASE_COUNT);
    if( !g_trspk_bake_prof.on )
        return;
    g_trspk_bake_prof.hooks++;
    now = trspk_bake_prof_clock();
    row->phase_us[phase] += (uint32_t)(now > t0 ? now - t0 : 0u);
    row->phase_n[phase] += count;
    row->phase_bytes[phase] += (uint32_t)bytes;
}

void
trspk_bake_prof_count(
    enum TRSPK_BakeProfPhase phase,
    uint32_t n)
{
    assert(phase < TRSPK_BAKE_PROF_PHASE_COUNT);
    if( !g_trspk_bake_prof.on )
        return;
    g_trspk_bake_prof.hooks++;
    g_trspk_bake_prof.current.phase_n[phase] += n;
}

void
trspk_bake_prof_budget(uint64_t budget_us)
{
    if( !g_trspk_bake_prof.on )
        return;
    g_trspk_bake_prof.hooks++;
    g_trspk_bake_prof.current.budget_us = (uint32_t)budget_us;
}

void
trspk_bake_prof_rendered(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us)
{
    uint64_t now;
    struct TRSPK_BakeProfRow* row = &g_trspk_bake_prof.current;
    assert(bake);
    g_trspk_bake_prof.bake = bake;
    /* Once a frame: is the source on, and the meter's counts so far. */
    trspk_bake_prof_ask(bake);
    if( !g_trspk_bake_prof.on )
        return;
    g_trspk_bake_prof.hooks++;
    now = trspk_bake_prof_clock();
    row->render_us = (uint32_t)(now > render_start_us ? now - render_start_us : 0u);
    row->interval_us = g_trspk_bake_prof.last_render_start_us && render_start_us > g_trspk_bake_prof.last_render_start_us
                           ? (uint32_t)(render_start_us - g_trspk_bake_prof.last_render_start_us)
                           : 0u;
    row->t_us = g_trspk_bake_prof.open && render_start_us > g_trspk_bake_prof.start_us
                    ? (uint32_t)(render_start_us - g_trspk_bake_prof.start_us)
                    : 0u;
    g_trspk_bake_prof.last_render_start_us = render_start_us;
}

/* The back end's device string, fit for a JSON string: quotes, backslashes
 * and control bytes become '. */
static char const*
trspk_bake_prof_device(
    struct TRSPK_Bake const* bake,
    char* out,
    size_t cap)
{
    char const* name = bake && bake->backend.device ? bake->backend.device(bake->backend.ctx) : NULL;
    size_t n = 0u;
    assert(out);
    assert(cap > 0u);
    for( ; name && name[n] && n + 1u < cap; n++ )
    {
        unsigned char const c = (unsigned char)name[n];
        out[n] = c == '"' || c == '\\' || c < 0x20u ? '\'' : (char)c;
    }
    out[n] = '\0';
    return out;
}

static void
trspk_bake_prof_close(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakeProfSummary* s = trspk_bake_prof_summary();
    struct TRSPK_ZoneTable const* table = bake->zones;
    double const to_baked_ms =
        s->baked_frame != UINT32_MAX && s->baked_us >= s->swap_us ? (double)(s->baked_us - s->swap_us) / 1000.0 : -1.0;
    char json[1280];
    char device[192];
    g_trspk_bake_prof.open = false;
    if( !bake->backend.report )
        return;
    snprintf(
        json,
        sizeof(json),
        "{\"by\":\"%s\",\"zones\":%u,\"not_up\":%u,\"frames\":%u,\"to_whole_ms\":%.1f,\"slow\":%u,"
        "\"bake\":[%.1f,%llu,%.1f],\"up_zone\":[%.1f,%llu,%.1f,%.1f],"
        "\"draw\":[%.1f,%.1f],\"held\":%llu,\"interval_max\":%.1f,\"render_max\":%.1f,\"gpu_lag_max\":%u,"
        "\"up_zone_frames\":%u,\"after_write\":[%u,%.2f,%.3f],\"other\":[%u,%.2f,%.3f],"
        "\"vertex_bytes\":%u,\"layout\":\"%s\",\"device\":\"%s\","
        "\"pose_writes\":%llu,\"pose_write_mb\":%.1f,\"rebuild_max\":%.1f,\"rebuild_slow\":%u,"
        "\"pages\":[%u,%u],\"zone_buffers\":[%u,%u,%u,%u],\"zone_mb\":[%.1f,%.1f]}",
        s->opened_by,
        s->records,
        s->unbaked_at_open,
        s->frames,
        to_baked_ms,
        s->slow_frames,
        (double)s->phase_us[TRSPK_BAKE_PROF_BAKE] / 1000.0,
        (unsigned long long)s->phase_n[TRSPK_BAKE_PROF_BAKE],
        (double)s->phase_max_us[TRSPK_BAKE_PROF_BAKE] / 1000.0,
        (double)s->phase_us[TRSPK_BAKE_PROF_UP_ZONE] / 1000.0,
        (unsigned long long)s->phase_n[TRSPK_BAKE_PROF_UP_ZONE],
        (double)s->phase_max_us[TRSPK_BAKE_PROF_UP_ZONE] / 1000.0,
        (double)s->phase_bytes[TRSPK_BAKE_PROF_UP_ZONE] / 1048576.0,
        (double)s->phase_us[TRSPK_BAKE_PROF_DRAW] / 1000.0,
        (double)s->phase_max_us[TRSPK_BAKE_PROF_DRAW] / 1000.0,
        (unsigned long long)s->phase_n[TRSPK_BAKE_PROF_HELD],
        (double)s->interval_max_us / 1000.0,
        (double)s->render_max_us / 1000.0,
        s->gpu_lag_max,
        s->up_zone_frames,
        s->after_write_frames,
        s->after_write_frames ? (double)s->after_write_interval_us / 1000.0 / s->after_write_frames : 0.0,
        s->after_write_frames ? (double)s->after_write_draw_us / 1000.0 / s->after_write_frames : 0.0,
        s->other_frames,
        s->other_frames ? (double)s->other_interval_us / 1000.0 / s->other_frames : 0.0,
        s->other_frames ? (double)s->other_draw_us / 1000.0 / s->other_frames : 0.0,
        bake->caps.vertex_bytes,
        bake->caps.layout ? bake->caps.layout : "",
        trspk_bake_prof_device(bake, device, sizeof(device)),
        (unsigned long long)bake->pose_writes,
        (double)bake->pose_write_bytes / 1048576.0,
        (double)s->rebuild_max_us / 1000.0,
        s->rebuild_slow,
        bake->pool.page_count,
        bake->pool.spare_page_count,
        table->buffers_made,
        table->buffers_reused,
        table->buffers_deleted,
        table->free_count,
        (double)(table->buffer_vertices * bake->caps.vertex_bytes) / 1048576.0,
        (double)(table->buffer_vertices_high * bake->caps.vertex_bytes) / 1048576.0);
    bake->backend.report(bake->backend.ctx, "bake_profile", json);
}
void
trspk_bake_prof_frame_end(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakeProfRow* row = &g_trspk_bake_prof.current;
    assert(bake);
    if( !g_trspk_bake_prof.on )
        return;
    g_trspk_bake_prof.hooks++;
    if( g_trspk_bake_prof.open )
    {
        struct TRSPK_BakeProfSummary* s = trspk_bake_prof_summary();
        struct TRSPK_ZoneTable const* table = bake->zones;
        uint64_t queued_vertices = 0u;
        row->queued_zones = 0u;
        for( uint32_t z = 0u; z < table->high; z++ )
            if( table->zones[z].state == TRSPK_ZONE_WAITING )
            {
                row->queued_zones++;
                queued_vertices += table->zones[z].record_vertices;
            }
        row->queued_kvertices = (uint32_t)(queued_vertices >> 10);
        row->gpu_lag = bake->backend.gpu_lag ? bake->backend.gpu_lag(bake->backend.ctx) : 0u;
        row->zone_buf_mb = (uint32_t)((table->buffer_vertices * bake->caps.vertex_bytes) >> 20);
        if( row->phase_n[TRSPK_BAKE_PROF_UP_ZONE] > 0u )
            s->up_zone_frames++;
        for( uint32_t p = 0u; p < TRSPK_BAKE_PROF_PHASE_COUNT; p++ )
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
        if( s->baked_frame == UINT32_MAX )
        {
            if( row->interval_us > s->rebuild_max_us )
                s->rebuild_max_us = row->interval_us;
            s->rebuild_slow += row->interval_us > 16667u ? 1u : 0u;
        }
        if( s->swap_frame != UINT32_MAX && s->baked_frame == UINT32_MAX )
        {
            if( g_trspk_bake_prof.wrote_zone )
            {
                s->after_write_frames++;
                s->after_write_interval_us += row->interval_us;
                s->after_write_draw_us += row->phase_us[TRSPK_BAKE_PROF_DRAW];
            }
            else
            {
                s->other_frames++;
                s->other_interval_us += row->interval_us;
                s->other_draw_us += row->phase_us[TRSPK_BAKE_PROF_DRAW];
            }
        }
        g_trspk_bake_prof.wrote_zone = row->phase_bytes[TRSPK_BAKE_PROF_UP_ZONE] > 0u;
        if( g_trspk_bake_prof.row_count < TRSPK_BAKE_PROF_MAX_ROWS )
            g_trspk_bake_prof.rows[g_trspk_bake_prof.row_count++] = *row;
        s->frames++;
        if( g_trspk_bake_prof.tail > 0u && --g_trspk_bake_prof.tail == 0u )
            trspk_bake_prof_close(bake);
    }
    else
    {
        uint32_t const at = g_trspk_bake_prof.pre_count++ % TRSPK_BAKE_PROF_PREROLL;
        g_trspk_bake_prof.pre_start_us[at] = g_trspk_bake_prof.last_render_start_us;
        g_trspk_bake_prof.pre_interval_us[at] = row->interval_us;
    }
    memset(row, 0, sizeof(*row));
}

void
trspk_bake_prof_event(
    struct TRSPK_Bake* bake,
    char const* kind,
    uint32_t records,
    uint32_t unbaked)
{
    struct TRSPK_BakeProfSummary* s;
    uint64_t now;
    bool opens;
    assert(bake);
    assert(kind);
    g_trspk_bake_prof.bake = bake;
    if( !g_trspk_bake_prof.on )
        return;
    g_trspk_bake_prof.hooks++;
    now = trspk_bake_prof_clock();
    opens = strcmp(kind, "begin") == 0 || strcmp(kind, "present") == 0;
    if( !g_trspk_bake_prof.open && opens )
    {
        g_trspk_bake_prof.open = true;
        g_trspk_bake_prof.tail = 0u;
        g_trspk_bake_prof.start_us = now;
        g_trspk_bake_prof.row_count = 0u;
        g_trspk_bake_prof.capture_count++;
        s = trspk_bake_prof_summary();
        memset(s, 0, sizeof(*s));
        snprintf(s->opened_by, sizeof(s->opened_by), "%s", kind);
        s->swap_frame = UINT32_MAX;
        s->baked_frame = UINT32_MAX;
        for( uint32_t i = 0u; i < TRSPK_BAKE_PROF_PREROLL && i < g_trspk_bake_prof.pre_count; i++ )
        {
            if( g_trspk_bake_prof.pre_start_us[i] + TRSPK_BAKE_PROF_PREROLL_US < now )
                continue;
            if( g_trspk_bake_prof.pre_interval_us[i] > s->rebuild_max_us )
                s->rebuild_max_us = g_trspk_bake_prof.pre_interval_us[i];
            s->rebuild_slow += g_trspk_bake_prof.pre_interval_us[i] > 16667u ? 1u : 0u;
        }
        g_trspk_bake_prof.pre_count = 0u;
    }
    if( !g_trspk_bake_prof.open )
        return;
    s = trspk_bake_prof_summary();
    if( strcmp(kind, "present") == 0 && s->swap_frame == UINT32_MAX )
    {
        s->swap_frame = s->frames;
        s->swap_us = now;
        s->records = records;
        s->unbaked_at_open = unbaked;
    }
    if( strcmp(kind, "whole") == 0 && s->swap_frame != UINT32_MAX && s->baked_frame == UINT32_MAX )
    {
        s->baked_frame = s->frames;
        s->baked_us = now;
        g_trspk_bake_prof.tail = TRSPK_BAKE_PROF_TAIL_FRAMES;
    }
}

/* The page's read: every summary and, when `with_rows`, the latest capture's
 * rows (one array per frame, columns named in "cols"). malloc'd; the caller
 * frees it. Poll without rows: with them it is ~1 MB of text. */
char*
trspk_bake_prof_json(int with_rows)
{
    static char const* const phase_names[TRSPK_BAKE_PROF_PHASE_COUNT] = {
        "bake", "up_zone", "draw", "held"
    };
    size_t const cap = 4096u + (size_t)TRSPK_BAKE_PROF_MAX_CAPTURES * 1024u + (size_t)(with_rows ? g_trspk_bake_prof.row_count : 0u) * 300u;
    char* out = malloc(cap);
    size_t at = 0u;
    uint32_t const first =
        g_trspk_bake_prof.capture_count > TRSPK_BAKE_PROF_MAX_CAPTURES ? g_trspk_bake_prof.capture_count - TRSPK_BAKE_PROF_MAX_CAPTURES : 0u;
    assert(out);
#define TBP_PUT(...) at += (size_t)snprintf(out + at, at < cap ? cap - at : 0u, __VA_ARGS__)
    {
        char device[192];
        struct TRSPK_Bake const* b = g_trspk_bake_prof.bake;
        TBP_PUT(
            "{\"open\":%d,\"device\":\"%s\",\"pose_writes\":%llu,\"pose_write_mb\":%.1f,\"captures\":[",
            g_trspk_bake_prof.open ? 1 : 0,
            trspk_bake_prof_device(b, device, sizeof(device)),
            (unsigned long long)(b ? b->pose_writes : 0u),
            b ? (double)b->pose_write_bytes / 1048576.0 : 0.0);
    }
    for( uint32_t c = first; c < g_trspk_bake_prof.capture_count; c++ )
    {
        struct TRSPK_BakeProfSummary const* s = &g_trspk_bake_prof.captures[c % TRSPK_BAKE_PROF_MAX_CAPTURES];
        TBP_PUT(
            "%s{\"n\":%u,\"by\":\"%s\",\"zones\":%u,\"not_up\":%u,\"frames\":%u,\"present_frame\":%d,"
            "\"whole_frame\":%d,\"to_whole_ms\":%.2f,\"slow\":%u,\"interval_max_ms\":%.2f,\"render_max_ms\":%.2f,"
            "\"gpu_lag_max\":%u,\"up_zone_frames\":%u,\"rebuild_max_ms\":%.2f,"
            "\"rebuild_slow\":%u",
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
            s->up_zone_frames,
            (double)s->rebuild_max_us / 1000.0,
            s->rebuild_slow);
        for( uint32_t p = 0u; p < TRSPK_BAKE_PROF_PHASE_COUNT; p++ )
            TBP_PUT(
                ",\"%s\":{\"ms\":%.2f,\"n\":%llu,\"mb\":%.2f,\"max_ms\":%.2f}",
                phase_names[p],
                (double)s->phase_us[p] / 1000.0,
                (unsigned long long)s->phase_n[p],
                (double)s->phase_bytes[p] / 1048576.0,
                (double)s->phase_max_us[p] / 1000.0);
        TBP_PUT("}");
    }
    TBP_PUT(
        "],\"cols\":[\"t_us\",\"interval_us\",\"render_us\",\"budget_us\",\"queued_zones\",\"queued_kvertices\","
        "\"gpu_lag\",\"zone_buf_mb\"");
    for( uint32_t p = 0u; p < TRSPK_BAKE_PROF_PHASE_COUNT; p++ )
        TBP_PUT(",\"%s_us\",\"%s_n\",\"%s_bytes\"", phase_names[p], phase_names[p], phase_names[p]);
    TBP_PUT("],\"rows\":[");
    for( uint32_t r = 0u; with_rows && r < g_trspk_bake_prof.row_count; r++ )
    {
        struct TRSPK_BakeProfRow const* row = &g_trspk_bake_prof.rows[r];
        TBP_PUT(
            "%s[%u,%u,%u,%u,%u,%u,%u,%u",
            r ? "," : "",
            row->t_us,
            row->interval_us,
            row->render_us,
            row->budget_us,
            row->queued_zones,
            row->queued_kvertices,
            row->gpu_lag,
            row->zone_buf_mb);
        for( uint32_t p = 0u; p < TRSPK_BAKE_PROF_PHASE_COUNT; p++ )
            TBP_PUT(",%u,%u,%u", row->phase_us[p], row->phase_n[p], row->phase_bytes[p]);
        TBP_PUT("]");
    }
    TBP_PUT("]}");
#undef TBP_PUT
    assert(at < cap);
    return out;
}

void
trspk_bake_prof_pool(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakePool const* pool;
    struct TRSPK_ZoneTable const* table;
    char json[384];
    assert(bake);
    if( !g_trspk_bake_prof.on || !bake->backend.report || !bake->zones )
        return;
    g_trspk_bake_prof.hooks++;
    pool = &bake->pool;
    table = bake->zones;
    snprintf(
        json,
        sizeof(json),
        "{\"frame\":%u,\"pages\":[%u,%u],\"pages_made\":%u,\"pages_deleted\":%u,\"renames\":%llu,"
        "\"zone_buffers\":[%u,%u,%u],\"free\":%u,\"mb\":%.1f,\"zone_mb_high\":%.1f}",
        bake->frame_serial,
        pool->page_count,
        pool->spare_page_count,
        pool->pages_made,
        pool->pages_deleted,
        (unsigned long long)pool->page_renames,
        table->buffers_made,
        table->buffers_reused,
        table->buffers_deleted,
        table->free_count,
        (double)trspk_bake_pool_bytes(bake) / 1048576.0,
        (double)(table->buffer_vertices_high * bake->caps.vertex_bytes) / 1048576.0);
    bake->backend.report(bake->backend.ctx, "bake_pool", json);
}