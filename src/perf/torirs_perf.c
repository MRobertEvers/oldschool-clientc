#include "telemetry/telemetry.h"
#include "perf/torirs_perf.h"
#include "mem/torirs_mem.h"
#include "log/torirs_log.h"

#ifndef TORIRS_PERF_DISABLE

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

int g_torirs_perf_enabled = 0;
uint64_t g_torirs_cc_create_seq = 0;
uint64_t g_torirs_dirty_mark_seq = 0;
uint64_t g_torirs_dirty_topo_seq = 0;
uint64_t g_torirs_cs2_script_ns = 0;
int g_torirs_dirty_topo_line = 0;

#define TORIRS_PERF_RING 2048
#define TORIRS_PERF_BUDGET_NS 20000000ull /* 20 ms */
#define TORIRS_PERF_WINDOW_DEFAULT 1000
/* Gauge resample cadence when no window boundary is near. Small enough that the
 * exit report never quotes a stale growth figure, large enough that the full
 * tree walks behind the gauges cost nothing measurable. */
#define TORIRS_PERF_GAUGE_FALLBACK_FRAMES 64

struct TorirsPerfFrame
{
    uint64_t stage_ns[TORIRS_PERF_STAGE_COUNT];
    int64_t counters[TORIRS_PERF_CTR_COUNT];
    uint64_t total_ns;
    uint64_t main_thread_cpu_ns;
    int main_thread_cpu_ns_valid;
    uint64_t main_thread_cpu_cycles;
    int main_thread_cpu_cycles_valid;
    uint64_t main_thread_cpu_calibration_cycles;
    int main_thread_cpu_calibration_cycles_valid;
};

static struct TorirsPerfFrame g_cur;
/* Heap, and only while perf is on.  TORIRS_PERF_RING frames is 3.86 MB on
 * win32; as .bss that was private commit charged to every client start,
 * including the memory-gated ones that never enable perf.  Nothing touches
 * it when disabled: every writer is behind `g_torirs_perf_enabled`
 * (perf/torirs_perf.h:640-701) and every reader behind `g_ring_count`,
 * which TorirsPerf_Init leaves at 0. */
static struct TorirsPerfFrame* g_ring;
static int g_ring_count;
static int g_ring_head;
static uint64_t g_frame_begin_ns;
static uint64_t g_frame_cpu_begin_ns;
static int g_frame_cpu_begin_valid;
static uint64_t g_frame_cpu_cycle_begin;
static int g_frame_cpu_cycle_begin_valid;
static int g_cpu_pending_ring_index;
static uint64_t g_cpu_pending_begin_ns;
static int g_cpu_pending_begin_valid;
static uint64_t g_cpu_pending_cycle_begin;
static int g_cpu_pending_cycle_begin_valid;
static uint64_t g_stage_begin_ns[TORIRS_PERF_STAGE_COUNT];
static int g_stage_depth[TORIRS_PERF_STAGE_COUNT];
/* Samples taken between one frame's end and the next frame's begin. */
static uint64_t g_stage_carry_ns[TORIRS_PERF_STAGE_COUNT];
static uint64_t g_total_frames;
static uint64_t g_frames_over_budget;
static char g_csv_path[512];
static int g_window_frames;
static int g_window_index;
/* Sticky per-site "a gauge sample is wanted" flags; see
 * TorirsPerf_GaugeSampleDue. */
static int g_gauge_sample_due[TORIRS_PERF_GAUGE_SITE_COUNT] = { 1, 1 };
static FILE* g_window_csv;
static int g_window_csv_header_written;
static int g_window_flush_pending;

#if defined(_WIN32)
typedef BOOL(WINAPI* TorirsPerfQueryThreadCycleTimeFn)(HANDLE, unsigned long long*);
static TorirsPerfQueryThreadCycleTimeFn g_query_thread_cycle_time;
#endif

static char const* const g_stage_names[TORIRS_PERF_STAGE_COUNT] = {
    "frame",    "async",  "logic",  "cs2",     "layout", "interact",
    "emit",     "paint",  "build",  "render",  "pick_finish", "present", "server",
    "platform_poll", "command_drain", "app_run", "frame_post",
    "input_prep", "surface_sync", "display", "window_sync", "pace", "period", "cs2_settle", "ui_icon", "tick_packets",
    "cs2_settle_layout", "present_fill", "present_blit", "cs2_host_op",
    "cs2_settle_followups",
    "cs2_script",
    "task_queue_run",
    "cs2_task_start",
    "cs2_script_in",
    "task_io",
    "r_clear",
    "r_model",
    "r_sprite",
    "r_font",
    "r_rect",
    "r_other",
    "r_project",
    "r_sort",
    "r_raster",
};

/*
 * The stages and counters only the CS2 interpreter's profiling module feeds
 * (src/cs2vm2/cs2vm2_profiling.h). A build without CS2VM2_PROFILING compiles
 * them out, so the report says "not compiled in" for them instead of printing
 * zeros that read as "the VM did nothing".
 */
#include "cs2vm2/cs2vm2_profiling.h"

static int
torirs_perf_stage_compiled_in(int stage)
{
#if CS2VM2_PROFILING
    (void)stage;
    return 1;
#else
    return stage != TORIRS_PERF_STAGE_CS2_HOST_OP && stage != TORIRS_PERF_STAGE_CS2_SCRIPT &&
           stage != TORIRS_PERF_STAGE_CS2_SCRIPT_IN;
#endif
}

static int
torirs_perf_ctr_compiled_in(int ctr)
{
#if CS2VM2_PROFILING
    (void)ctr;
    return 1;
#else
    return ctr < TORIRS_PERF_CTR_CS2_SCRIPTS || ctr > TORIRS_PERF_CTR_CS2_FRAME_LOCALS_BYTES;
#endif
}

