/*
 * The dual-core lane, renderer-independent. See the header for the shape of
 * a frame; the GLES2 and GLES3 adapters are
 * platform_androidarmv7_renderer_opengles{2,3}_dualcore.c.
 *
 * Until 2026-12-03 this was the GLES2 lane's own file
 * (platform_androidarmv7_renderer_opengles2_dualcore.c); the measurements
 * quoted below (kr4..kr13) were all taken there, on the GLES2 renderers.
 */
#include "platform/platform_androidarmv7_renderer_dualcore.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "platform/platform_window.h"
#include "platform/platform_androidarmv7_renderer_opengles2_dualcore_stage.h"
#include "render/torirs_frame.h"
#include "render/torirs_pick.h"

#include "toridraw.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <ucontext.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The debug line's cadence, in frames: the swap report's (300) so the two
 * can be read side by side in logcat. */
#define DUALCORE_DEBUG_PERIOD 300u

/* Empty polls of a counter before the wait starts yielding the core. On two
 * cores the other thread is on the other one, so waiting costs it nothing;
 * yielding is for the case where it is not (a hot-plugged core, a pin the
 * kernel overrode). Each poll parks in `wfe` until the publisher's `sev` or
 * an interrupt, so in a genuine wait this many polls is milliseconds, not
 * microseconds: the yield is a starvation escape, never the ordinary stall.
 * (At 4096 cheap spins the draw reached sched_yield inside every ordinary
 * stall and spent 0.8 ms/frame in the kernel doing it, kr7; the worker's
 * 65536 reached it too and cost 1.7 ms/frame of kernel lock contention that
 * also slowed the draw, kr10.) */
#define DUALCORE_SPINS_BEFORE_YIELD 4096u

/* The worker's stack: 16 MB, the size class of a main thread rather than of
 * a helper. See the note at the create. */
#define DUALCORE_WORKER_STACK_BYTES (16u * 1024u * 1024u)

/* The worker's poll of the feed: it is waiting on the draw's translation of
 * the next command, which is microseconds away unless the draw is inside a
 * long GL call. Same `wfe` poll and same reasoning as above. */
#define DUALCORE_FEED_SPINS_BEFORE_YIELD 4096u

/* How far ahead of dispatch the draw translates inside a world pass, in
 * commands; 0 is the whole pass, which is the default. The lead that
 * matters is in TIME, not slots: a tile whose stage the worker already did
 * costs the draw ~3 us, so 16 slots of tiles is ~50 us of lead, less than
 * one big model's stage (200+ us). Measured in-launch, arms alternating
 * every 300 frames (TORIRS_GLES2_DUALCORE_LOOKAHEAD_AB=0,128, kr13): whole
 * pass 15.27 ms/frame draw CPU and 6.55 worker against 15.48 and 7.05 at
 * 128, over eight alternations; the earlier verdict the other way (kr10)
 * was two launches compared, and a launch varies by more than that. The
 * whole pass costs the draw nothing it did not already pay -- the same
 * translation, before the dispatch instead of interleaved with it -- and
 * the stall that remains (§ draw-stall) is the worker's time through the
 * big models at the end of the pass, which no lookahead changes.
 * TORIRS_GLES2_DUALCORE_LOOKAHEAD overrides. */
#define DUALCORE_LOOKAHEAD_DEFAULT 0u

/* The debug line's model classes: below this many faces a model is "small". */
#define DUALCORE_SMALL_FACES 64

/*
 * A KERNEL KNOB THIS LANE ALTERNATES. `target` is an int a kernel reads --
 * one of toridraw's -- and `arms` the two values to put in it on alternate
 * debug periods, so both arms are measured in the same scene of the same
 * launch. Nothing else has produced a trustworthy kernel comparison on this
 * phone: two launches of one binary differ by more than a millisecond.
 *
 * A new kernel experiment is one row in the table below. The lane's own
 * knobs (lookahead, lead) stay separate because they are lane state rather
 * than a kernel's, and because they are unsigned counts, not tri-state ints.
 */
struct DualCore_KernelKnob
{
    char const* env;   /* <P>_<X>_AB=a,b, or =1 for 0,1; this is "_<X>_AB" */
    char const* label; /* what the debug line calls it */
    int* target;
    int max; /* arms above this are refused; 0 = unbounded */
    int arms[2];
    bool armed;
};

#define DUALCORE_KERNEL_KNOBS 3

struct ToriPlatformAndroid_Renderer_DualCore
{
    /* The renderer's side (see the Ops), its core handle and what its
     * install_source is given back. */
    const struct ToriPlatformAndroid_Renderer_DualCore_Ops* ops;
    void* renderer;
    void* adapter;
    /* "<name>-dualcore", for every line this lane writes. */
    char tag[24];

    /* The scratch view of the renderer's scene, and which scene it views. */
    struct ToriDraw_Scene* view;
    const struct ToriDraw_Scene* view_of;

    struct GLES2DualCoreStageArena arena;
    struct GLES2DualCoreStageContext context;

    /* --- the dispatch cursor (draw thread only) --------------------------- */
    /* Inside a world pass the draw translates into the arena's feed and
     * dispatches from it: entries below `dispatched` have been; entries from
     * there to the feed's count are translated and waiting. Outside a pass
     * (and after an overflow) commands go through `local`, one at a time. */
    uint32_t dispatched;
    struct ToriRS_RenderCommand local;
    /* The bus has nothing more this frame. */
    bool bus_done;
    /* Between a dispatched BEGIN_3D and the translation of its END_3D: the
     * only stretch the draw runs ahead in. */
    bool in_pass;
    /* The feed overflowed this frame; nothing more is published. */
    bool feed_full;

    /* --- the thread ------------------------------------------------------- */
    pthread_t thread;
    bool thread_started;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    pthread_cond_t done;
    /* Guarded by `lock`: the frame the draw handed over (bumped to hand one
     * over), the frame the worker last finished, and the stop request. */
    uint32_t handed_serial;
    uint32_t finished_serial;
    bool quit;

    /* --- per-frame consumer state (draw thread only) ---------------------- */
    /* The stage source is installed for this frame. */
    bool armed;
    /* The worker was woken for this frame (at the first BEGIN_3D). */
    bool kicked;
    /* DRAW_MODEL commands taken so far this frame: the next result index. */
    uint32_t take_index;

    /* --- configuration ---------------------------------------------------- */
    bool enabled;
    /* main's per-frame word (SetHold): draw inline, the worker asleep. */
    bool hold;
    /* <P>_HOLD: whether `hold` is honoured (default yes). */
    bool hold_honoured;
    uint64_t frames_held;
    uint32_t warmup_frames;
    uint32_t lead;
    uint32_t lookahead;
    int pin;
    bool debug;

    /* --- statistics --------------------------------------------------------- */
    uint64_t frames;
    uint64_t frames_dual;
    /* Frames that carried a world pass and ran it INLINE: the warm-up is
     * counted in these, not in frames. A title screen draws no model, so
     * counting it would start the worker on the first frame that ever
     * projects -- exactly when the kernels' lazily resolved statics are
     * being written by the draw thread. */
    uint64_t world_frames_inline;
    uint64_t models_taken;
    uint64_t models_inline;
    /* Models the draw claimed and staged itself because the worker had not
     * reached them (the balance working), counted on the draw thread ... */
    uint64_t models_claimed_by_draw;
    /* ... and the placeholders the worker published for them, on the worker. */
    uint64_t models_stage_draw_seen;
    uint64_t stalls;
    uint64_t stall_spins;
    /* The stalls split by what the draw was waiting on (debug line only):
     * a ground tile, a model under DUALCORE_SMALL_FACES faces, or a
     * larger one -- which says whether the worker loses its lead on the
     * tile runs or on the big models. */
    uint64_t stalls_by_class[3];
    uint64_t stall_spins_by_class[3];
    /* Wall time the draw spent inside stalls, and the worker inside feed
     * waits (debug line only; both are clock_gettime syscalls on this
     * kernel, so only paid when the line is on). A poll count says nothing
     * about time once a poll parks in `wfe`: this is what does. */
    uint64_t stall_ns_window;
    uint64_t feed_wait_ns_window;
    /* Stalls by duration (<20 us, <50, <100, <200, <500, 500+) and by where
     * in the frame's take order they hit (slot <64, <256, <1024, 1024+):
     * whether the worker loses at the start, before any lead exists, or at
     * clusters of big models mid-pass. Debug line only. */
    uint64_t stall_ns_hist[6];
    uint64_t stall_slot_hist[4];
    /* Stalls of 200 us or more by the waited-on model's face count (<500,
     * <2000, 2000+): the first bucket is a wait the model cannot explain. */
    uint64_t stall_long_by_faces[3];
    /* BEGIN_3D commands seen: the world pass plus every model preview the
     * UI draws through its own pass. */
    uint64_t passes;
    /* The worker's lead over the draw in slots, sampled at every take
     * (debug line only): <=0, 1..7, 8..63, 64..511, 512+. */
    uint64_t lead_hist[5];
    uint64_t desyncs;
    /* Empty polls of the feed on the worker: the worker waiting on the
     * draw's translation. */
    uint64_t feed_waits;
    uint64_t feed_wait_spins;
    uint64_t worker_ns;
    uint64_t join_ns;
    uint64_t worker_ns_window;
    uint64_t join_ns_window;

    /* Per-thread CPU clocks read at each debug line: the draw's own and the
     * worker's, so the line carries CPU ms/frame for both without /proc. */
    clockid_t worker_cpu_clock;
    bool worker_cpu_clock_ok;
    uint64_t draw_cpu_ns_last;
    uint64_t worker_cpu_ns_last;

    /* TORIRS_GLES2_DUALCORE_LOOKAHEAD_AB=a,b / TORIRS_GLES2_DUALCORE_LEAD_AB=a,b:
     * alternate the knob between the two values every debug period, so the
     * two arms are measured in the same scene of the same launch (a launch
     * lands in a scene state that varies the draw by more than a
     * millisecond, kr12). */
    bool ab_lookahead;
    bool ab_lead;
    /* <P>_ENABLED_AB=1: the lane itself is the knob -- arm 0 stages on the
     * worker, arm 1 draws inline -- so dual against single is measured in the
     * same scene of the same launch, and pictured there too. */
    bool ab_enabled;
    uint64_t frames_ab_inline;
    uint32_t ab_lookahead_arms[2];
    uint32_t ab_lead_arms[2];
    struct DualCore_KernelKnob kernel_knobs[DUALCORE_KERNEL_KNOBS];
    unsigned ab_arm;

    /* Draw-private acquired result prefix; never written by the worker. */
    _Alignas(64) uint32_t acquired_ready;
    bool cache_acquires;
};

#if defined(TORIRS_PIPELINE_PMU)
#include "../../tools/perf/es2_pipeline_pmu.u.h"
#endif

#if defined(TORIRS_GPU_COUNTERS)
#include "../../tools/perf/es2_gpu_counters.u.h"
#endif

/* ---- crash breadcrumbs (TORIRS_GLES2_DUALCORE_DEBUG) --------------------------
 *
 * A fault on the worker with a corrupted program counter leaves the system's
 * unwinder nothing to work with. This handler prints what the stage was
 * doing (the crumb), the fault registers, and a frame-pointer walk from the
 * faulting context -- the chain is usually intact even when the pc is not,
 * since it is the last VALID function's frame the bad jump left behind. The
 * addresses are printed as module offsets for the symbolizer. Then the
 * default action is restored and the fault re-raised, so the tombstone is
 * still written. Installed whenever the worker starts.
 */
static pthread_t g_dualcore_worker_thread;
static int g_dualcore_worker_thread_set;
/* The live lane's tag: one renderer, so one lane, at a time. */
static char const* g_dualcore_tag = "dualcore";
static struct sigaction g_dualcore_previous_segv;

static void
dualcore_print_module_offset(char const* label, uintptr_t address)
{
    Dl_info info;
    if( address && dladdr((void*)address, &info) && info.dli_fname )
        fprintf(stderr, "%s: %s %#lx = %s+%#lx\n", g_dualcore_tag, label, (unsigned long)address,
            info.dli_fname, (unsigned long)(address - (uintptr_t)info.dli_fbase));
    else
        fprintf(stderr, "%s: %s %#lx = ?\n", g_dualcore_tag, label, (unsigned long)address);
}

static void
dualcore_segv_handler(int signal_number, siginfo_t* info, void* context)
{
    if( g_dualcore_worker_thread_set && pthread_equal(pthread_self(), g_dualcore_worker_thread) )
    {
        struct GLES2DualCoreStageCrumb const* crumb = &g_gles2_dualcore_stage_crumb;
        fprintf(stderr,
            "%s: WORKER FAULT signal %d addr %p; crumb step %d element %d kind %d "
            "model %p anim_frame %d slot %d\n",
            g_dualcore_tag, signal_number, info ? info->si_addr : NULL, crumb->step, crumb->element_id,
            crumb->model_kind, (void*)crumb->model, crumb->anim_frame, crumb->slot);
#if defined(__arm__)
        if( context )
        {
            ucontext_t* uc = (ucontext_t*)context;
            uintptr_t pc = uc->uc_mcontext.arm_pc;
            uintptr_t lr = uc->uc_mcontext.arm_lr;
            uintptr_t fp = uc->uc_mcontext.arm_fp;
            uintptr_t sp = uc->uc_mcontext.arm_sp;
            int depth;
            dualcore_print_module_offset("pc", pc);
            dualcore_print_module_offset("lr", lr);
            fprintf(stderr, "%s: sp %#lx fp %#lx\n", g_dualcore_tag, (unsigned long)sp, (unsigned long)fp);
            /* clang's ARM frame: [fp] = caller's fp, [fp+4] = return address.
             * Walk while the chain stays on this stack and moves upward. */
            for( depth = 0; depth < 24 && fp > sp && fp < sp + (64u * 1024u * 1024u) && (fp & 3u) == 0u;
                 depth++ )
            {
                uintptr_t next_fp = ((uintptr_t*)fp)[0];
                uintptr_t return_address = ((uintptr_t*)fp)[1];
                char label[16];
                snprintf(label, sizeof(label), "frame %d", depth);
                dualcore_print_module_offset(label, return_address);
                if( next_fp <= fp )
                    break;
                fp = next_fp;
            }
        }
#endif
        fflush(stderr);
    }
    /* Back to the default action for the re-raise: the tombstone. */
    sigaction(signal_number, &g_dualcore_previous_segv, NULL);
    raise(signal_number);
}