static char const* const g_ctr_names[TORIRS_PERF_CTR_COUNT] = {
    "uitree_find_id",
    "uitree_find_id_probes",
    "uitree_find_id_linear",
    "uitree_id_rebuild",
    "uitree_find_child",
    "uitree_find_child_hit",
    "uitree_find_child_ceil_miss",
    "uitree_walk_emit",
    "uitree_walk_emit_drag",
    "uitree_walk_hit",
    "uitree_walk_hover",
    "uitree_walk_drop",
    "uitree_emit_skip",
    "uitree_layout_resolve",
    "uitree_layout_skip",
    "uitree_layout_nodes",
    "uitree_layout_node_skip",
    "uitree_layout_depth_recompute",
    "uitree_ensure_layout",
    "uitree_cc_create",
    "uitree_cc_delete",
    "uitree_cc_deleteall",
    "uitree_cc_deleteall_rows",
    "uitree_apply_geo",
    "uitree_apply_content",
    "uitree_apply_hook",
    "uitree_apply_hook_skip",
    "uitree_apply_other",
    "uitree_apply_nochange",
    "uitree_key_scan",
    "uitree_key_scan_nodes",
    "uitree_components",
    "uitree_capacity",
    "uitree_free_list",
    "uitree_node_bytes",
    "cs2_scripts",
    "cs2_opcodes",
    "cs2_host_ops",
    "cs2_cycles",
    "cs2_aborts",
    "cs2_vm_acquire",
    "cs2_vm_pool_hit",
    "cs2_vm_pool_miss",
    "cs2_vm_init_ns",
    "cs2_vm_release_ns",
    "cs2_frame_pool_hit",
    "cs2_frame_pool_miss",
    "cs2_frame_push",
    "cs2_frame_clear_bytes",
    "cs2_frame_locals_bytes",
    "cache_model_hit",
    "cache_model_miss",
    "cache_model_evict",
    "cache_sprite_hit",
    "cache_sprite_miss",
    "cache_sprite_evict",
    "cache_texture_hit",
    "cache_texture_miss",
    "cache_objtype_hit",
    "cache_objtype_miss",
    "cache_npctype_hit",
    "cache_npctype_miss",
    "cache_loc_hit",
    "cache_loc_miss",
    "cache_other_hit",
    "cache_other_miss",
    "cache_group_hit",
    "cache_group_miss",
    "cache_group_evict",
    "cache_archive_hit",
    "cache_archive_miss",
    "cache_archive_evict",
    "model_inst_hit",
    "model_inst_miss",
    "model_inst_evict",
    "painter_pops",
    "painter_gate_rejects",
    "painter_pushes",
    "painter_push_dedup",
    "painter_drain_events",
    "painter_commands",
    "painter_tiles_remaining_set",
    "scene_elements",
    "scene_anim_list",
    "zone_map_count",
    "zone_map_capacity",
    "npc_slot_max",
    "cache_model_size",
    "cache_sprite_size",
    "iface_open",
    "iface_close",
    "iface_bake",
    "iface_bake_reuse",
    "iface_mount_ns",
    "iface_close_ns",
    "iface_groups_resident",
    "uitree_hidden",
    "uitree_unmounted",
    "uitree_freed",
    "uitree_hook_blocks",
    "uitree_hook_bytes",
    "host_inv_hooks",
    "host_var_hooks",
    "host_stat_hooks",
    "bridge_sprite_map",
    "bridge_model_map",
    "bridge_obj_icon_map",
    "cache_clientscript_size",
    "uitree_anim_scan",
    "uitree_anim_scan_nodes",
    "uitree_anim_model_nodes",
    "uitree_wheel_scan_nodes",
    "uitree_opkey_scan_nodes",
    "uitree_hook_index_rebuild_nodes",
    "iface_group_scan_nodes",
    "d3d9_world_atlas_upload_bytes",
    "d3d9_world_atlas_uploads",
    "d3d9_animated_texture_upload_bytes",
    "d3d9_animated_texture_uploads",
    "d3d9_ui_texture_upload_bytes",
    "d3d9_ui_texture_uploads",
    "d3d9_ui_model_fallbacks",
    "d3d9_ui_batch_draws",
    "d3d9_ui_widget_draws",
    "d3d9_ui_rotmask_draws",
    "d3d9_static_vbo_upload_bytes",
    "d3d9_static_vbo_uploads",
    "d3d9_dynamic_vbo_upload_bytes",
    "d3d9_dynamic_vbo_uploads",
    "d3d9_static_batch_builds",
    "d3d9_static_batch_active_pages",
    "d3d9_ibo_upload_bytes",
    "d3d9_ibo_uploads",
    "d3d9_ibo_indices",
    "d3d9_ibo_chain_nodes",
    "d3d9_draw_ranges",
    "d3d9_draw_calls",
    "d3d9_page_switches",
    "d3d9_texture_switches",
    "d3d9_stream_switches",
    "d3d9_z_opaque_triangles",
    "d3d9_z_blended_triangles",
    "d3d9_z_sorted_models",
    "gl_atlas_upload_bytes",
    "gl_atlas_uploads",
    "gl_static_vbo_upload_bytes",
    "gl_static_vbo_uploads",
    "gl_dynamic_vbo_upload_bytes",
    "gl_dynamic_vbo_uploads",
    "gl_ibo_upload_bytes",
    "gl_ibo_uploads",
    "gl_draw_ranges",
    "gl_ui_batch_draws",
    "gl_project_skipped",
    "gl_draw_calls",
    "gl_attrib_rebinds",
    "gl_2d_batch_flushes",
    "gl_z_opaque_triangles",
    "gl_z_blended_triangles",
    "gl_z_sorted_models",
    "logic_ticks",
    "proto_packets",
    "ui_icon_raster",
    "ui_model_build",
    "npc_model_cache_hit",
    "npc_model_cache_miss",
    "present_blit_1to1",
    "present_blit_stretch",
    "present_blit_pixels",
    "present_fill_pixels",
    "chrome_strip_vischeck",
    "overlay_off_canvas",
    "emit_list_same",
    "emit_list_diff",
    "emit_desc_diff",
    "emit_dirty_bumps",
    "emit_dirty_unreached",
    "emit_dirty_mark",
    "emit_dirty_topo",
    "emit_gen_quiet",
    "emit_gen_unsound",
    "task_steps",
    "task_resumes",
    "task_ends",
    "anim_marks",
    "gate_tree_quiet",
    "gate_hover_quiet",
    "emit_retained",
    "emit_retain_blocked",
    "r_cmds",
    "r_cmds_model",
    "r_cmds_sprite",
    "r_cmds_font",
    "r_cmds_rect",
    "r_model_culled",
    "r_model_drawn",
    "r_model_sort_empty",
    "r_model_faces",
};

/* COUNT_SET gauges: window flush reports last sample, not a sum. */
static int
ctr_is_gauge(enum TorirsPerfCounter ctr)
{
    switch( ctr )
    {
    case TORIRS_PERF_CTR_UITREE_COMPONENTS:
    case TORIRS_PERF_CTR_UITREE_CAPACITY:
    case TORIRS_PERF_CTR_UITREE_FREE_LIST:
    case TORIRS_PERF_CTR_UITREE_NODE_BYTES:
    case TORIRS_PERF_CTR_PAINTER_COMMANDS:
    case TORIRS_PERF_CTR_PAINTER_TILES_REMAINING_SET:
    case TORIRS_PERF_CTR_SCENE_ELEMENTS:
    case TORIRS_PERF_CTR_SCENE_ANIM_LIST:
    case TORIRS_PERF_CTR_ZONE_MAP_COUNT:
    case TORIRS_PERF_CTR_ZONE_MAP_CAPACITY:
    case TORIRS_PERF_CTR_NPC_SLOT_MAX:
    case TORIRS_PERF_CTR_CACHE_MODEL_SIZE:
    case TORIRS_PERF_CTR_CACHE_SPRITE_SIZE:
    case TORIRS_PERF_CTR_IFACE_GROUPS_RESIDENT:
    case TORIRS_PERF_CTR_UITREE_HIDDEN:
    case TORIRS_PERF_CTR_UITREE_UNMOUNTED:
    case TORIRS_PERF_CTR_UITREE_FREED:
    case TORIRS_PERF_CTR_UITREE_HOOK_BLOCKS:
    case TORIRS_PERF_CTR_UITREE_HOOK_BYTES:
    case TORIRS_PERF_CTR_HOST_INV_HOOKS:
    case TORIRS_PERF_CTR_HOST_VAR_HOOKS:
    case TORIRS_PERF_CTR_HOST_STAT_HOOKS:
    case TORIRS_PERF_CTR_D3D9_STATIC_BATCH_ACTIVE_PAGES:
    case TORIRS_PERF_CTR_BRIDGE_SPRITE_MAP:
    case TORIRS_PERF_CTR_BRIDGE_MODEL_MAP:
    case TORIRS_PERF_CTR_BRIDGE_OBJ_ICON_MAP:
    case TORIRS_PERF_CTR_CACHE_CLIENTSCRIPT_SIZE:
        return 1;
    default:
        return 0;
    }
}

static uint64_t
torirs_perf_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* CPU time consumed by the calling thread. Unlike the monotonic wall clock,
 * this clock does not advance while Present, an event wait, or the frame
 * limiter has the main thread blocked. GetThreadTimes is available on XP.
 * clock() is only a last-resort process-CPU fallback for targets without a
 * portable thread clock (notably some Emscripten/libc combinations). */