static void
dualcore_install_segv_handler(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = dualcore_segv_handler;
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, &g_dualcore_previous_segv);
}

static uint64_t
dualcore_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* `<P><suffix>`: the adapter's prefix (TORIRS_GLES2_DUALCORE) and a suffix
 * ("" for the switch itself, "_WARMUP", ...). */
static char const*
dualcore_env(const struct ToriPlatformAndroid_Renderer_DualCore* lane, char const* suffix)
{
    char name[96];
    int written;
    assert(lane);
    assert(suffix);
    written = snprintf(name, sizeof(name), "%s%s", lane->ops->env_prefix, suffix);
    assert(written > 0);
    assert((size_t)written < sizeof(name));
    (void)written;
    return getenv(name);
}

static long
dualcore_env_long(const struct ToriPlatformAndroid_Renderer_DualCore* lane, char const* suffix, long fallback)
{
    char const* value = dualcore_env(lane, suffix);
    if( !value || !value[0] )
        return fallback;
    return atol(value);
}

/* ---- the worker ------------------------------------------------------------ */

static void
dualcore_worker_pass(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    struct GLES2DualCoreStageArena* arena = &lane->arena;
    const struct ToriRS_RenderCommand* entry;
    uint32_t index = 0u;
    uint32_t spins = 0u;
    uint64_t wait_began = 0u;
    bool stopped = false;

    while( !stopped )
    {
        switch( GLES2DualCoreStageArena_FeedTake(arena, index, &entry) )
        {
        case GLES2_DUALCORE_FEED_PENDING:
            /* The draw has not translated this far yet. */
            if( spins == 0u )
            {
                lane->feed_waits++;
                if( lane->debug )
                    wait_began = dualcore_now_ns();
            }
            spins++;
            if( spins > DUALCORE_FEED_SPINS_BEFORE_YIELD )
                sched_yield();
            else
                GLES2DualCore_SpinWait();
            continue;
        case GLES2_DUALCORE_FEED_ENDED:
            goto done;
        case GLES2_DUALCORE_FEED_OVERFLOW:
            stopped = true;
            goto done;
        case GLES2_DUALCORE_FEED_READY:
            break;
        }
        lane->feed_wait_spins += spins;
        if( spins != 0u && lane->debug )
            lane->feed_wait_ns_window += dualcore_now_ns() - wait_began;
        spins = 0u;
        index++;

        switch( entry->kind )
        {
        case TORIRSRC_BEGIN_3D:
            GLES2DualCoreStage_BeginPass(&lane->context, &entry->u.begin_3d);
            break;
        case TORIRSRC_DRAW_MODEL:
            switch( GLES2DualCoreStageArena_ClaimNextForProducer(arena) )
            {
            case GLES2_DUALCORE_CLAIMED:
                if( !GLES2DualCoreStage_ComputeModel(&lane->context, arena, &entry->u.model) )
                    stopped = true;
                break;
            case GLES2_DUALCORE_CLAIM_TAKEN_BY_DRAW:
                /* The draw got to this one first and is computing it on the
                 * scene's own bench; keep the count paired and move on. */
                GLES2DualCoreStageArena_PublishTakenByDraw(arena);
                lane->models_stage_draw_seen++;
                break;
            case GLES2_DUALCORE_CLAIM_EXHAUSTED:
                stopped = true;
                break;
            }
            break;
        case TORIRSRC_END_3D:
            GLES2DualCoreStage_EndPass(&lane->context);
            break;
        default:
            /* Not the stage's: the draw dispatches it, the worker steps
             * over it. The bus does not emit these inside a pass today. */
            break;
        }
    }
done:
    GLES2DualCoreStage_EndPass(&lane->context);
    atomic_store_explicit(
        &lane->arena.finished,
        stopped ? GLES2_DUALCORE_STAGE_EXHAUSTED : GLES2_DUALCORE_STAGE_DONE,
        memory_order_release);
    GLES2DualCore_SpinSignal();
}

/* TORIRS_GLES2_DUALCORE_PIN: 0 leaves placement to the scheduler; 1 pins
 * the worker to cpu1; 2 pins the worker to cpu1 AND the draw to cpu0; 3 the
 * other way round. On the XT1060 (Motorola 3.4 kernel) none of it takes:
 * sched_setaffinity returns 0 and the mask read back is still 0-1, every
 * frame (kr13, 2026-09-03) -- the vendor kernel ignores affinity from
 * unprivileged threads, presumably for its hotplug governor's sake. Kept
 * for kernels that honour it; the lane must not depend on it. */
static void
dualcore_pin_to_cpu(struct ToriPlatformAndroid_Renderer_DualCore* lane, int cpu, char const* who)
{
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    /* Best effort: a kernel that has that CPU offline right now refuses,
     * and the thread then runs wherever the scheduler puts it, which is the
     * unpinned behaviour. */
    if( sched_setaffinity(0, sizeof(set), &set) != 0 && lane->debug )
        TORIRS_ERR("%s: could not pin the %s to cpu%d: %s\n", lane->tag, who, cpu, strerror(errno));
    else if( lane->debug && (lane->frames % DUALCORE_DEBUG_PERIOD) == 1u )
    {
        cpu_set_t got;
        CPU_ZERO(&got);
        if( sched_getaffinity(0, sizeof(got), &got) == 0 )
            TORIRS_ERR(
                "%s: %s pinned to cpu%d; mask now cpu0=%d cpu1=%d, on cpu%d\n",
                lane->tag, who, cpu, CPU_ISSET(0, &got) ? 1 : 0, CPU_ISSET(1, &got) ? 1 : 0, sched_getcpu());
    }
#else
    (void)lane;
    (void)cpu;
    (void)who;
#endif
}

static void
dualcore_worker_pin(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    if( lane->pin == 1 || lane->pin == 2 )
        dualcore_pin_to_cpu(lane, 1, "worker");
    else if( lane->pin == 3 )
        dualcore_pin_to_cpu(lane, 0, "worker");
}

/* Re-applied every frame, not once: a hotplug governor that takes cpu1
 * offline when the load dips (the login screen, a menu) leaves any thread
 * pinned to it with its mask reset to all CPUs. One sched_setaffinity a
 * frame is a microsecond. */
static void
dualcore_draw_pin(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    if( lane->pin == 2 )
        dualcore_pin_to_cpu(lane, 0, "draw");
    else if( lane->pin == 3 )
        dualcore_pin_to_cpu(lane, 1, "draw");
}

static void*
dualcore_worker_main(void* argument)
{
    struct ToriPlatformAndroid_Renderer_DualCore* lane = (struct ToriPlatformAndroid_Renderer_DualCore*)argument;
    uint32_t serial;

#if defined(__linux__)
    {
        /* "gles2-stage" / "gles3-stage": what a profile's thread list says. */
        char name[16];
        snprintf(name, sizeof(name), "%s-stage", lane->ops->name);
        pthread_setname_np(pthread_self(), name);
    }
#endif
    g_dualcore_worker_thread = pthread_self();
    g_dualcore_worker_thread_set = 1;
    /* Always, not only under the debug env: the one worker fault seen so far
     * (OSRS239, plugins off, 2026-09-02) left a program counter inside a data
     * table and no usable frames in the tombstone, and stopped reproducing
     * the moment the stage's breadcrumb stores went in. If it comes back, this
     * is what turns it into a stack. */
    dualcore_install_segv_handler();
    for( ;; )
    {
        uint64_t began;
        pthread_mutex_lock(&lane->lock);
        while( lane->handed_serial == lane->finished_serial && !lane->quit )
            pthread_cond_wait(&lane->wake, &lane->lock);
        if( lane->quit )
        {
            pthread_mutex_unlock(&lane->lock);
            break;
        }
        serial = lane->handed_serial;
        pthread_mutex_unlock(&lane->lock);
        dualcore_worker_pin(lane);

        began = dualcore_now_ns();
#if defined(TORIRS_PIPELINE_PMU)
        pipeline_pmu_begin_thread(&pipeline_pmu.worker);
#endif
        dualcore_worker_pass(lane);
#if defined(TORIRS_PIPELINE_PMU)
        pipeline_pmu_end_thread(&pipeline_pmu.worker);
#endif
        lane->worker_ns_window += dualcore_now_ns() - began;

        pthread_mutex_lock(&lane->lock);
        lane->finished_serial = serial;
        pthread_cond_broadcast(&lane->done);
        pthread_mutex_unlock(&lane->lock);
    }
    return NULL;
}

/* ---- the stage source (draw thread) ------------------------------------------ */

void
ToriPlatformAndroid_Renderer_DualCore_Begin3D(
    struct ToriPlatformAndroid_Renderer_DualCore* lane,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    assert(lane);
    assert(command);
    assert(lane->armed);
    /* The pass opens on the worker too, and the draw may translate ahead
     * from here to the pass's END_3D. The BEGIN_3D itself came through
     * `local` (nothing runs ahead outside a pass), so it is copied in. A
     * feed already closed (the previous END_3D judged itself the frame's
     * last) takes nothing more: this pass is the draw's alone. */
    if( atomic_load_explicit(&lane->arena.feed_state, memory_order_relaxed) !=
        GLES2_DUALCORE_FEED_OPEN )
        lane->feed_full = true;
    if( !lane->feed_full )
    {
        struct ToriRS_RenderCommand begin;
        memset(&begin, 0, sizeof(begin));
        begin.kind = TORIRSRC_BEGIN_3D;
        begin.u.begin_3d = *command;
        if( !GLES2DualCoreStageArena_FeedPush(&lane->arena, &begin) )
            lane->feed_full = true;
        else
        {
            /* Dispatched already (this hook runs inside its dispatch). */
            assert(lane->dispatched + 1u == lane->arena.feed_count);
            lane->dispatched++;
        }
    }
    lane->in_pass = true;
    lane->passes++;
    if( lane->kicked )
        return;
    lane->kicked = true;
    pthread_mutex_lock(&lane->lock);
    lane->handed_serial++;
    pthread_cond_signal(&lane->wake);
    pthread_mutex_unlock(&lane->lock);
}

bool
ToriPlatformAndroid_Renderer_DualCore_Take(
    struct ToriPlatformAndroid_Renderer_DualCore* lane,
    const struct ToriRS_RenderCommand_Model* command,
    struct ToriPlatformAndroid_Renderer_DualCore_ModelStage* out)
{
    struct GLES2DualCoreStageArena* arena;
    const struct GLES2DualCoreStageResult* result;
    uint32_t index;
    uint32_t ready;
    uint32_t spins = 0u;
    uint64_t stall_began = 0u;

    assert(lane);
    assert(command);
    assert(out);
    arena = &lane->arena;
    index = lane->take_index++;
    /* Where the draw is, for the worker's hand-off decision. */
    atomic_store_explicit(&arena->consumer_index, index, memory_order_relaxed);
    if( lane->debug )
    {
        uint32_t const published = atomic_load_explicit(&arena->ready, memory_order_relaxed);
        uint32_t const lead = published > index ? published - index : 0u;
        lane->lead_hist[lead == 0u ? 0 : lead < 8u ? 1 : lead < 64u ? 2 : lead < 512u ? 3 : 4]++;
    }
    if( !lane->kicked )
    {
        /* A model command before any BEGIN_3D: not a frame shape the emitter
         * produces; compute it here rather than wait for a worker that was
         * never woken. */
        lane->desyncs++;
        lane->models_inline++;
        return false;
    }

    if( lane->cache_acquires )
    {
        result = GLES2DualCoreStageArena_TryAcquireResult(arena, index, &lane->acquired_ready);
        if( result ) goto acquired_result;
    }

    /* A slot the worker handed to this thread, or one it claimed earlier,
     * is staged here without looking at `ready` at all. */
    if( index < arena->result_capacity &&
        atomic_load_explicit(&arena->claims[index], memory_order_acquire) ==
            GLES2_DUALCORE_CLAIM_CONSUMER )
    {
        lane->models_claimed_by_draw++;
        return false;
    }
    /*
     * The poll is RELAXED loads, with one acquire fence once the word has
     * moved. An acquire load on ARMv7 is a load and a `dmb ish`; the
     * previous shape (two acquire loads per iteration) was two barriers per
     * poll, ~100-160 cycles on Krait, for up to 4096 polls per stall -- and
     * measured at 8.7% of the draw thread's samples (kr4, 2026-09-03).
     * Nothing is read behind the words until the fence, so the ordering is
     * the same; only the spinning is cheaper.
     */
    for( ;; )
    {
        ready = atomic_load_explicit(&arena->ready, memory_order_relaxed);
        if( index < ready )
        {
            atomic_thread_fence(memory_order_acquire);
            break;
        }
        /* Not published. If nobody has started it, it is ours: computing it
         * here on the scene's own bench beats waiting for a worker that is
         * behind, and it is what keeps the two halves of the frame level.
         * One attempt: a claim that fails means the worker is on it and its
         * result is moments away -- or that it handed the slot over in the
         * same instant, which the re-read below catches. */
        if( spins == 0u && index < arena->result_capacity )
        {
            if( GLES2DualCoreStageArena_ClaimForConsumer(arena, index) ||
                atomic_load_explicit(&arena->claims[index], memory_order_acquire) ==
                    GLES2_DUALCORE_CLAIM_CONSUMER )
            {
                lane->models_claimed_by_draw++;
                return false;
            }
        }
        if( atomic_load_explicit(&arena->finished, memory_order_relaxed) !=
            GLES2_DUALCORE_STAGE_RUNNING )
        {
            /* The producer is done; everything it published is visible now. */
            atomic_thread_fence(memory_order_acquire);
            ready = atomic_load_explicit(&arena->ready, memory_order_relaxed);
            if( index < ready )
                break;
            /* Exhausted: the tail of the frame is the draw's to compute. A
             * finished producer with fewer results than asks is a count
             * mismatch between the two iterations -- counted, and still
             * drawn correctly, since the inline stage is complete. */
            if( atomic_load_explicit(&arena->finished, memory_order_relaxed) ==
                GLES2_DUALCORE_STAGE_DONE )
                lane->desyncs++;
            lane->models_inline++;
            return false;
        }
        if( spins == 0u )
        {
            lane->stalls++;
            if( lane->debug )
                stall_began = dualcore_now_ns();
        }
        spins++;
        if( spins > DUALCORE_SPINS_BEFORE_YIELD )
            sched_yield();
        else
            GLES2DualCore_SpinWait();
    }
    lane->stall_spins += spins;
    if( spins != 0u && lane->debug )
    {
        int class = 0;
        uint64_t const ns = dualcore_now_ns() - stall_began;
        lane->stall_ns_window += ns;
        lane->stall_ns_hist[ns < 20000u ? 0 : ns < 50000u ? 1 : ns < 100000u ? 2
                             : ns < 200000u ? 3 : ns < 500000u ? 4 : 5]++;
        lane->stall_slot_hist[index < 64u ? 0 : index < 256u ? 1 : index < 1024u ? 2 : 3]++;
        if( ns >= 200000u )
        {
            /* A long wait on a model too small to take that long to stage
             * is the worker not running -- preempted, or sharing the core. */
            int faces = 0;
            if( ToriDraw_ModelKindIsFull(command->model.kind) )
                faces = ToriDraw_ModelRead(command->model)->face_count;
            lane->stall_long_by_faces[faces < 500 ? 0 : faces < 2000 ? 1 : 2]++;
        }
        if( ToriDraw_ModelKindIsFull(command->model.kind) )
            class = ToriDraw_ModelRead(command->model)->face_count < DUALCORE_SMALL_FACES ? 1 : 2;
        lane->stalls_by_class[class]++;
        lane->stall_spins_by_class[class] += spins;
    }
    if( lane->cache_acquires ) lane->acquired_ready = ready;
    result = &arena->results[index];
acquired_result:
    lane->models_taken++;
    /* The worker can hand the slot over BETWEEN the claim-word read above and
     * the ready check: then what was published is its placeholder, and the
     * model is this thread's to stage. Not a fault, a race the protocol
     * allows; the draw just takes the other branch. */
    if( result->taken_by_draw )
    {
        lane->models_claimed_by_draw++;
        return false;
    }
    out->cull = result->cull;
    out->pick_hit = result->pick_hit != 0u;
    out->sorted = result->sorted != 0u;
    out->sorted_face_count = result->sorted_face_count;
    out->face_order = result->sorted && result->sorted_face_count > 0
                          ? arena->orders + result->order_offset
                          : NULL;
    out->projected_depth = result->projected_depth;
    return true;
}