static int
torirs_perf_main_thread_cpu_now_ns(uint64_t* out_ns)
{
#if defined(_WIN32)
    FILETIME create_time;
    FILETIME exit_time;
    FILETIME kernel_time;
    FILETIME user_time;
    ULARGE_INTEGER kernel_ticks;
    ULARGE_INTEGER user_ticks;

    if( !GetThreadTimes(
            GetCurrentThread(), &create_time, &exit_time, &kernel_time, &user_time) )
        return 0;
    kernel_ticks.LowPart = kernel_time.dwLowDateTime;
    kernel_ticks.HighPart = kernel_time.dwHighDateTime;
    user_ticks.LowPart = user_time.dwLowDateTime;
    user_ticks.HighPart = user_time.dwHighDateTime;
    *out_ns = (kernel_ticks.QuadPart + user_ticks.QuadPart) * 100ull;
    return 1;
#elif defined(CLOCK_THREAD_CPUTIME_ID) && !defined(__EMSCRIPTEN__)
    struct timespec ts;
    if( clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0 )
        return 0;
    *out_ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    return 1;
#else
    clock_t ticks = clock();
    uint64_t value;
    if( ticks == (clock_t)-1 || CLOCKS_PER_SEC <= 0 )
        return 0;
    value = (uint64_t)ticks;
    *out_ns = (value / (uint64_t)CLOCKS_PER_SEC) * 1000000000ull;
    *out_ns +=
        ((value % (uint64_t)CLOCKS_PER_SEC) * 1000000000ull) /
        (uint64_t)CLOCKS_PER_SEC;
    return 1;
#endif
}

static char const*
torirs_perf_main_thread_cpu_clock_name(void)
{
#if defined(_WIN32)
    return "GetThreadTimes";
#elif defined(CLOCK_THREAD_CPUTIME_ID) && !defined(__EMSCRIPTEN__)
    return "CLOCK_THREAD_CPUTIME_ID";
#else
    return "clock_process_fallback";
#endif
}

/* QueryThreadCycleTime is Vista+, so resolve it dynamically. The XP binary
 * must not acquire a loader-time import which XP's kernel32 cannot satisfy. */
static void
torirs_perf_cpu_cycle_clock_init(void)
{
#if defined(_WIN32)
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    g_query_thread_cycle_time = NULL;
    if( kernel32 )
    {
        FARPROC proc = GetProcAddress(kernel32, "QueryThreadCycleTime");
        if( proc && sizeof(proc) == sizeof(g_query_thread_cycle_time) )
            memcpy(&g_query_thread_cycle_time, &proc, sizeof(proc));
    }
#endif
}

static int
torirs_perf_main_thread_cpu_cycles_now(uint64_t* out_cycles)
{
#if defined(_WIN32)
    unsigned long long cycles;
    if( !g_query_thread_cycle_time ||
        !g_query_thread_cycle_time(GetCurrentThread(), &cycles) )
        return 0;
    *out_cycles = (uint64_t)cycles;
    return 1;
#else
    (void)out_cycles;
    return 0;
#endif
}

static char const*
torirs_perf_cpu_direct_distribution_name(void)
{
#if defined(_WIN32)
    return "coarse_direct";
#else
    return "direct";
#endif
}

/* GetThreadTimes is scheduler-accounting based on XP and may not post a short
 * burst of execution until the thread is switched out by the subsequent frame
 * wait. Finalize a frame at the next FrameBegin (or at Report) so that CPU time
 * posted during that wait is attributed to the frame which consumed it. The
 * CPU clock itself does not advance during the wait. */
static void
main_thread_cpu_finalize_pending(
    uint64_t cpu_now_ns,
    int cpu_now_valid,
    uint64_t cpu_cycle_now,
    int cpu_cycle_now_valid)
{
    if( g_cpu_pending_ring_index < 0 )
        return;
    if( g_cpu_pending_begin_valid && cpu_now_valid &&
        cpu_now_ns >= g_cpu_pending_begin_ns )
    {
        g_ring[g_cpu_pending_ring_index].main_thread_cpu_ns =
            cpu_now_ns - g_cpu_pending_begin_ns;
        g_ring[g_cpu_pending_ring_index].main_thread_cpu_ns_valid = 1;
    }
    if( g_cpu_pending_cycle_begin_valid && cpu_cycle_now_valid &&
        cpu_cycle_now >= g_cpu_pending_cycle_begin )
    {
        g_ring[g_cpu_pending_ring_index].main_thread_cpu_calibration_cycles =
            cpu_cycle_now - g_cpu_pending_cycle_begin;
        g_ring[g_cpu_pending_ring_index]
            .main_thread_cpu_calibration_cycles_valid = 1;
    }
    g_cpu_pending_ring_index = -1;
    g_cpu_pending_begin_valid = 0;
    g_cpu_pending_cycle_begin_valid = 0;
}

static void
window_csv_open(void)
{
    char path[560];
    size_t n;

    if( !g_csv_path[0] || g_window_csv )
        return;
    n = strlen(g_csv_path);
    if( n + 16 >= sizeof(path) )
        return;
    memcpy(path, g_csv_path, n);
    memcpy(path + n, ".windows.csv", 13);
    g_window_csv = fopen(path, "w");
    if( !g_window_csv )
    {
        TORIRS_ERR("torirs_perf: failed to open window csv %s\n", path);
        return;
    }
    fprintf(
        g_window_csv,
        "kind,name,mean_ns,p50_ns,p95_ns,max_ns,total,per_frame,window\n");
    g_window_csv_header_written = 1;
    TORIRS_REPORT("torirs_perf: window=%d writing %s\n", g_window_frames, path);
}

static int
cmp_u64(void const* a, void const* b)
{
    uint64_t va = *(uint64_t const*)a;
    uint64_t vb = *(uint64_t const*)b;
    return (va > vb) - (va < vb);
}

static void
percentile(uint64_t* sorted, int n, double p, uint64_t* out)
{
    int idx;
    if( n <= 0 )
    {
        *out = 0;
        return;
    }
    idx = (int)(p * (double)(n - 1) + 0.5);
    if( idx < 0 )
        idx = 0;
    if( idx >= n )
        idx = n - 1;
    *out = sorted[idx];
}

/* Stats over the most recent `n` frames in the ring (n <= g_ring_count). */
static void
stage_stats_tail(
    enum TorirsPerfStage stage,
    int n,
    uint64_t* mean_out,
    uint64_t* p50_out,
    uint64_t* p95_out,
    uint64_t* max_out)
{
    static uint64_t buf[TORIRS_PERF_RING];
    int i;
    uint64_t sum = 0;
    uint64_t mx = 0;

    if( n > g_ring_count )
        n = g_ring_count;
    if( n <= 0 )
    {
        *mean_out = *p50_out = *p95_out = *max_out = 0;
        return;
    }
    /* Ring head points at next write; last written is (head - 1). */
    for( i = 0; i < n; i++ )
    {
        int idx = g_ring_head - 1 - i;
        if( idx < 0 )
            idx += TORIRS_PERF_RING;
        {
            uint64_t v = g_ring[idx].stage_ns[stage];
            buf[i] = v;
            sum += v;
            if( v > mx )
                mx = v;
        }
    }
    qsort(buf, (size_t)n, sizeof(buf[0]), cmp_u64);
    *mean_out = sum / (uint64_t)n;
    percentile(buf, n, 0.50, p50_out);
    percentile(buf, n, 0.95, p95_out);
    *max_out = mx;
}