/* ---- the frame (draw thread) ----------------------------------------------------- */

static void
dualcore_join_worker(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    uint64_t const began = dualcore_now_ns();
    pthread_mutex_lock(&lane->lock);
    while( lane->finished_serial != lane->handed_serial )
    {
        /* A worker parked in `wfe` on the feed whose close event the kernel
         * consumed (it uses the event register too) would otherwise sleep to
         * the next interrupt; this wakes it to see the close. */
        GLES2DualCore_SpinSignal();
        pthread_cond_wait(&lane->done, &lane->lock);
    }
    pthread_mutex_unlock(&lane->lock);
    lane->join_ns_window += dualcore_now_ns() - began;
}

static bool
dualcore_arm(struct ToriPlatformAndroid_Renderer_DualCore* lane, struct ToriRS_Frame* frame)
{
    struct ToriPlatformAndroid_Renderer_DualCore_Inputs in;

    memset(&in, 0, sizeof(in));
    lane->ops->inputs(lane->renderer, &in);
    if( !lane->enabled || !in.scene || !frame->world || !frame->painters )
        return false;
    if( lane->ab_enabled && lane->ab_arm == 1u )
    {
        /* The single-thread arm of <P>_ENABLED_AB. */
        lane->frames_ab_inline++;
        return false;
    }
    if( lane->hold && lane->hold_honoured )
    {
        /* main says the second core is someone else's this frame (the world
         * rebuild's worker): the draw stages everything, the worker sleeps. */
        lane->frames_held++;
        return false;
    }
    if( lane->world_frames_inline < lane->warmup_frames )
    {
        /* This world frame runs on the draw thread alone and settles every
         * first-use static the stage will read from the worker. */
        if( frame->painters->command_count > 0 )
            lane->world_frames_inline++;
        return false;
    }

    /* The view snapshots the scene's non-scratch fields; it is taken (or
     * re-taken) every frame, after the app's last mutation and before the
     * worker's first read. A scene swap re-creates it. */
    if( lane->view && lane->view_of != in.scene )
    {
        ToriDraw_SceneScratchViewFree(lane->view);
        lane->view = NULL;
    }
    if( !lane->view )
    {
        lane->view = ToriDraw_SceneScratchViewNew(in.scene);
        lane->view_of = in.scene;
    }
    else
        ToriDraw_SceneScratchViewSync(lane->view, in.scene);

    /* One result per DRAW_MODEL, and the walk emits at most one model
     * command per painter command. Running out is not an error (the draw
     * takes over), only a slower frame. */
    GLES2DualCoreStageArena_BeginFrame(&lane->arena, (uint32_t)frame->painters->command_count + 64u);
    lane->arena.lead = lane->lead;
    lane->acquired_ready = 0u;
    lane->cache_acquires = lane->arena.cache_acquires;

    memset(&lane->context, 0, sizeof(lane->context));
    lane->context.scene = lane->view;
    lane->context.kernel = in.kernel;
    lane->context.pick_enabled = in.pick_enabled;
    lane->context.pick_mouse_x = in.pick_mouse_x;
    lane->context.pick_mouse_y = in.pick_mouse_y;
    lane->context.zbuffer = lane->ops->zbuffer;
    /* Both renderers apply animations resolved (es2_apply_animation,
     * es3_apply_animation), so the frame bus prepares every pose on this
     * thread before the command is published, and neither the worker nor the
     * draw poses again. */
    frame->prepare_gpu_poses = true;
    lane->ops->set_poses_prepared(lane->renderer, true);
    lane->context.poses_prepared = true;

    lane->dispatched = 0u;
    lane->bus_done = false;
    lane->in_pass = false;
    lane->feed_full = false;

    lane->take_index = 0u;
    lane->kicked = false;
    lane->armed = true;
    lane->ops->install_source(lane->renderer, lane->adapter, true);
    return true;
}

/* ---- the dispatch loop (draw thread) -------------------------------------------- */

/*
 * Translate the bus into the feed, up to the lookahead (or the end of the
 * pass, when it is 0 = whole pass), publishing each command as it lands.
 * Only inside a pass: every command there is a world command, with no scene
 * event queued behind it that its staging could depend on. Stops at the
 * pass's END_3D, at the end of the bus, or when the feed is full.
 */
static void
dualcore_translate_ahead(struct ToriPlatformAndroid_Renderer_DualCore* lane, struct ToriRS_Frame* frame)
{
    struct GLES2DualCoreStageArena* arena = &lane->arena;

    while( lane->in_pass && !lane->bus_done && !lane->feed_full &&
           (lane->lookahead == 0u || arena->feed_count - lane->dispatched < lane->lookahead) )
    {
        struct ToriRS_RenderCommand* slot = GLES2DualCoreStageArena_FeedReserve(arena);
        if( !slot )
        {
            lane->feed_full = true;
            break;
        }
        if( !ToriRS_FrameNextCommand(frame, slot) )
        {
            lane->bus_done = true;
            break;
        }
        GLES2DualCoreStageArena_FeedCommitBatched(arena);
        if( slot->kind == TORIRSRC_END_3D )
        {
            lane->in_pass = false;
            /* The last pass of the frame: close the feed HERE, not at the
             * frame's end. The worker asks for the next entry the moment it
             * has the END_3D, and an open feed keeps it polling -- through
             * the whole interface phase, 2-3 ms, yielding into the kernel
             * for most of it (1.7 ms/frame of system time on the worker,
             * kr10). Closed, it finishes and sleeps on the condvar. */
            if( !ToriRS_FrameHasWorldPassAhead(frame) )
                GLES2DualCoreStageArena_FeedClose(arena);
        }
    }
    /* The draw must never wait for a model whose command is still private.
     * Also flush short lookahead windows and an unterminated/truncated pass. */
    GLES2DualCoreStageArena_FeedFlush(arena);
}

/*
 * The next command to dispatch, or NULL at the end of the frame: what is
 * waiting in the feed first, else one command straight off the bus. The
 * pointer is live until the next call.
 */
static const struct ToriRS_RenderCommand*
dualcore_next_command(struct ToriPlatformAndroid_Renderer_DualCore* lane, struct ToriRS_Frame* frame)
{
    struct GLES2DualCoreStageArena* arena = &lane->arena;

    dualcore_translate_ahead(lane, frame);
    if( lane->dispatched < arena->feed_count )
        return &arena->feed[lane->dispatched++];
    if( lane->bus_done )
        return NULL;
    if( !ToriRS_FrameNextCommand(frame, &lane->local) )
    {
        lane->bus_done = true;
        return NULL;
    }
    return &lane->local;
}

/* The element id of the DRAW_MODEL `ahead` entries past the dispatch cursor,
 * or -1: the input the renderer's prefetch pipeline wants. */
static int
dualcore_ahead_element_id(const struct ToriPlatformAndroid_Renderer_DualCore* lane, uint32_t ahead)
{
    const struct ToriRS_RenderCommand* command;
    if( lane->dispatched + ahead >= lane->arena.feed_count )
        return -1;
    command = &lane->arena.feed[lane->dispatched + ahead];
    return command->kind == TORIRSRC_DRAW_MODEL ? command->u.model.element_id : -1;
}

static void
dualcore_render_frame_commands(struct ToriPlatformAndroid_Renderer_DualCore* lane, struct ToriRS_Frame* frame)
{
    const struct ToriPlatformAndroid_Renderer_DualCore_Ops* const ops = lane->ops;
    const struct ToriRS_RenderCommand* command;

    while( (command = dualcore_next_command(lane, frame)) != NULL )
    {
        /* The cursor has moved past `command`: entry 0 is the one after it. */
        ops->prefetch_ahead_ids(
            lane->renderer,
            dualcore_ahead_element_id(lane, 0u),
            dualcore_ahead_element_id(lane, 1u),
            dualcore_ahead_element_id(lane, 2u));
        ops->execute(lane->renderer, command);
    }
    GLES2DualCoreStageArena_FeedClose(&lane->arena);
}

/*
 * `a,b` names the two arms; a bare `1` is shorthand for `0,1`, which is what
 * a knob that is simply on or off wants to say.
 */
static bool
dualcore_knob_arms(const struct ToriPlatformAndroid_Renderer_DualCore* lane, char const* env, int max, int* arms)
{
    char const* v = dualcore_env(lane, env);
    unsigned first;
    unsigned second;

    assert(env);
    assert(arms);

    if( !v )
        return false;
    if( sscanf(v, "%u,%u", &first, &second) != 2 )
    {
        if( v[0] != '1' || v[1] != '\0' )
            return false;
        first = 0u;
        second = 1u;
    }
    if( max > 0 && ((int)first > max || (int)second > max) )
        return false;
    arms[0] = (int)first;
    arms[1] = (int)second;
    return true;
}

/*
 * THE KERNEL KNOB TABLE. One row per kernel experiment; see
 * struct DualCore_KernelKnob.
 *
 * An unarmed knob is left alone rather than written, because the kernels
 * that hold their arming in these globals read the environment on first use
 * and a -1 there means "not read yet".
 */
static void
dualcore_kernel_knobs_init(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    struct DualCore_KernelKnob const table[DUALCORE_KERNEL_KNOBS] = {
        /* env, label, target, max */
        { "_KERNEL_AB",
          "kernel-arm",
          &g_toridraw_kernel_ab_arm,
          1,
          { 0, 0 },
          false },
        { "_PRIO_PAD_AB",
          "prio-pad",
          &g_toridraw_prio_slice_pad,
          TORIDRAW_PRIO_SLICE_PAD,
          { 0, 0 },
          false },
        { "_PLD_AB", "pld", &g_toridraw_sort_pld, 1, { 0, 0 }, false },
    };
    unsigned i;

    assert(lane);

    for( i = 0; i < DUALCORE_KERNEL_KNOBS; i++ )
    {
        struct DualCore_KernelKnob* knob = &lane->kernel_knobs[i];
        *knob = table[i];
        knob->armed = dualcore_knob_arms(lane, knob->env, knob->max, knob->arms);
        if( knob->armed )
            *knob->target = knob->arms[0];
    }
}

static bool
dualcore_ab_armed(const struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    unsigned i;

    assert(lane);

    if( lane->ab_lookahead || lane->ab_lead || lane->ab_enabled )
        return true;
    for( i = 0; i < DUALCORE_KERNEL_KNOBS; i++ )
        if( lane->kernel_knobs[i].armed )
            return true;
    return false;
}

/* Every kernel knob's live value, for the debug line: the arms only mean
 * something next to the numbers they produced. */
static void
dualcore_knob_summary(const struct ToriPlatformAndroid_Renderer_DualCore* lane, char* out, size_t cap)
{
    size_t off = 0;
    unsigned i;

    assert(lane);
    assert(out);
    assert(cap > 0);

    out[0] = '\0';
    for( i = 0; i < DUALCORE_KERNEL_KNOBS; i++ )
    {
        int const written = snprintf(
            out + off,
            cap - off,
            "%s%s %d",
            i ? " " : "",
            lane->kernel_knobs[i].label,
            *lane->kernel_knobs[i].target);
        if( written <= 0 || (size_t)written >= cap - off )
            return;
        off += (size_t)written;
    }
}