static void
stage_stats(
    enum TorirsPerfStage stage,
    uint64_t* mean_out,
    uint64_t* p50_out,
    uint64_t* p95_out,
    uint64_t* max_out)
{
    static uint64_t buf[TORIRS_PERF_RING];
    int i;
    int n = g_ring_count;
    uint64_t sum = 0;
    uint64_t mx = 0;

    for( i = 0; i < n; i++ )
    {
        uint64_t v = g_ring[i].stage_ns[stage];
        buf[i] = v;
        sum += v;
        if( v > mx )
            mx = v;
    }
    qsort(buf, (size_t)n, sizeof(buf[0]), cmp_u64);
    *mean_out = n ? sum / (uint64_t)n : 0;
    percentile(buf, n, 0.50, p50_out);
    percentile(buf, n, 0.95, p95_out);
    *max_out = mx;
}

/* CPU stats are deliberately separate from the stage array. Stage timings are
 * wall durations and may contain useful blocking time (especially Present),
 * while this metric answers how much main-thread execution the frame used.
 *
 * GetThreadTimes has a coarse scheduler quantum on Windows. When the modern
 * cycle API is available, retain GetThreadTimes as the authoritative aggregate
 * and apportion that aggregate across frames according to their cycle deltas.
 * The distribution is explicitly an estimate: cycle counts alone are not
 * portable elapsed time, and the scale is recalibrated for every report/window. */
struct TorirsPerfCpuStats
{
    uint64_t mean_ns;
    uint64_t p50_ns;
    uint64_t p95_ns;
    uint64_t max_ns;
    uint64_t raw_total_ns;
    int cycle_normalized_estimate;
    int complete;
};

static int
main_thread_cpu_frame_index(int i, int tail)
{
    int idx;
    if( !tail )
        return i;
    idx = g_ring_head - 1 - i;
    if( idx < 0 )
        idx += TORIRS_PERF_RING;
    return idx;
}

static void
main_thread_cpu_stats_impl(int n, int tail, struct TorirsPerfCpuStats* out)
{
    static uint64_t buf[TORIRS_PERF_RING];
    int i;
    int cycles_usable = 1;
    int raw_usable = 1;
    uint64_t raw_total = 0;
    uint64_t work_cycle_total = 0;
    uint64_t calibration_cycle_total = 0;
    uint64_t value_total = 0;
    uint64_t mx = 0;
    double ns_per_cycle = 0.0;

    memset(out, 0, sizeof(*out));
    if( n > g_ring_count )
        n = g_ring_count;
    if( n <= 0 )
        return;

    for( i = 0; i < n; i++ )
    {
        struct TorirsPerfFrame const* frame =
            &g_ring[main_thread_cpu_frame_index(i, tail)];
        if( !frame->main_thread_cpu_ns_valid )
            raw_usable = 0;
        raw_total += frame->main_thread_cpu_ns;
        if( !frame->main_thread_cpu_cycles_valid ||
            !frame->main_thread_cpu_calibration_cycles_valid )
            cycles_usable = 0;
        work_cycle_total += frame->main_thread_cpu_cycles;
        calibration_cycle_total += frame->main_thread_cpu_calibration_cycles;
    }
    if( !raw_usable || raw_total == 0 || work_cycle_total == 0 ||
        calibration_cycle_total == 0 )
        cycles_usable = 0;
    if( cycles_usable )
        ns_per_cycle = (double)raw_total / (double)calibration_cycle_total;

    for( i = 0; i < n; i++ )
    {
        struct TorirsPerfFrame const* frame =
            &g_ring[main_thread_cpu_frame_index(i, tail)];
        uint64_t value = frame->main_thread_cpu_ns;
        if( cycles_usable )
            value = (uint64_t)((double)frame->main_thread_cpu_cycles *
                                   ns_per_cycle +
                               0.5);
        buf[i] = value;
        value_total += value;
        if( value > mx )
            mx = value;
    }
    qsort(buf, (size_t)n, sizeof(buf[0]), cmp_u64);
    out->mean_ns = value_total / (uint64_t)n;
    percentile(buf, n, 0.50, &out->p50_ns);
    percentile(buf, n, 0.95, &out->p95_ns);
    out->max_ns = mx;
    out->raw_total_ns = raw_total;
    out->cycle_normalized_estimate = cycles_usable;
    out->complete = raw_usable;
}

static void
main_thread_cpu_stats_tail(int n, struct TorirsPerfCpuStats* out)
{
    main_thread_cpu_stats_impl(n, 1, out);
}

static void
main_thread_cpu_stats(struct TorirsPerfCpuStats* out)
{
    main_thread_cpu_stats_impl(g_ring_count, 0, out);
}

static void
ctr_totals(enum TorirsPerfCounter ctr, int64_t* total_out, double* mean_out)
{
    int i;
    int n = g_ring_count;
    int64_t sum = 0;
    for( i = 0; i < n; i++ )
        sum += g_ring[i].counters[ctr];
    *total_out = sum;
    *mean_out = n ? (double)sum / (double)n : 0.0;
}

static void
ctr_window(
    enum TorirsPerfCounter ctr,
    int n,
    int64_t* total_or_last_out,
    double* per_frame_out)
{
    int i;
    int64_t sum = 0;
    int64_t last = 0;

    if( n > g_ring_count )
        n = g_ring_count;
    if( n <= 0 )
    {
        *total_or_last_out = 0;
        *per_frame_out = 0.0;
        return;
    }
    for( i = 0; i < n; i++ )
    {
        int idx = g_ring_head - 1 - i;
        if( idx < 0 )
            idx += TORIRS_PERF_RING;
        last = g_ring[idx].counters[ctr];
        sum += last;
    }
    /* For gauges the first iteration of the reverse walk is the oldest;
     * re-read the most recent frame. */
    {
        int idx = g_ring_head - 1;
        if( idx < 0 )
            idx += TORIRS_PERF_RING;
        last = g_ring[idx].counters[ctr];
    }
    if( ctr_is_gauge(ctr) )
    {
        *total_or_last_out = last;
        *per_frame_out = (double)last;
    }
    else
    {
        *total_or_last_out = sum;
        *per_frame_out = (double)sum / (double)n;
    }
}

static void
window_flush(void)
{
    int i;
    int n = g_window_frames;
    uint64_t mean, p50, p95, mx;
    struct TorirsPerfCpuStats cpu;

    if( g_window_frames <= 0 )
        return;
    if( !g_window_csv )
        window_csv_open();
    if( !g_window_csv )
        return;

    for( i = 0; i < TORIRS_PERF_STAGE_COUNT; i++ )
    {
        if( !torirs_perf_stage_compiled_in(i) )
        {
            fprintf(g_window_csv, "window_not_compiled_in,%s,,,,,,,%d\n", g_stage_names[i], g_window_index);
            continue;
        }
        stage_stats_tail((enum TorirsPerfStage)i, n, &mean, &p50, &p95, &mx);
        fprintf(
            g_window_csv,
            "window_stage,%s,%llu,%llu,%llu,%llu,,,%d\n",
            g_stage_names[i],
            (unsigned long long)mean,
            (unsigned long long)p50,
            (unsigned long long)p95,
            (unsigned long long)mx,
            g_window_index);
    }
    main_thread_cpu_stats_tail(n, &cpu);
    fprintf(
        g_window_csv,
        "window_cpu,main_thread,%llu,%llu,%llu,%llu,,,%d\n",
        (unsigned long long)cpu.mean_ns,
        (unsigned long long)cpu.p50_ns,
        (unsigned long long)cpu.p95_ns,
        (unsigned long long)cpu.max_ns,
        g_window_index);
    fprintf(
        g_window_csv,
        "window_cpu_info,%s,,,,,,,%d\n",
        cpu.complete
            ? (cpu.cycle_normalized_estimate
                   ? "cycle_normalized_estimate"
                   : torirs_perf_cpu_direct_distribution_name())
            : "incomplete",
        g_window_index);
    fprintf(
        g_window_csv,
        "window_cpu_raw,main_thread_calibration_clock_total,,,,,%llu,%.6f,%d\n",
        (unsigned long long)cpu.raw_total_ns,
        n > 0 ? (double)cpu.raw_total_ns / (double)n : 0.0,
        g_window_index);
    for( i = 0; i < TORIRS_PERF_CTR_COUNT; i++ )
    {
        int64_t total;
        double per;
        char const* kind;
        if( !torirs_perf_ctr_compiled_in(i) )
        {
            fprintf(g_window_csv, "window_not_compiled_in,%s,,,,,,,%d\n", g_ctr_names[i], g_window_index);
            continue;
        }
        ctr_window((enum TorirsPerfCounter)i, n, &total, &per);
        if( total == 0 && per == 0.0 )
            continue;
        kind = ctr_is_gauge((enum TorirsPerfCounter)i) ? "window_gauge" : "window_counter";
        fprintf(
            g_window_csv,
            "%s,%s,,,,,%lld,%.6f,%d\n",
            kind,
            g_ctr_names[i],
            (long long)total,
            per,
            g_window_index);
    }
    fflush(g_window_csv);

    /* Brief stderr slope line for interactive runs. */
    stage_stats_tail(TORIRS_PERF_STAGE_FRAME, n, &mean, &p50, &p95, &mx);
    TORIRS_REPORT("torirs_perf: window=%d frame_p95=%.2fms\n",
        g_window_index,
        (double)p95 / 1e6);

    g_window_index++;
}

void
TorirsPerf_Init(int enabled)
{
    char const* env;
    char const* csv;
    char const* win;
    int i;

    memset(&g_cur, 0, sizeof(g_cur));
    memset(g_stage_begin_ns, 0, sizeof(g_stage_begin_ns));
    memset(g_stage_depth, 0, sizeof(g_stage_depth));
    g_frame_cpu_begin_ns = 0;
    g_frame_cpu_begin_valid = 0;
    g_frame_cpu_cycle_begin = 0;
    g_frame_cpu_cycle_begin_valid = 0;
    g_cpu_pending_ring_index = -1;
    g_cpu_pending_begin_ns = 0;
    g_cpu_pending_begin_valid = 0;
    g_cpu_pending_cycle_begin = 0;
    g_cpu_pending_cycle_begin_valid = 0;
    g_ring_count = 0;
    g_ring_head = 0;
    g_total_frames = 0;
    g_frames_over_budget = 0;
    g_csv_path[0] = '\0';
    g_window_index = 0;
    g_window_csv = NULL;
    g_window_csv_header_written = 0;
    g_window_flush_pending = 0;
    g_window_frames = TORIRS_PERF_WINDOW_DEFAULT;
    for( i = 0; i < TORIRS_PERF_GAUGE_SITE_COUNT; i++ )
        g_gauge_sample_due[i] = 1;
    torirs_perf_cpu_cycle_clock_init();

    /* Telemetry's perf source (alias TORIRS_PERF). */
    (void)env;
    if( enabled || TORI_TELEM_ON(PERF) )
        g_torirs_perf_enabled = 1;
    else
        g_torirs_perf_enabled = 0;

    /* Sized only once perf is known to be on.  Init is idempotent, so an
     * already-allocated ring is reset in place rather than reallocated. */
    if( g_torirs_perf_enabled )
    {
        if( !g_ring )
        {
            g_ring = ToriMem_Calloc(ToriMem_Process(), TORIRS_PERF_RING, sizeof(*g_ring));
        }
        else
            memset(g_ring, 0, TORIRS_PERF_RING * sizeof(*g_ring));
    }
    else if( g_ring )
    {
        ToriMem_Free(ToriMem_Process(), g_ring);
        g_ring = NULL;
    }

    csv = getenv("TORIRS_PERF_CSV");
    if( csv && csv[0] )
    {
        size_t n = strlen(csv);
        if( n >= sizeof(g_csv_path) )
            n = sizeof(g_csv_path) - 1;
        memcpy(g_csv_path, csv, n);
        g_csv_path[n] = '\0';
    }

    win = getenv("TORIRS_PERF_WINDOW");
    if( win && win[0] )
    {
        int v = atoi(win);
        if( v > 0 )
        {
            if( v > TORIRS_PERF_RING )
                v = TORIRS_PERF_RING;
            g_window_frames = v;
        }
    }

    if( g_torirs_perf_enabled )
        TORIRS_REPORT("torirs_perf: enabled (ring=%d window=%d budget=20ms cpu_clock=%s)%s%s\n",
            TORIRS_PERF_RING,
            g_window_frames,
            torirs_perf_main_thread_cpu_clock_name(),
            g_csv_path[0] ? " csv=" : "",
            g_csv_path[0] ? g_csv_path : "");
}

void
TorirsPerf_Shutdown(void)
{
    if( g_torirs_perf_enabled )
        TorirsPerf_Report();
    if( g_window_csv )
    {
        fclose(g_window_csv);
        g_window_csv = NULL;
    }
    ToriMem_Free(ToriMem_Process(), g_ring);
    g_ring = NULL;
    g_ring_count = 0;
    g_ring_head = 0;
    g_torirs_perf_enabled = 0;
}

void
TorirsPerf_FrameBegin(void)
{
    uint64_t cpu_now_ns = 0;
    uint64_t cpu_cycle_now = 0;
    int cpu_now_valid;
    int cpu_cycle_now_valid;

    assert(g_torirs_perf_enabled);
    cpu_now_valid = torirs_perf_main_thread_cpu_now_ns(&cpu_now_ns);
    cpu_cycle_now_valid =
        torirs_perf_main_thread_cpu_cycles_now(&cpu_cycle_now);
    main_thread_cpu_finalize_pending(
        cpu_now_ns, cpu_now_valid, cpu_cycle_now, cpu_cycle_now_valid);

    /* A completed window must wait for the next CPU sample so its final frame
     * is not emitted with a provisional zero. Keep window reporting outside
     * the following frame's CPU interval. */
    if( g_window_flush_pending )
    {
        window_flush();
        g_window_flush_pending = 0;
        cpu_now_valid = torirs_perf_main_thread_cpu_now_ns(&cpu_now_ns);
        cpu_cycle_now_valid =
            torirs_perf_main_thread_cpu_cycles_now(&cpu_cycle_now);
    }

    memset(&g_cur, 0, sizeof(g_cur));
    memset(g_stage_depth, 0, sizeof(g_stage_depth));
    /* Durations measured after the previous frame's timer closed (the pacing
     * wait) land in this frame's bucket rather than being memset away. */
    memcpy(g_cur.stage_ns, g_stage_carry_ns, sizeof(g_stage_carry_ns));
    memset(g_stage_carry_ns, 0, sizeof(g_stage_carry_ns));
    g_frame_cpu_begin_ns = cpu_now_ns;
    g_frame_cpu_begin_valid = cpu_now_valid;
    g_frame_cpu_cycle_begin = cpu_cycle_now;
    g_frame_cpu_cycle_begin_valid = cpu_cycle_now_valid;
    g_frame_begin_ns = torirs_perf_now_ns();
    TorirsPerf_StageBegin(TORIRS_PERF_STAGE_FRAME);
}