static void
dualcore_debug_line(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    struct timespec ts;
    uint64_t draw_cpu_ns = 0u;
    uint64_t worker_cpu_ns = 0u;
    char knobs[128];

    if( !lane->debug || lane->frames == 0u || (lane->frames % DUALCORE_DEBUG_PERIOD) != 0u )
        return;
    dualcore_knob_summary(lane, knobs, sizeof(knobs));
    if( clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0 )
        draw_cpu_ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    if( lane->worker_cpu_clock_ok && clock_gettime(lane->worker_cpu_clock, &ts) == 0 )
        worker_cpu_ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    TORIRS_ERR(
        "%s: arm %s lookahead %u lead %u [%s] draw-cpu %.2f worker-cpu %.2f ms/frame | "
        "frames %llu dual %llu held %llu taken %llu claimed-by-draw %llu (worker saw %llu) "
        "inline %llu stalls %llu (spins %llu) [tile %llu/%llu small %llu/%llu large %llu/%llu] "
        "lead-hist [0 %llu, 1-7 %llu, 8-63 %llu, 64-511 %llu, 512+ %llu] "
        "desyncs %llu exhausted-frames %u "
        "feed-waits %llu (spins %llu) feed-overflow-frames %u reprojected %u "
        "worker %.2f ms/frame (feed-wait %.2f) draw-stall %.2f ms/frame join %.3f ms/frame\n",
        lane->tag,
        lane->ab_enabled ? (lane->ab_arm ? "inline" : "dual") : "-",
        lane->lookahead,
        lane->lead,
        knobs,
        (double)(draw_cpu_ns - lane->draw_cpu_ns_last) / 1.0e6 / (double)DUALCORE_DEBUG_PERIOD,
        (double)(worker_cpu_ns - lane->worker_cpu_ns_last) / 1.0e6 /
            (double)DUALCORE_DEBUG_PERIOD,
        (unsigned long long)lane->frames,
        (unsigned long long)lane->frames_dual,
        (unsigned long long)lane->frames_held,
        (unsigned long long)lane->models_taken,
        (unsigned long long)lane->models_claimed_by_draw,
        (unsigned long long)lane->models_stage_draw_seen,
        (unsigned long long)lane->models_inline,
        (unsigned long long)lane->stalls,
        (unsigned long long)lane->stall_spins,
        (unsigned long long)lane->stalls_by_class[0],
        (unsigned long long)lane->stall_spins_by_class[0],
        (unsigned long long)lane->stalls_by_class[1],
        (unsigned long long)lane->stall_spins_by_class[1],
        (unsigned long long)lane->stalls_by_class[2],
        (unsigned long long)lane->stall_spins_by_class[2],
        (unsigned long long)lane->lead_hist[0],
        (unsigned long long)lane->lead_hist[1],
        (unsigned long long)lane->lead_hist[2],
        (unsigned long long)lane->lead_hist[3],
        (unsigned long long)lane->lead_hist[4],
        (unsigned long long)lane->desyncs,
        lane->arena.exhausted_frames,
        (unsigned long long)lane->feed_waits,
        (unsigned long long)lane->feed_wait_spins,
        lane->arena.feed_overflow_frames,
        lane->ops->reprojected_models(lane->renderer),
        (double)lane->worker_ns_window / 1.0e6 / (double)DUALCORE_DEBUG_PERIOD,
        (double)lane->feed_wait_ns_window / 1.0e6 / (double)DUALCORE_DEBUG_PERIOD,
        (double)lane->stall_ns_window / 1.0e6 / (double)DUALCORE_DEBUG_PERIOD,
        (double)lane->join_ns_window / 1.0e6 / (double)DUALCORE_DEBUG_PERIOD);
    /* The window's stalls: how long each was, and where in the frame. */
    TORIRS_ERR(
        "%s: window stall-us [<20 %llu, <50 %llu, <100 %llu, <200 %llu, <500 %llu, "
        "500+ %llu] stall-slot [<64 %llu, <256 %llu, <1024 %llu, 1024+ %llu] "
        "long-stall faces [<500 %llu, <2000 %llu, 2000+ %llu] passes/frame %.1f\n",
        lane->tag,
        (unsigned long long)lane->stall_ns_hist[0],
        (unsigned long long)lane->stall_ns_hist[1],
        (unsigned long long)lane->stall_ns_hist[2],
        (unsigned long long)lane->stall_ns_hist[3],
        (unsigned long long)lane->stall_ns_hist[4],
        (unsigned long long)lane->stall_ns_hist[5],
        (unsigned long long)lane->stall_slot_hist[0],
        (unsigned long long)lane->stall_slot_hist[1],
        (unsigned long long)lane->stall_slot_hist[2],
        (unsigned long long)lane->stall_slot_hist[3],
        (unsigned long long)lane->stall_long_by_faces[0],
        (unsigned long long)lane->stall_long_by_faces[1],
        (unsigned long long)lane->stall_long_by_faces[2],
        (double)lane->passes / (double)DUALCORE_DEBUG_PERIOD);
    memset(lane->stall_ns_hist, 0, sizeof(lane->stall_ns_hist));
    memset(lane->stall_slot_hist, 0, sizeof(lane->stall_slot_hist));
    memset(lane->stall_long_by_faces, 0, sizeof(lane->stall_long_by_faces));
    lane->passes = 0u;
    lane->worker_ns += lane->worker_ns_window;
    lane->join_ns += lane->join_ns_window;
    lane->worker_ns_window = 0u;
    lane->join_ns_window = 0u;
    lane->feed_wait_ns_window = 0u;
    lane->stall_ns_window = 0u;
    lane->draw_cpu_ns_last = draw_cpu_ns;
    lane->worker_cpu_ns_last = worker_cpu_ns;
    if( dualcore_ab_armed(lane) )
    {
        unsigned i;
        lane->ab_arm ^= 1u;
        if( lane->ab_lookahead )
            lane->lookahead = lane->ab_lookahead_arms[lane->ab_arm];
        if( lane->ab_lead )
            lane->lead = lane->ab_lead_arms[lane->ab_arm];
        for( i = 0; i < DUALCORE_KERNEL_KNOBS; i++ )
            if( lane->kernel_knobs[i].armed )
                *lane->kernel_knobs[i].target = lane->kernel_knobs[i].arms[lane->ab_arm];
    }
}

void
ToriPlatformAndroid_Renderer_DualCore_SetHold(struct ToriPlatformAndroid_Renderer_DualCore* lane, bool hold)
{
    assert(lane);
    lane->hold = hold;
}

void
ToriPlatformAndroid_Renderer_DualCore_RenderFrame(struct ToriPlatformAndroid_Renderer_DualCore* lane, struct ToriRS_Frame* frame)
{
    const struct ToriPlatformAndroid_Renderer_DualCore_Ops* ops;
    uint64_t render_start_us;

    assert(lane);
    assert(frame);
    render_start_us = PlatformWindow_TicksUs();
    ops = lane->ops;
    ops->set_poses_prepared(lane->renderer, false);
    lane->armed = false;
    lane->kicked = false;

    if( !ops->frame_begin(lane->renderer) )
        return;
#if defined(TORIRS_PIPELINE_PMU)
    pipeline_pmu_frame_begin(lane->renderer);
#endif
#if defined(TORIRS_GPU_COUNTERS)
    gpu_counter_frame_begin();
#endif
    ToriRS_FrameBegin(frame);
    if( dualcore_arm(lane, frame) )
    {
        dualcore_draw_pin(lane);
        lane->frames_dual++;
        dualcore_render_frame_commands(lane, frame);
    }
    else
        ops->frame_commands(lane->renderer, frame);
    if( lane->armed )
    {
        /* Before the frame ends: ToriRS_FrameEnd frees the scene's pending
         * poses, and the worker must be past every model by then. */
        if( lane->kicked )
            dualcore_join_worker(lane);
        else
            /* Armed, but the frame never opened a pass: the worker did not
             * run, so it is this thread that closes the arena's frame. */
            atomic_store_explicit(
                &lane->arena.finished, GLES2_DUALCORE_STAGE_DONE, memory_order_relaxed);
        ops->install_source(lane->renderer, lane->adapter, false);
        lane->armed = false;
    }
    ops->set_poses_prepared(lane->renderer, false);
    ToriRS_FrameEnd(frame);
    ops->frame_end(lane->renderer);
    /* The world build's prefill, after the frame: the worker is joined, so
     * the bakes it runs read the scene's models alone. */
    ops->frame_prefill(lane->renderer, render_start_us);
#if defined(TORIRS_PIPELINE_PMU)
    pipeline_pmu_frame_end(lane);
#endif
#if defined(TORIRS_GPU_COUNTERS)
    gpu_counter_frame_end();
#endif
    lane->frames++;
    dualcore_debug_line(lane);
}