void
TorirsPerf_FrameEnd(void)
{
    int i;
    int ring_index;
#if defined(_WIN32)
    uint64_t cpu_cycle_now = 0;
    int cpu_cycle_now_valid;
#else
    uint64_t cpu_now_ns = 0;
    int cpu_now_valid;
#endif
    assert(g_torirs_perf_enabled);

    if( g_stage_depth[TORIRS_PERF_STAGE_FRAME] > 0 )
        TorirsPerf_StageEnd(TORIRS_PERF_STAGE_FRAME);

    g_cur.total_ns = torirs_perf_now_ns() - g_frame_begin_ns;
    if( g_cur.stage_ns[TORIRS_PERF_STAGE_FRAME] == 0 )
        g_cur.stage_ns[TORIRS_PERF_STAGE_FRAME] = g_cur.total_ns;

    ring_index = g_ring_head;
    g_ring[ring_index] = g_cur;
#if defined(_WIN32)
    /* GetThreadTimes may not post a short burst until the thread is switched
     * out. Keep its delayed interval as a cycle-to-time calibration, but end
     * the actual work interval here so pacing and loop bookkeeping are not
     * charged to the frame. */
    cpu_cycle_now_valid =
        torirs_perf_main_thread_cpu_cycles_now(&cpu_cycle_now);
    if( g_frame_cpu_cycle_begin_valid && cpu_cycle_now_valid &&
        cpu_cycle_now >= g_frame_cpu_cycle_begin )
    {
        g_ring[ring_index].main_thread_cpu_cycles =
            cpu_cycle_now - g_frame_cpu_cycle_begin;
        g_ring[ring_index].main_thread_cpu_cycles_valid = 1;
    }
#else
    cpu_now_valid = torirs_perf_main_thread_cpu_now_ns(&cpu_now_ns);
    if( g_frame_cpu_begin_valid && cpu_now_valid &&
        cpu_now_ns >= g_frame_cpu_begin_ns )
    {
        g_ring[ring_index].main_thread_cpu_ns =
            cpu_now_ns - g_frame_cpu_begin_ns;
        g_ring[ring_index].main_thread_cpu_ns_valid = 1;
    }
#endif
    g_ring_head = (g_ring_head + 1) % TORIRS_PERF_RING;
    if( g_ring_count < TORIRS_PERF_RING )
        g_ring_count++;
    g_total_frames++;
    g_cpu_pending_ring_index = ring_index;
    g_cpu_pending_begin_ns = g_frame_cpu_begin_ns;
    g_cpu_pending_begin_valid = g_frame_cpu_begin_valid;
    g_cpu_pending_cycle_begin = g_frame_cpu_cycle_begin;
    g_cpu_pending_cycle_begin_valid = g_frame_cpu_cycle_begin_valid;
#if !defined(_WIN32)
    /* Precise thread clocks close at FrameEnd and need no delayed sample. */
    g_cpu_pending_ring_index = -1;
    g_cpu_pending_begin_valid = 0;
    g_cpu_pending_cycle_begin_valid = 0;
#endif
    if( g_cur.total_ns > TORIRS_PERF_BUDGET_NS )
        g_frames_over_budget++;

    for( i = 0; i < TORIRS_PERF_STAGE_COUNT; i++ )
        g_stage_depth[i] = 0;

    if( g_window_frames > 0 && g_csv_path[0] &&
        (g_total_frames % (uint64_t)g_window_frames) == 0 )
        g_window_flush_pending = 1;

    /*
     * Arm the next gauge sample. g_total_frames now counts completed frames, so
     * the frame about to start has index g_total_frames and is the last one of
     * its window when (index + 1) % window == 0 — sampling there puts a fresh
     * value in front of the flush. The 64-frame fallback keeps the exit report
     * (and a run with no window CSV) from quoting a stale gauge.
     */
    if( (g_window_frames > 0 &&
         ((g_total_frames + 1) % (uint64_t)g_window_frames) == 0) ||
        (g_total_frames % TORIRS_PERF_GAUGE_FALLBACK_FRAMES) == 0 )
    {
        int i;
        for( i = 0; i < TORIRS_PERF_GAUGE_SITE_COUNT; i++ )
            g_gauge_sample_due[i] = 1;
    }
}

int
TorirsPerf_GaugeSampleDue(enum TorirsPerfGaugeSite site)
{
    assert(site >= 0);
    assert(site < TORIRS_PERF_GAUGE_SITE_COUNT);
    if( !g_torirs_perf_enabled )
        return 0;
    if( !g_gauge_sample_due[site] )
        return 0;
    /* Consume: a frame that runs no logic tick leaves the arm set for the next
     * one rather than skipping the window's sample entirely. */
    g_gauge_sample_due[site] = 0;
    return 1;
}

void
TorirsPerf_StageBegin(enum TorirsPerfStage stage)
{
    assert(stage >= 0 && stage < TORIRS_PERF_STAGE_COUNT);
    if( !g_torirs_perf_enabled )
        return;
    g_stage_depth[stage]++;
    if( g_stage_depth[stage] == 1 )
        g_stage_begin_ns[stage] = torirs_perf_now_ns();
}

void
TorirsPerf_StageCarry(enum TorirsPerfStage stage, uint64_t ns)
{
    assert(stage >= 0 && stage < TORIRS_PERF_STAGE_COUNT);
    if( !g_torirs_perf_enabled )
        return;
    g_stage_carry_ns[stage] += ns;
}

void
TorirsPerf_StageEnd(enum TorirsPerfStage stage)
{
    assert(stage >= 0 && stage < TORIRS_PERF_STAGE_COUNT);
    if( !g_torirs_perf_enabled )
        return;
    if( g_stage_depth[stage] <= 0 )
        return;
    g_stage_depth[stage]--;
    if( g_stage_depth[stage] == 0 )
        g_cur.stage_ns[stage] += torirs_perf_now_ns() - g_stage_begin_ns[stage];
}

void
TorirsPerf_Count(enum TorirsPerfCounter counter, int64_t n)
{
    assert(counter >= 0 && counter < TORIRS_PERF_CTR_COUNT);
    if( !g_torirs_perf_enabled )
        return;
    g_cur.counters[counter] += n;
}

void
TorirsPerf_CountSet(enum TorirsPerfCounter counter, int64_t n)
{
    assert(counter >= 0 && counter < TORIRS_PERF_CTR_COUNT);
    if( !g_torirs_perf_enabled )
        return;
    g_cur.counters[counter] = n;
}