/* ---- lifetime -------------------------------------------------------------------- */

/* The lane's arena wants an extended (64-byte) alignment, and a ToriMem block
 * only promises 16. Over-allocate from the renderer's group and keep the
 * block's own address in the word just below the aligned lane. */
static void*
dualcore_aligned_new(
    size_t align,
    size_t size)
{
    uint8_t* raw;
    uintptr_t at;
    assert(align >= sizeof(void*));
    assert((align & (align - 1u)) == 0u);
    raw = (uint8_t*)ToriMem_Calloc(ToriMem_Renderer(), 1u, size + align + sizeof(void*));
    at = ((uintptr_t)(raw + sizeof(void*)) + (align - 1u)) & ~(uintptr_t)(align - 1u);
    ((void**)at)[-1] = raw;
    return (void*)at;
}

static void
dualcore_aligned_free(void* ptr)
{
    if( !ptr )
        return;
    ToriMem_Free(ToriMem_Renderer(), ((void**)ptr)[-1]);
}

struct ToriPlatformAndroid_Renderer_DualCore*
ToriPlatformAndroid_Renderer_DualCore_New(
    const struct ToriPlatformAndroid_Renderer_DualCore_Ops* ops,
    void* renderer,
    void* adapter)
{
    struct ToriPlatformAndroid_Renderer_DualCore* lane;
    long warmup;

    assert(ops);
    assert(ops->name);
    assert(ops->env_prefix);
    assert(ops->frame_begin);
    assert(ops->frame_commands);
    assert(ops->frame_end);
    assert(ops->frame_prefill);
    assert(ops->execute);
    assert(ops->prefetch_ahead_ids);
    assert(ops->inputs);
    assert(ops->install_source);
    assert(ops->set_poses_prepared);
    assert(ops->reprojected_models);
    assert(renderer);
    assert(adapter);
    /* A plain allocation need not honor the arena's extended 64-byte alignment. */
    lane = (struct ToriPlatformAndroid_Renderer_DualCore*)dualcore_aligned_new(
        _Alignof(struct ToriPlatformAndroid_Renderer_DualCore), sizeof(*lane));
    lane->ops = ops;
    lane->renderer = renderer;
    lane->adapter = adapter;
    snprintf(lane->tag, sizeof(lane->tag), "%s-dualcore", ops->name);
    g_dualcore_tag = lane->tag;
    GLES2DualCoreStageArena_Init(&lane->arena);

    lane->enabled = dualcore_env_long(lane, "", 1) != 0;
    lane->hold_honoured = dualcore_env_long(lane, "_HOLD", 1) != 0;
    warmup = dualcore_env_long(lane, "_WARMUP", 1);
    lane->warmup_frames = warmup > 0 ? (uint32_t)warmup : 0u;
    lane->pin = (int)dualcore_env_long(lane, "_PIN", 0);
    {
        long lead = dualcore_env_long(lane, "_LEAD", (long)GLES2_DUALCORE_STAGE_LEAD_DEFAULT);
        lane->lead = lead >= 0 ? (uint32_t)lead : GLES2_DUALCORE_STAGE_LEAD_DEFAULT;
    }
    {
        long lookahead = dualcore_env_long(lane, "_LOOKAHEAD", (long)DUALCORE_LOOKAHEAD_DEFAULT);
        lane->lookahead = lookahead > 0 ? (uint32_t)lookahead : 0u;
    }
    lane->debug = dualcore_env_long(lane, "_DEBUG", 0) != 0;
    /* Alternates in the debug line, so it needs it. */
    lane->ab_enabled = lane->debug && dualcore_env_long(lane, "_ENABLED_AB", 0) != 0;
    {
        char const* arms = dualcore_env(lane, "_LOOKAHEAD_AB");
        unsigned first;
        unsigned second;
        if( arms && sscanf(arms, "%u,%u", &first, &second) == 2 )
        {
            lane->ab_lookahead = true;
            lane->ab_lookahead_arms[0] = first;
            lane->ab_lookahead_arms[1] = second;
            lane->lookahead = first;
        }
        arms = dualcore_env(lane, "_LEAD_AB");
        if( arms && sscanf(arms, "%u,%u", &first, &second) == 2 )
        {
            lane->ab_lead = true;
            lane->ab_lead_arms[0] = first;
            lane->ab_lead_arms[1] = second;
            lane->lead = first;
        }
    }
    dualcore_kernel_knobs_init(lane);

    pthread_mutex_init(&lane->lock, NULL);
    pthread_cond_init(&lane->wake, NULL);
    pthread_cond_init(&lane->done, NULL);
    if( lane->enabled )
    {
        /* The stage runs the same kernels the frame thread runs -- the
         * skeletal pose, the projection lanes, the sort -- and some of them
         * keep large frames on the stack. The frame thread's stack is the
         * platform's; a pthread's default is far smaller on 32-bit Android,
         * and an overflow past the guard page corrupts whatever is mapped
         * below it instead of faulting. Give the worker a frame-thread-sized
         * stack. */
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, DUALCORE_WORKER_STACK_BYTES);
        if( pthread_create(&lane->thread, &attributes, dualcore_worker_main, lane) != 0 )
        {
            TORIRS_ERR("%s: could not start the worker; running single-threaded\n", lane->tag);
            lane->enabled = false;
        }
        else
        {
            lane->thread_started = true;
#if defined(__linux__)
            lane->worker_cpu_clock_ok =
                pthread_getcpuclockid(lane->thread, &lane->worker_cpu_clock) == 0;
#endif
        }
        pthread_attr_destroy(&attributes);
    }
    if( lane->debug )
        TORIRS_ERR(
            "%s: %s (warmup %u frames, lead %u, lookahead %u, pin %d, hold %s)\n",
            lane->tag,
            lane->enabled ? "worker started" : "disabled, single-threaded",
            lane->warmup_frames,
            lane->lead,
            lane->lookahead,
            lane->pin,
            lane->hold_honoured ? "honoured" : "ignored");
    return lane;
}

void
ToriPlatformAndroid_Renderer_DualCore_Free(struct ToriPlatformAndroid_Renderer_DualCore* lane)
{
    if( !lane )
        return;
    if( lane->thread_started )
    {
        pthread_mutex_lock(&lane->lock);
        lane->quit = true;
        pthread_cond_broadcast(&lane->wake);
        pthread_mutex_unlock(&lane->lock);
        pthread_join(lane->thread, NULL);
    }
    /* Never mid-frame: RenderFrame removes the source before it returns. */
    assert(!lane->armed);
    pthread_cond_destroy(&lane->done);
    pthread_cond_destroy(&lane->wake);
    pthread_mutex_destroy(&lane->lock);
    ToriDraw_SceneScratchViewFree(lane->view);
    GLES2DualCoreStageArena_Free(&lane->arena);
    g_dualcore_tag = "dualcore";
    dualcore_aligned_free(lane);
}