void
TorirsPerf_Report(void)
{
    int i;
    uint64_t mean, p50, p95, mx;
    uint64_t frame_mean, frame_p50, frame_p95, frame_max;
    double fps;
    FILE* csv = NULL;
    uint64_t attributed = 0;
    uint64_t cpu_now_ns = 0;
    uint64_t cpu_cycle_now = 0;
    int cpu_now_valid;
    int cpu_cycle_now_valid;
    struct TorirsPerfCpuStats cpu;

    cpu_now_valid = torirs_perf_main_thread_cpu_now_ns(&cpu_now_ns);
    cpu_cycle_now_valid =
        torirs_perf_main_thread_cpu_cycles_now(&cpu_cycle_now);
    main_thread_cpu_finalize_pending(
        cpu_now_ns, cpu_now_valid, cpu_cycle_now, cpu_cycle_now_valid);

    if( g_ring_count <= 0 )
    {
        TORIRS_REPORT("torirs_perf: no frames captured\n");
        return;
    }

    /* Flush a completed window after finalizing its last CPU sample. */
    if( g_window_flush_pending )
    {
        window_flush();
        g_window_flush_pending = 0;
    }

    /* Flush a partial final window so long runs still leave a last sample. */
    if( g_window_frames > 0 && g_csv_path[0] &&
        (g_total_frames % (uint64_t)g_window_frames) != 0 && g_total_frames > 0 )
    {
        int saved = g_window_frames;
        int rem = (int)(g_total_frames % (uint64_t)g_window_frames);
        if( rem > 0 )
        {
            g_window_frames = rem;
            window_flush();
            g_window_frames = saved;
        }
    }

    stage_stats(TORIRS_PERF_STAGE_FRAME, &frame_mean, &frame_p50, &frame_p95,
                &frame_max);
    fps = frame_mean > 0 ? 1e9 / (double)frame_mean : 0.0;

    TORIRS_REPORT("\n=== torirs_perf report ===\n");
    TORIRS_REPORT("frames=%llu ring=%d over_20ms=%llu (%.1f%%) eff_fps=%.1f\n",
            (unsigned long long)g_total_frames, g_ring_count,
            (unsigned long long)g_frames_over_budget,
            g_total_frames
                ? 100.0 * (double)g_frames_over_budget / (double)g_total_frames
                : 0.0,
            fps);
    TORIRS_REPORT("frame_ns mean=%llu p50=%llu p95=%llu max=%llu  (budget=20000000)\n",
            (unsigned long long)frame_mean, (unsigned long long)frame_p50,
            (unsigned long long)frame_p95, (unsigned long long)frame_max);

    main_thread_cpu_stats(&cpu);
    TORIRS_REPORT("main_thread_cpu_ns mean=%llu p50=%llu p95=%llu max=%llu  "
        "(clock=%s distribution=%s raw_total=%llu)\n",
        (unsigned long long)cpu.mean_ns,
        (unsigned long long)cpu.p50_ns,
        (unsigned long long)cpu.p95_ns,
        (unsigned long long)cpu.max_ns,
        torirs_perf_main_thread_cpu_clock_name(),
        cpu.cycle_normalized_estimate ? "cycle_normalized_estimate"
                                      : torirs_perf_cpu_direct_distribution_name(),
        (unsigned long long)cpu.raw_total_ns);

    TORIRS_REPORT("\n%-12s %10s %10s %10s %10s\n", "stage", "mean_ns", "p50_ns",
            "p95_ns", "max_ns");
    for( i = 1; i < TORIRS_PERF_STAGE_COUNT; i++ )
    {
        if( !torirs_perf_stage_compiled_in(i) )
        {
            TORIRS_REPORT("%-12s %s\n", g_stage_names[i], CS2VM2_PROFILING_NOT_COMPILED_IN);
            continue;
        }
        stage_stats((enum TorirsPerfStage)i, &mean, &p50, &p95, &mx);
        attributed += mean;
        TORIRS_REPORT("%-12s %10llu %10llu %10llu %10llu\n", g_stage_names[i],
                (unsigned long long)mean, (unsigned long long)p50,
                (unsigned long long)p95, (unsigned long long)mx);
    }
    TORIRS_REPORT("%-12s %10lld  (frame_mean - attributed stages)\n",
            "residual", (long long)((int64_t)frame_mean - (int64_t)attributed));

    TORIRS_REPORT("\n%-32s %12s %12s\n", "counter", "total", "per_frame");
    for( i = 0; i < TORIRS_PERF_CTR_COUNT; i++ )
    {
        int64_t total;
        double per;
        if( !torirs_perf_ctr_compiled_in(i) )
        {
            TORIRS_REPORT("%-32s %s\n", g_ctr_names[i], CS2VM2_PROFILING_NOT_COMPILED_IN);
            continue;
        }
        ctr_totals((enum TorirsPerfCounter)i, &total, &per);
        if( total == 0 )
            continue;
        TORIRS_REPORT("%-32s %12lld %12.2f\n", g_ctr_names[i],
                (long long)total, per);
    }

    if( g_csv_path[0] )
    {
        csv = fopen(g_csv_path, "w");
        if( !csv )
        {
            TORIRS_ERR("torirs_perf: failed to open csv %s\n", g_csv_path);
        }
        else
        {
            fprintf(csv, "kind,name,mean_ns,p50_ns,p95_ns,max_ns,total,per_frame\n");
            fprintf(csv, "meta,total_frames,,,,,%llu,\n",
                    (unsigned long long)g_total_frames);
            fprintf(csv, "meta,frames_over_20ms,,,,,%llu,\n",
                    (unsigned long long)g_frames_over_budget);
            fprintf(csv, "meta,eff_fps,,,,,%.3f,\n", fps);
            for( i = 0; i < TORIRS_PERF_STAGE_COUNT; i++ )
            {
                if( !torirs_perf_stage_compiled_in(i) )
                {
                    fprintf(csv, "not_compiled_in,%s,,,,,,\n", g_stage_names[i]);
                    continue;
                }
                stage_stats((enum TorirsPerfStage)i, &mean, &p50, &p95, &mx);
                fprintf(csv, "stage,%s,%llu,%llu,%llu,%llu,,\n", g_stage_names[i],
                        (unsigned long long)mean, (unsigned long long)p50,
                        (unsigned long long)p95, (unsigned long long)mx);
            }
            main_thread_cpu_stats(&cpu);
            fprintf(
                csv,
                "cpu,main_thread,%llu,%llu,%llu,%llu,,\n",
                (unsigned long long)cpu.mean_ns,
                (unsigned long long)cpu.p50_ns,
                (unsigned long long)cpu.p95_ns,
                (unsigned long long)cpu.max_ns);
            fprintf(
                csv,
                "cpu_info,%s,,,,,,\n",
                cpu.complete
                    ? (cpu.cycle_normalized_estimate
                           ? "cycle_normalized_estimate"
                           : torirs_perf_cpu_direct_distribution_name())
                    : "incomplete");
            fprintf(
                csv,
                "cpu_raw,main_thread_calibration_clock_total,,,,,%llu,%.6f\n",
                (unsigned long long)cpu.raw_total_ns,
                g_ring_count > 0
                    ? (double)cpu.raw_total_ns / (double)g_ring_count
                    : 0.0);
            for( i = 0; i < TORIRS_PERF_CTR_COUNT; i++ )
            {
                int64_t total;
                double per;
                if( !torirs_perf_ctr_compiled_in(i) )
                {
                    fprintf(csv, "not_compiled_in,%s,,,,,,\n", g_ctr_names[i]);
                    continue;
                }
                ctr_totals((enum TorirsPerfCounter)i, &total, &per);
                fprintf(csv, "counter,%s,,,,,%lld,%.6f\n", g_ctr_names[i],
                        (long long)total, per);
            }
            fclose(csv);
            TORIRS_REPORT("\ntorirs_perf: wrote %s\n", g_csv_path);
        }
    }
    TORIRS_REPORT("=== end torirs_perf ===\n\n");
}

#endif /* TORIRS_PERF_DISABLE */

#if defined(TORIRS_MEMCPY_PROFILE)
/* @see perf/memcpy_profile.h. Profiling build only. */
#include "perf/memcpy_profile.h"
#include <dlfcn.h>

#define MEMCPY_PROFILE_SLOTS 4096u
static struct
{
    uintptr_t site;
    uint64_t calls;
    uint64_t bytes;
} g_memcpy_sites[MEMCPY_PROFILE_SLOTS];
static uint64_t g_memcpy_dropped;

static void
memcpy_profile_note(uintptr_t site, size_t n)
{
    uint32_t h = (uint32_t)((site >> 1) * 2654435761u) & (MEMCPY_PROFILE_SLOTS - 1u);
    for( uint32_t probe = 0; probe < 32u; probe++, h = (h + 1u) & (MEMCPY_PROFILE_SLOTS - 1u) )
    {
        uintptr_t expected = 0;
        uintptr_t const at = __atomic_load_n(&g_memcpy_sites[h].site, __ATOMIC_RELAXED);
        if( at == site ||
            (at == 0 && (__atomic_compare_exchange_n(&g_memcpy_sites[h].site, &expected, site, 0,
                             __ATOMIC_RELAXED, __ATOMIC_RELAXED) ||
                         expected == site)) )
        {
            __atomic_fetch_add(&g_memcpy_sites[h].calls, 1u, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_memcpy_sites[h].bytes, (uint64_t)n, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_memcpy_dropped, 1u, __ATOMIC_RELAXED);
}

/* The compiler calls memcpy itself and, on 32-bit ARM, the EABI helpers
 * (__aeabi_memcpy8 for 8-aligned copies, 4, and the unaligned one), which the
 * toolchain's builtins library supplies as a bare tail branch to memcpy -- a
 * local symbol --wrap cannot reach. Defining them here keeps that library's
 * copies out of the link, and records the caller as the helper's own return
 * address. Every one then copies through the real memcpy (-Wl,--wrap=memcpy
 * makes __real_memcpy name it), never through a call the compiler could turn
 * back into a helper. */
void* __real_memcpy(void* dst, void const* src, size_t n);

void*
__wrap_memcpy(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    return __real_memcpy(dst, src, n);
}
#if defined(__arm__)
void
__aeabi_memcpy(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    __real_memcpy(dst, src, n);
}
void
__aeabi_memcpy4(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    __real_memcpy(dst, src, n);
}
void
__aeabi_memcpy8(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    __real_memcpy(dst, src, n);
}
#endif

void
MemcpyProfile_Frame(void)
{
    static unsigned frames;
    if( ++frames < 600u )
        return;
    frames = 0;
    uint64_t total_calls = 0;
    uint64_t total_bytes = 0;
    int top[24];
    int top_count = 0;
    for( uint32_t i = 0; i < MEMCPY_PROFILE_SLOTS; i++ )
    {
        if( !g_memcpy_sites[i].site )
            continue;
        total_calls += g_memcpy_sites[i].calls;
        total_bytes += g_memcpy_sites[i].bytes;
        /* Insertion into the top list, heaviest bytes first. */
        int at = top_count < 24 ? top_count++ : 24;
        while( at > 0 && g_memcpy_sites[top[at - 1]].bytes < g_memcpy_sites[i].bytes )
        {
            if( at < 24 )
                top[at] = top[at - 1];
            at--;
        }
        if( at < 24 )
            top[at] = (int)i;
    }
    TORIRS_REPORT("memcpy_profile: frames=600 calls=%llu bytes=%llu dropped=%llu\n",
        (unsigned long long)total_calls, (unsigned long long)total_bytes,
        (unsigned long long)g_memcpy_dropped);
    for( int k = 0; k < top_count; k++ )
    {
        Dl_info info;
        uintptr_t const site = g_memcpy_sites[top[k]].site;
        uintptr_t base = 0;
        char const* lib = "?";
        if( dladdr((void*)site, &info) && info.dli_fbase )
        {
            base = (uintptr_t)info.dli_fbase;
            lib = info.dli_fname ? info.dli_fname : "?";
            char const* slash = strrchr(lib, '/');
            if( slash )
                lib = slash + 1;
        }
        TORIRS_REPORT("memcpy_profile: site %s+0x%lx calls=%llu bytes=%llu\n", lib,
            (unsigned long)(site - base), (unsigned long long)g_memcpy_sites[top[k]].calls,
            (unsigned long long)g_memcpy_sites[top[k]].bytes);
    }
    memset(g_memcpy_sites, 0, sizeof(g_memcpy_sites));
    g_memcpy_dropped = 0;
}
#endif

#if defined(TORIRS_HELPER_PROFILE)
/* @see perf/memcpy_profile.h. Profiling build only. Nothing here may divide
 * or call strcmp: the helpers this counts call HelperProfile_Note. */
#include "perf/memcpy_profile.h"
#include <dlfcn.h>

enum
{
    HELPER_PROFILE_KINDS = 8,
    HELPER_PROFILE_SLOTS = 4096,
    HELPER_PROFILE_TOP = 40,
};
static char const* const g_helper_names[HELPER_PROFILE_KINDS] = {
    "uidiv", "idiv", "uidivmod", "idivmod", "uldivmod", "ldivmod", "strcmp", "strncmp",
};
static struct
{
    uintptr_t site;
    uint32_t kind;
    uint64_t calls;
} g_helper_sites[HELPER_PROFILE_SLOTS];
static uint64_t g_helper_dropped;

void HelperProfile_Note(uintptr_t site, uint32_t kind);

void
HelperProfile_Note(uintptr_t site, uint32_t kind)
{
    /* The site and the kind together: one call site can reach two helpers. */
    uintptr_t const key = site ^ ((uintptr_t)kind << 28);
    uint32_t h = (uint32_t)((key >> 1) * 2654435761u) & (HELPER_PROFILE_SLOTS - 1u);
    for( uint32_t probe = 0; probe < 32u; probe++, h = (h + 1u) & (HELPER_PROFILE_SLOTS - 1u) )
    {
        uintptr_t expected = 0;
        uintptr_t const at = __atomic_load_n(&g_helper_sites[h].site, __ATOMIC_RELAXED);
        if( (at == site && g_helper_sites[h].kind == kind) ||
            (at == 0 && __atomic_compare_exchange_n(&g_helper_sites[h].site, &expected, site, 0,
                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) )
        {
            g_helper_sites[h].kind = kind;
            __atomic_fetch_add(&g_helper_sites[h].calls, 1u, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_helper_dropped, 1u, __ATOMIC_RELAXED);
}

void
HelperProfile_Frame(void)
{
    static unsigned frames;
    uint64_t per_kind[HELPER_PROFILE_KINDS] = { 0 };
    int top[HELPER_PROFILE_TOP];
    int top_count = 0;

    if( ++frames < 600u )
        return;
    frames = 0;
    for( uint32_t i = 0; i < HELPER_PROFILE_SLOTS; i++ )
    {
        int at;
        if( !g_helper_sites[i].site || g_helper_sites[i].kind >= HELPER_PROFILE_KINDS )
            continue;
        per_kind[g_helper_sites[i].kind] += g_helper_sites[i].calls;
        at = top_count < HELPER_PROFILE_TOP ? top_count++ : HELPER_PROFILE_TOP;
        while( at > 0 && g_helper_sites[top[at - 1]].calls < g_helper_sites[i].calls )
        {
            if( at < HELPER_PROFILE_TOP )
                top[at] = top[at - 1];
            at--;
        }
        if( at < HELPER_PROFILE_TOP )
            top[at] = (int)i;
    }
    /* Totals for the 600 frames; the reader divides. */
    TORIRS_REPORT("helper_profile: frames=600 dropped=%llu\n", (unsigned long long)g_helper_dropped);
    for( int k = 0; k < HELPER_PROFILE_KINDS; k++ )
        TORIRS_REPORT("helper_profile: kind %s calls=%llu\n", g_helper_names[k],
            (unsigned long long)per_kind[k]);
    for( int k = 0; k < top_count; k++ )
    {
        Dl_info info;
        uintptr_t const site = g_helper_sites[top[k]].site;
        uintptr_t base = 0;
        if( dladdr((void*)site, &info) && info.dli_fbase )
            base = (uintptr_t)info.dli_fbase;
        TORIRS_REPORT("helper_profile: site +0x%lx %s calls=%llu\n", (unsigned long)(site - base),
            g_helper_names[g_helper_sites[top[k]].kind],
            (unsigned long long)g_helper_sites[top[k]].calls);
    }
    memset(g_helper_sites, 0, sizeof(g_helper_sites));
    g_helper_dropped = 0;
}
#endif
