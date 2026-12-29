/*
 * The client's own display knobs, as a Porcelain page: renderer, interface
 * scaling and its filter, stretch, the pixel limit, the frame filter and high
 * DPI. Every row is a live control over the application's own stores.
 *
 * Below them, the Status section: what the client is doing right now -- frame
 * rate and a frame-time chart, the renderer and its GPU, the main thread's
 * busy and CPU share, ToriMem's heap and largest subsystems, the process's
 * memory, the network and audio. Free while the page is closed: the page is
 * TOLD it was shown (on_panel_shown), arms the client monitor and a 500 ms
 * timer then, and disarms and cancels on hidden. @see perf/client_monitor.h.
 *
 * A pick the client refuses restates its row through Porcelain_Restate: the
 * host commits a PICK to its widget model BEFORE dispatching it, so without
 * the restatement the control keeps a value nobody could honour.
 */

#include "perf/client_monitor.h"
#include "plugin/porcelain/torirs_porcelain.h"
#include "plugin/torirs_plugin_api.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Client-owned display settings. These are live controls over the
 * application's authoritative stores, never a second plugin config. */

#define CS_ID_RENDERER "renderer"
#define CS_ID_RENDERER_NOW "renderer_now"
#define CS_ID_DUAL_CORE "dual_core"
#define CS_ID_SCALE "ui_scale"
#define CS_ID_FILTER "ui_scale_filter"
#define CS_ID_INTEGER_SCALING "integer_scaling"
#define CS_ID_STRETCH "stretch_mode"
#define CS_ID_PIXEL_LIMIT "max_pixel_height"
#define CS_ID_FRAME_FILTER "frame_filter"
#define CS_ID_HIGH_DPI "high_dpi"
#define CS_ID_HIGH_DPI_NOW "high_dpi_now"
#define CS_ID_SCALING_NOW "scaling_now"
#define CS_ID_SCALING_HOW "scaling_how"
#define CS_ID_WORKER_THREAD "worker_thread"
#define CS_ID_WORKER_THREAD_NOTE "worker_thread_note"
#define CS_SCALE_ROWS 13
#define CS_FILTER_ROWS 3
#define CS_STRETCH_ROWS 3
/* Device option 30's integer value: offered as the Integer scaling toggle. */
#define CS_STRETCH_INTEGER 1
/* The listed resolutions, plus one slot for a value only preferences.ini holds. */
#define CS_PIXEL_LIMIT_LISTED 19
#define CS_PIXEL_LIMIT_ROWS (CS_PIXEL_LIMIT_LISTED + 1)
#define CS_HIGH_DPI_ROWS 3
#define CS_FRAME_FILTER_ROWS 4

#if TORIRS_CLIENT_MONITOR
/* The Status section: one text per figure row, as last sampled. */
enum CsStatusRow
{
    CS_ST_FPS = 0,
    CS_ST_WORK,
    CS_ST_RENDERER,
    CS_ST_GPU,
    CS_ST_DRIVER,
    CS_ST_CONTEXT,
    CS_ST_GPU_MEMORY,
    CS_ST_BUSY,
    CS_ST_HEAP,
    CS_ST_GROUPS_A,
    CS_ST_GROUPS_B,
    CS_ST_GROUPS_C,
    CS_ST_PROCESS,
    CS_ST_JS_HEAP,
    CS_ST_MEM_CLASS,
    CS_ST_NETWORK,
    CS_ST_W_STATE,
    CS_ST_W_BUSY,
    CS_ST_W_HEAP,
    CS_ST_W_STORE,
    CS_ST_W_OPENS,
    CS_ST_W_RESTARTS,
    CS_ST_W_DECODE,
    CS_ST_AUDIO,
    CS_ST_COUNT
};
/* A row's text: inside the chrome's 63 bytes, so nothing is ever cut. */
#define CS_ST_TEXT_MAX 60
/* The sample cadence while the page is shown. */
#define CS_ST_SAMPLE_MS 500
/* Frames the chart draws, newest at the right. */
#define CS_ST_CHART_FRAMES 240
/* Columns the chart draws at most: two rects each, so a repaint is never
 * more than 120 column rects whatever the well's width. */
#define CS_ST_CHART_COLUMNS 60
/* Frames copied each sample: the whole history, for the histogram. */
#define CS_ST_FRAMES 1024
#define CS_ST_BINS 12
#define CS_ST_WELL_H 64
#define CS_ST_HIST_W 18

struct ClientSettingsStatus
{
    /* On_panel_shown said shown, and nothing has said hidden since. */
    bool shown;
    /* Shown, and the monitor took the arm. */
    bool armed;
    /* Shown with telemetry (or its client_monitor source) off: no sample,
     * one row saying so. */
    bool telemetry_off;
    /* The host has no monitor (UNSUPPORTED): the section is one row. */
    bool unsupported;
    uint64_t sample_serial;
    uint32_t budget_us;
    char text[CS_ST_COUNT][CS_ST_TEXT_MAX];
    int heap_percent;
    bool heap_bar;
    bool browser;
    /* The worker thread's rows: none on a device that gives no worker, and
     * its heap a bar where the worker has a heap of its own (a browser). */
    bool worker_rows;
    bool worker_heap_bar;
    int worker_heap_percent;
    /* The frames the chart and histogram draw, oldest first. */
    int frames;
    uint32_t work_us[CS_ST_FRAMES];
    uint32_t interval_us[CS_ST_FRAMES];
};
#endif

struct ClientSettingsState
{
    /* What the client is doing with the scaling settings, as last described.
     * on_frame_start rebuilds it and re-describes only when it moved -- a
     * window drag changes it without any setting changing. */
    char scaling_now[PORCELAIN_ROW_TEXT_MAX];
    /* Every display value the page shows, as last described. A value written
     * by someone else -- the cache's own settings panel, a preferences load --
     * moves no Porcelain input, so it is compared here instead. */
    char display_seen[PORCELAIN_ROW_TEXT_MAX];
    /* A pixel limit the listed options do not have, labelled for its row. */
    char pixel_limit_value[32];
    char pixel_limit_label[48];
    /* "Automatic" names what it resolved to, so its label is built per run. */
    char high_dpi_auto_label[64];
    /* The detected density, as last described. @see cs_high_dpi_now. */
    char high_dpi_now[PORCELAIN_ROW_TEXT_MAX];
    /* A renderer pick the client has not honoured, as last described. */
    char renderer_now[PORCELAIN_ROW_TEXT_MAX];
    /* "Default" names the renderer it stands for here, so it is built per
     * describe (TORIRS_DISPLAY_RENDERER_DEFAULT). */
    char renderer_default_label[64];
    /* The describe function is handed only its `user`, so the api travels
     * with the state rather than through a file-scope pointer. */
    struct ToriRS_Api* api;
    struct Porcelain* porcelain;
#if TORIRS_CLIENT_MONITOR
    struct ClientSettingsStatus status;
#endif
    /* The Telemetry rows: the module's last reading, taken with the Status
     * sample. */
    struct ToriRS_Telemetry telemetry;
};

static char const* const CS_SCALE_VALUE[] = {
    "100", "125", "150", "175", "200", "225", "250",
    "275", "300", "325", "350", "375", "400",
};

static char const* const CS_SCALE_LABEL[] = {
    "100%", "125%", "150%", "175%", "200%", "225%", "250%",
    "275%", "300%", "325%", "350%", "375%", "400%",
};

static char const* const CS_FILTER_VALUE[] = { "0", "1", "2" };
static char const* const CS_FILTER_LABEL[] = { "Nearest", "Linear", "Bicubic" };

/* Integer is not here: it changes the buffer as well as its placement, so it
 * is the Integer scaling toggle beside interface scaling. */
static char const* const CS_STRETCH_VALUE[] = { "0", "2", "3" };
static char const* const CS_STRETCH_LABEL[] = {
    "Keep aspect ratio",
    "Stretch to fill",
    "Don't stretch",
};

/* Common resolutions, smallest to largest by pixel count. The value is the
 * pair the two store options take; "0" clears both. A limit is a box the
 * render buffer fits inside keeping its own shape, so a 4:3 entry on a 16:9
 * window caps by width and a 16:9 one on an ultrawide caps by height. */
static char const* const CS_PIXEL_LIMIT_VALUE[CS_PIXEL_LIMIT_LISTED] = {
    "0",         "640x360",   "854x480",   "800x600",   "1024x768",
    "1280x720",  "1280x800",  "1366x768",  "1440x900",  "1600x900",
    "1680x1050", "1920x1080", "1920x1200", "2560x1440", "2560x1600",
    "3200x1800", "3840x2160", "5120x2880", "7680x4320",
};
static char const* const CS_PIXEL_LIMIT_LABEL[CS_PIXEL_LIMIT_LISTED] = {
    "Match window",
    "640x360 (360p)",
    "854x480 (480p)",
    "800x600 (SVGA)",
    "1024x768 (XGA)",
    "1280x720 (720p)",
    "1280x800 (WXGA)",
    "1366x768",
    "1440x900",
    "1600x900 (900p)",
    "1680x1050",
    "1920x1080 (1080p)",
    "1920x1200 (WUXGA)",
    "2560x1440 (1440p)",
    "2560x1600 (WQXGA)",
    "3200x1800",
    "3840x2160 (4K)",
    "5120x2880 (5K)",
    "7680x4320 (8K)",
};

/* Device option 34's values. Row 0's label is built at describe time. */
static char const* const CS_HIGH_DPI_VALUE[CS_HIGH_DPI_ROWS] = { "0", "1", "2" };
static char const* const CS_HIGH_DPI_LABEL[CS_HIGH_DPI_ROWS] = {
    "Automatic",
    "Device pixels",
    "Window points",
};
/* The resolved modes, by option value (1..2), as the readout names them. */
static char const* const CS_HIGH_DPI_NAME[CS_HIGH_DPI_ROWS] = {
    "automatic", "device pixels", "window points",
};

/* By TORIRS_RENDERER_*. A row's stable value is the store's: the kind + 1. */
/* kind + 1, one per kind: a short table left the WebGL and GLES3 kinds' values
 * NULL, so the browser's and the phone's renderer rows had nothing to pick. */
static char const* const CS_RENDERER_VALUE[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16", "17", "18", "19",
    "20", "21", "22", "23",
};
_Static_assert(
    sizeof(CS_RENDERER_VALUE) / sizeof(CS_RENDERER_VALUE[0]) == TORIRS_RENDERER_COUNT,
    "one renderer value per kind");
static char const* const CS_RENDERER_LABEL[TORIRS_RENDERER_COUNT] = TORIRS_RENDERER_LABELS;
/* RS_CS2_RENDERER_LAUNCH_DEFAULT: no pick saved. */
#define CS_RENDERER_DEFAULT_VALUE "0"


static char const* const CS_FRAME_FILTER_VALUE[] = { "0", "1", "2", "3" };
static char const* const CS_FRAME_FILTER_LABEL[] = {
    "Same as interface filter", "Nearest", "Linear", "Bicubic",
};

/* Named by cs_on_start, which opens the layer against this plugin's own
 * definition; the definition itself is at the foot of the file. */
extern struct ToriRS_PluginDef const TORIRS_PLUGIN_CLIENT_SETTINGS;

static int
cs_nearest_row(int value, int base, int step, int count)
{
    int row;
    assert(step > 0);
    assert(count > 0);
    row = (value - base + step / 2) / step;
    if( row < 0 ) row = 0;
    if( row >= count ) row = count - 1;
    return row;
}

static void
cs_static_options(
    struct ToriRS_SelectOption* out,
    char const* const* values,
    char const* const* labels,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        memset(&out[i], 0, sizeof(out[i]));
        out[i].struct_size = sizeof(out[i]);
        out[i].value = values[i];
        out[i].label = labels[i];
        out[i].enabled = true;
    }
}

static void
cs_pick_scale(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    int min = 0;
    (void)user;
    assert(api);
    assert(api->client);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_PICK )
        return;
    /* The read is the gate: a build with no ui-scale store has no row to pick
     * and no value to write. */
    if( api->client->display_get(api, TORIRS_DISPLAY_UI_SCALE, NULL, &min, NULL) )
        (void)api->client->display_set(api, TORIRS_DISPLAY_UI_SCALE, atoi(action->text));
}

static void
cs_pick_filter(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    int min = 0;
    (void)user;
    assert(api);
    assert(api->client);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_PICK )
        return;
    /* Offset from the store's own minimum, so the plugin never assumes the
     * enum's base. */
    if( api->client->display_get(api, TORIRS_DISPLAY_UI_SCALE_FILTER, NULL, &min, NULL) )
        (void)api->client->display_set(
            api, TORIRS_DISPLAY_UI_SCALE_FILTER, min + atoi(action->text));
}

/* A client-scaling select, written straight through: each row's stable value
 * IS the store's value, and the store clamps. */
static void
cs_pick_display(struct ToriRS_Api* api, int setting, struct PorcelainRowAction const* action)
{
    assert(api);
    assert(api->client);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_PICK )
        return;
    if( api->client->display_get(api, setting, NULL, NULL, NULL) )
        (void)api->client->display_set(api, setting, atoi(action->text));
}

/* Integer scaling on is stretch mode integer; off is keep aspect ratio, the
 * placement integer itself falls back to. */
static void
cs_toggle_integer_scaling(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    (void)user;
    assert(api);
    assert(api->client);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_TOGGLE )
        return;
    if( api->client->display_get(api, TORIRS_DISPLAY_STRETCH_MODE, NULL, NULL, NULL) )
        (void)api->client->display_set(
            api, TORIRS_DISPLAY_STRETCH_MODE, action->value ? CS_STRETCH_INTEGER : 0);
}

static void
cs_toggle_worker_thread(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    (void)user;
    assert(api);
    assert(api->client);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_TOGGLE )
        return;
    (void)api->client->display_set(api, TORIRS_DISPLAY_WORKER_THREAD, action->value ? 1 : 0);
}

static void
cs_pick_stretch(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    (void)user;
    cs_pick_display(api, TORIRS_DISPLAY_STRETCH_MODE, action);
}

/* "WxH" into its two halves; "0" is both 0. False for anything else. */
static bool
cs_parse_resolution(char const* text, int* out_w, int* out_h)
{
    char* end = NULL;
    long w;
    long h;

    assert(text);
    assert(out_w);
    assert(out_h);
    if( strcmp(text, "0") == 0 )
    {
        *out_w = 0;
        *out_h = 0;
        return true;
    }
    w = strtol(text, &end, 10);
    if( end == text || *end != 'x' || w <= 0 || w > INT32_MAX )
        return false;
    text = end + 1;
    h = strtol(text, &end, 10);
    if( end == text || *end != '\0' || h <= 0 || h > INT32_MAX )
        return false;
    *out_w = (int)w;
    *out_h = (int)h;
    return true;
}

static void
cs_pick_pixel_limit(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    int w = 0;
    int h = 0;

    (void)user;
    if( action->kind != TORIRS_PANEL_ACTION_PICK )
        return;
    /* Every value this row offers is one it wrote itself. */
    {
        bool const parsed = cs_parse_resolution(action->text, &w, &h);
        assert(parsed);
        (void)parsed;
    }
    if( !api->client->display_get(api, TORIRS_DISPLAY_MAX_PIXEL_WIDTH, NULL, NULL, NULL) ||
        !api->client->display_get(api, TORIRS_DISPLAY_MAX_PIXEL_HEIGHT, NULL, NULL, NULL) )
        return;
    /* Both in the same frame: the client applies the pair at its next sync. */
    (void)api->client->display_set(api, TORIRS_DISPLAY_MAX_PIXEL_WIDTH, w);
    (void)api->client->display_set(api, TORIRS_DISPLAY_MAX_PIXEL_HEIGHT, h);
}

static void
cs_pick_high_dpi(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    (void)user;
    cs_pick_display(api, TORIRS_DISPLAY_HIGH_DPI, action);
}

static void
cs_pick_frame_filter(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    (void)user;
    cs_pick_display(api, TORIRS_DISPLAY_FRAME_FILTER, action);
}

static bool
cs_display_value(struct ToriRS_Api* api, int setting, int* out)
{
    return api->client->display_get(api, setting, out, NULL, NULL);
}

/*
 * One sentence saying what the settings add up to right now: the layout and
 * the percent it really uses, the pixels rendered, the pixels shown, and why
 * the percent is not the one picked. This is how the interactions are made
 * visible rather than described -- pick Integer at 150% and the line says
 * 100%, and why.
 *
 * Empty when the client has not presented a frame yet.
 */
static void
cs_scaling_now(struct ToriRS_Api* api, char* out, size_t out_size)
{
    int layout_w = 0, layout_h = 0, render_w = 0, render_h = 0, output_w = 0, output_h = 0;
    int effective = 0, chosen = 0, adjusted = 0;
    int used;

    assert(api);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( !cs_display_value(api, TORIRS_DISPLAY_EFFECTIVE_UI_SCALE, &effective) ||
        !cs_display_value(api, TORIRS_DISPLAY_UI_SCALE, &chosen) ||
        !cs_display_value(api, TORIRS_DISPLAY_LAYOUT_WIDTH, &layout_w) ||
        !cs_display_value(api, TORIRS_DISPLAY_LAYOUT_HEIGHT, &layout_h) ||
        !cs_display_value(api, TORIRS_DISPLAY_RENDER_WIDTH, &render_w) ||
        !cs_display_value(api, TORIRS_DISPLAY_RENDER_HEIGHT, &render_h) ||
        !cs_display_value(api, TORIRS_DISPLAY_OUTPUT_WIDTH, &output_w) ||
        !cs_display_value(api, TORIRS_DISPLAY_OUTPUT_HEIGHT, &output_h) ||
        !cs_display_value(api, TORIRS_DISPLAY_SCALE_ADJUSTED, &adjusted) )
        return;

    /* Two sizes now: the world is drawn at the render size, and the interface
     * is laid out at the layout size and scaled into it. */
    used = snprintf(out, out_size, "Now: world %dx%d, interface %dx%d at %d%%, shown %dx%d.",
        render_w, render_h, layout_w, layout_h, effective, output_w, output_h);
    if( used < 0 || (size_t)used >= out_size )
        return;
    if( (adjusted & TORIRS_DISPLAY_ADJUSTED_LOWERED_TO_FIT) &&
        (adjusted & TORIRS_DISPLAY_ADJUSTED_LIMIT_RAISED) )
        used += snprintf(out + used, out_size - (size_t)used,
            " Lowered from %d%%: the render resolution cannot fit the frame.", chosen);
    else if( adjusted & TORIRS_DISPLAY_ADJUSTED_LOWERED_TO_FIT )
        used += snprintf(out + used, out_size - (size_t)used,
            " Lowered from %d%%: the screen cannot fit the frame.", chosen);
    else if( adjusted & TORIRS_DISPLAY_ADJUSTED_LIMIT_RAISED )
        used += snprintf(out + used, out_size - (size_t)used,
            " %d%% of the render resolution, not of the window.", chosen);
    else if( adjusted & TORIRS_DISPLAY_ADJUSTED_INTEGER_ROUNDED )
        used += snprintf(out + used, out_size - (size_t)used,
            " %d%% rounded down for integer scaling.", chosen);
    if( used < 0 || (size_t)used >= out_size )
        return;
    if( adjusted & TORIRS_DISPLAY_ADJUSTED_INTEGER_FELL_BACK )
        (void)snprintf(out + used, out_size - (size_t)used,
            " Window too small for integer scaling: keeping aspect.");
}

/*
 * The display the client detected and what HighDPI makes of it. Its own row
 * rather than a clause of the readout above, which is already near the row
 * text ceiling once it has a reason to give. Empty before a frame.
 */
static void
cs_high_dpi_now(struct ToriRS_Api* api, char* out, size_t out_size)
{
    int density = 0;
    int in_force = 0;

    assert(api);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( !cs_display_value(api, TORIRS_DISPLAY_DENSITY, &density) ||
        !cs_display_value(api, TORIRS_DISPLAY_HIGH_DPI_IN_FORCE, &in_force) )
        return;
    assert(in_force >= 1);
    assert(in_force < CS_HIGH_DPI_ROWS);
    (void)snprintf(out, out_size, "Display density %d.%02dx detected; using %s.", density / 100,
        density % 100, CS_HIGH_DPI_NAME[in_force]);
}

static void
cs_display_signature(struct ToriRS_Api* api, char* out, size_t out_size)
{
    size_t used = 0;

    assert(api);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    for( int setting = 0; setting <= TORIRS_DISPLAY_EFFECTIVE_UI_SCALE; setting++ )
    {
        /* The window mode stands in the readout's slot: it decides whether
         * Stretch mode is shown, and it moves without any setting moving. */
        int const read = setting == TORIRS_DISPLAY_EFFECTIVE_UI_SCALE ? TORIRS_DISPLAY_WINDOW_FIXED
                                                                      : setting;
        int value = -1;
        int wrote;
        if( !cs_display_value(api, read, &value) )
            value = -1;
        wrote = snprintf(out + used, out_size - used, "%d,", value);
        if( wrote < 0 || (size_t)wrote >= out_size - used )
            return;
        used += (size_t)wrote;
    }
    /* The renderer moves a frame after its pick, and on its own when a start
     * fails, so it is compared rather than assumed; Dual-core rides with it
     * (its row is shown or not by the renderer drawing). */
    for( int setting = TORIRS_DISPLAY_RENDERER; setting <= TORIRS_DISPLAY_DUAL_CORE; setting++ )
    {
        int value = -1;
        int wrote;
        if( !cs_display_value(api, setting, &value) )
            value = -1;
        wrote = snprintf(out + used, out_size - used, "%d,", value);
        if( wrote < 0 || (size_t)wrote >= out_size - used )
            return;
        used += (size_t)wrote;
    }
}

/* A select row whose stable values are the store's values. */
static void
cs_select_row(
    struct ToriRS_PorcelainDescribe* describe,
    struct ClientSettingsState* state,
    char const* key,
    char const* label,
    char const* selected,
    struct ToriRS_SelectOption const* options,
    int option_count,
    PorcelainRowActionFn on_action)
{
    struct PorcelainRow row;

    memset(&row, 0, sizeof(row));
    row.key = key;
    row.kind = PORCELAIN_ROW_SELECT;
    row.label = label;
    row.text = selected;
    row.options = options;
    row.option_count = option_count;
    row.on_action = on_action;
    row.user = state;
    Porcelain_Row(describe, &row);
}

/*
 * A renderer pick. The client swaps renderers between two frames and keeps
 * the game running, so there is nothing to wait for here: the row follows the
 * store, and the status line below it follows the renderer that came up.
 */
static void
cs_pick_renderer(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    struct ClientSettingsState* state = user;

    assert(api);
    assert(api->client);
    assert(state);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_PICK )
        return;
    /* The host refuses a renderer this lane cannot start; the control then
     * shows what was asked for until it is told otherwise. */
    if( api->client->display_set(api, TORIRS_DISPLAY_RENDERER, atoi(action->text)) != TORIRS_RESULT_OK )
    {
        api->core.log(api, "client-settings: renderer '%s' is not available", action->text);
        Porcelain_Restate(state->porcelain, CS_ID_RENDERER);
        return;
    }
    Porcelain_Note(state->porcelain, PORCELAIN_INPUT_EXPLICIT);
}

/* The app's or the page's low memory mode is on. */
static bool
cs_low_memory(void)
{
    char const* const low = getenv("TORIRS_LOW_MEMORY");

    return low && low[0] == '1';
}

/*
 * What stands between the pick and the renderer drawing, in a sentence. Empty
 * when the renderer drawing is the one picked.
 */
static void
cs_renderer_now(struct ToriRS_Api* api, char* out, size_t out_size)
{
    int request = 0;
    int active = 0;
    int refused = 0;

    assert(api);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( !cs_display_value(api, TORIRS_DISPLAY_RENDERER, &request) ||
        !cs_display_value(api, TORIRS_DISPLAY_RENDERER_ACTIVE, &active) ||
        !cs_display_value(api, TORIRS_DISPLAY_RENDERER_REFUSED, &refused) )
        return;
    assert(active >= 0);
    assert(active < TORIRS_RENDERER_COUNT);
    if( refused > 0 && refused == request && cs_low_memory() )
    {
        assert(refused <= TORIRS_RENDERER_COUNT);
        (void)snprintf(out, out_size, "Low memory mode draws in software. %s is back when it is off.",
            CS_RENDERER_LABEL[refused - 1]);
    }
    else if( refused > 0 && refused == request )
    {
        assert(refused <= TORIRS_RENDERER_COUNT);
        (void)snprintf(out, out_size, "Could not start %s. Using %s.",
            CS_RENDERER_LABEL[refused - 1], CS_RENDERER_LABEL[active]);
    }
    else if( request > 0 && request - 1 != active )
    {
        assert(request <= TORIRS_RENDERER_COUNT);
        (void)snprintf(out, out_size, "Switching to %s.", CS_RENDERER_LABEL[request - 1]);
    }
}

/*
 * The Renderer row: Default, then every renderer this lane can start, and
 * nothing when that is only the one already drawing -- a choice of one is not
 * a setting.
 *
 * Default (value 0) is not a renderer of its own: it is "whatever this launch
 * would pick with no pick saved" -- the launch flag's, else the lane's default
 * (render/renderer_launch.h) -- and it is named after the renderer it stands
 * for on this device. Choosing it clears the saved pick; the next launch with
 * no flag starts the lane's default.
 */
static void
cs_renderer_row(
    struct ToriRS_PorcelainDescribe* describe,
    struct ClientSettingsState* state,
    struct ToriRS_Api* api,
    struct ToriRS_SelectOption* options)
{
    int request = 0;
    int active = 0;
    int available = 0;
    int default_kind = -1;
    int count = 0;
    int kinds = 0;
    char const* selected = NULL;

    if( !cs_display_value(api, TORIRS_DISPLAY_RENDERER, &request) ||
        !cs_display_value(api, TORIRS_DISPLAY_RENDERER_ACTIVE, &active) ||
        !cs_display_value(api, TORIRS_DISPLAY_RENDERERS_AVAILABLE, &available) )
        return;
    assert(active >= 0);
    assert(active < TORIRS_RENDERER_COUNT);
    if( cs_display_value(api, TORIRS_DISPLAY_RENDERER_DEFAULT, &default_kind) && default_kind >= 0 &&
        default_kind < TORIRS_RENDERER_COUNT )
        (void)snprintf(state->renderer_default_label, sizeof(state->renderer_default_label), "Default (%s)",
            CS_RENDERER_LABEL[default_kind]);
    else
        (void)snprintf(state->renderer_default_label, sizeof(state->renderer_default_label), "Default");
    memset(&options[count], 0, sizeof(options[count]));
    options[count].struct_size = sizeof(options[count]);
    options[count].value = CS_RENDERER_DEFAULT_VALUE;
    options[count].label = state->renderer_default_label;
    options[count].enabled = true;
    count++;
    if( request == 0 )
        selected = CS_RENDERER_DEFAULT_VALUE;
    for( int kind = 0; kind < TORIRS_RENDERER_COUNT; kind++ )
    {
        if( !(available & (1 << kind)) )
            continue;
        memset(&options[count], 0, sizeof(options[count]));
        options[count].struct_size = sizeof(options[count]);
        options[count].value = CS_RENDERER_VALUE[kind];
        options[count].label = CS_RENDERER_LABEL[kind];
        options[count].enabled = true;
        count++;
        kinds++;
        if( kind + 1 == request )
            selected = CS_RENDERER_VALUE[kind];
    }
    if( kinds < 2 )
        return;
    /* A saved pick this lane does not offer: show what is drawing. */
    if( !selected )
        selected = CS_RENDERER_VALUE[active];
    cs_select_row(describe, state, CS_ID_RENDERER, "Renderer", selected, options, count,
        cs_pick_renderer);

    cs_renderer_now(api, state->renderer_now, sizeof(state->renderer_now));
    if( state->renderer_now[0] )
    {
        struct PorcelainRow row;
        memset(&row, 0, sizeof(row));
        row.key = CS_ID_RENDERER_NOW;
        row.kind = PORCELAIN_ROW_LABEL;
        row.text = state->renderer_now;
        Porcelain_Row(describe, &row);
    }
}

static void
cs_toggle_dual_core(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    (void)user;
    assert(api);
    assert(api->client);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_TOGGLE )
        return;
    (void)api->client->display_set(api, TORIRS_DISPLAY_DUAL_CORE, action->value ? 1 : 0);
}

/*
 * The Dual-core row: the world's per-model stage on a second CPU core. Only
 * under a renderer that honours it -- Android's two painters -- because a
 * toggle that changes nothing is a setting lying about itself. It applies at
 * the next frame, with no restart.
 */
static void
cs_dual_core_row(
    struct ToriRS_PorcelainDescribe* describe,
    struct ClientSettingsState* state,
    struct ToriRS_Api* api)
{
    struct PorcelainRow row;
    int active = 0;
    int value = 0;

    assert(describe);
    assert(state);
    assert(api);
    if( !cs_display_value(api, TORIRS_DISPLAY_RENDERER_ACTIVE, &active) ||
        !cs_display_value(api, TORIRS_DISPLAY_DUAL_CORE, &value) )
        return;
    if( active != TORIRS_RENDERER_GLES2 && active != TORIRS_RENDERER_GLES3 )
        return;
    memset(&row, 0, sizeof(row));
    row.key = CS_ID_DUAL_CORE;
    row.kind = PORCELAIN_ROW_TOGGLE;
    /* "renderer": it is the renderer's own stage thread, not the Worker
     * thread row's platform worker (device option 38). */
    row.label = "Dual-core renderer";
    row.value = value != 0;
    row.on_action = cs_toggle_dual_core;
    row.user = state;
    Porcelain_Row(describe, &row);
}

/* The index of `value` among `values`, or -1. */
static int
cs_value_row(char const* const* values, int count, int value)
{
    char text[16];
    snprintf(text, sizeof(text), "%d", value);
    for( int i = 0; i < count; i++ )
        if( strcmp(values[i], text) == 0 ) return i;
    return -1;
}

/* ------------------------------------------------------------------------ */
/* Telemetry                                                                */
/* ------------------------------------------------------------------------ */

/* The module's reading, taken with the Status sample (and once when the page
 * is described, so the toggle shows the master as it is). */
static void
cs_telemetry_read(struct ToriRS_Api* api, struct ClientSettingsState* state)
{
    assert(api);
    assert(api->client);
    assert(api->client->telemetry);
    assert(state);
    memset(&state->telemetry, 0, sizeof(state->telemetry));
    state->telemetry.struct_size = sizeof(state->telemetry);
    api->client->telemetry(api, &state->telemetry);
}

#if TORIRS_CLIENT_MONITOR
static void
cs_status_follow(struct ToriRS_Api* api, struct ClientSettingsState* state);
static bool
cs_monitor_allowed(struct ClientSettingsState const* state);
#endif

static void
cs_toggle_telemetry(struct ToriRS_Api* api, void* user, struct PorcelainRowAction const* action)
{
    struct ClientSettingsState* state = user;
    assert(api);
    assert(api->client);
    assert(state);
    assert(action);
    if( action->kind != TORIRS_PANEL_ACTION_TOGGLE )
        return;
    (void)api->client->telemetry_set(api, -1, action->value != 0);
    cs_telemetry_read(api, state);
#if TORIRS_CLIENT_MONITOR
    cs_status_follow(api, state);
#endif
    Porcelain_Note(state->porcelain, PORCELAIN_INPUT_EXPLICIT);
}

/*
 * The Telemetry rows, below Status: three, because the page is at the host's
 * 48-control budget (TORIRS_PLUGIN_WIDGETS_MAX) on a browser with a worker.
 * The master's toggle; what the module costs and says, its own estimate, in
 * one row; and the sources that cost the most. Every source's figures are
 * the agent API's `telemetry` verb. Not compiled in: one row saying so.
 */
static void
cs_telemetry_describe(struct ToriRS_PorcelainDescribe* describe, struct ClientSettingsState* state)
{
    struct ToriRS_Telemetry const* t = &state->telemetry;
    struct PorcelainRow row;

    if( !t->compiled )
    {
        memset(&row, 0, sizeof(row));
        row.key = "tel_none";
        row.kind = PORCELAIN_ROW_LABEL;
        row.text = "Telemetry not compiled in";
        Porcelain_Row(describe, &row);
        return;
    }
    memset(&row, 0, sizeof(row));
    row.key = "tel_master";
    row.kind = PORCELAIN_ROW_TOGGLE;
    row.label = "Telemetry";
    row.value = t->on;
    row.on_action = cs_toggle_telemetry;
    row.user = state;
    Porcelain_Row(describe, &row);

    memset(&row, 0, sizeof(row));
    row.key = "tel_cost";
    row.kind = PORCELAIN_ROW_KEY_VALUE;
    row.label = "Telemetry cost";
    row.text = !t->on ? "off" : t->rated ? t->cost : "-";
    Porcelain_Row(describe, &row);

    memset(&row, 0, sizeof(row));
    row.key = "tel_heaviest";
    row.kind = PORCELAIN_ROW_KEY_VALUE;
    row.label = "Heaviest";
    row.text = !t->on ? "off" : t->rated ? t->heaviest : "-";
    Porcelain_Row(describe, &row);
}

/* ------------------------------------------------------------------------ */
/* Status                                                                   */
/* ------------------------------------------------------------------------ */

#if TORIRS_CLIENT_MONITOR

static char const* const CS_ST_LABEL[CS_ST_COUNT] = {
    "Frame rate",   "Frame work", "Renderer", "GPU",     "Driver",   "Context",  "GPU memory (ours)",
    "Busy",         "Heap (ToriMem)", "Largest", "Then", "Then", "Process", "JS heap", "Memory class",
    "Network",      "State", "Busy", "Heap", "Store reads", "Opens", "Restarts, lost", "Decompress",
    "Audio",
};
static char const* const CS_ST_KEY[CS_ST_COUNT] = {
    "st_fps",   "st_work",  "st_renderer", "st_gpu",     "st_driver",  "st_context", "st_gpu_mem", "st_busy",
    "st_heap",  "st_grp_a", "st_grp_b",    "st_grp_c",   "st_process", "st_js_heap", "st_mem_class", "st_net",
    "st_w_state", "st_w_busy", "st_w_heap", "st_w_store", "st_w_opens", "st_w_restarts", "st_w_decode",
    "st_audio",
};
#define CS_ST_CHART_KEY "st_chart"

/* Why a figure has no number, in the words the row uses. */
static char const*
cs_status_why(int state)
{
    switch( state )
    {
    case TORIRS_MONITOR_NOT_ON_RENDERER:
        return "n/a on this renderer";
    case TORIRS_MONITOR_NOT_IN_BROWSER:
        return "n/a in this browser";
    case TORIRS_MONITOR_NOT_ON_PLATFORM:
        return "n/a on this platform";
    case TORIRS_MONITOR_NOT_YET:
        return "-";
    default:
        assert(!"a known figure has no reason to give");
        return "-";
    }
}

/* Bytes as megabytes: one decimal under ten. */
static void
cs_status_mb(char* out, size_t size, uint64_t bytes)
{
    double const mb = (double)bytes / (1024.0 * 1024.0);
    if( mb < 10.0 )
        snprintf(out, size, "%.1f", mb);
    else
        snprintf(out, size, "%.0f", mb);
}

/* A rate: bytes a second under a kilobyte, where a game's idle traffic
 * lives (a chat line is twenty bytes), kilobytes with a decimal above. */
static void
cs_status_rate(char* out, size_t size, uint32_t bytes_per_s)
{
    if( bytes_per_s < 1024u )
        snprintf(out, size, "%u B/s", bytes_per_s);
    else
        snprintf(out, size, "%.1f KB/s", bytes_per_s / 1024.0);
}

/* Microseconds as milliseconds: one decimal under 100. */
static void
cs_status_ms(char* out, size_t size, uint32_t us)
{
    if( us < 100000u )
        snprintf(out, size, "%.1f", us / 1000.0);
    else
        snprintf(out, size, "%u", (us + 500u) / 1000u);
}

/* `n` ToriMem subsystems from `first`, "scene 180, render 96 MB". */
static void
cs_status_groups(char* out, size_t size, struct ToriRS_ClientMonitor const* m, int first, int n)
{
    size_t used = 0;

    out[0] = '\0';
    for( int i = first; i < first + n && i < m->group_count && used < size; i++ )
    {
        char mb[16];
        int wrote;
        cs_status_mb(mb, sizeof(mb), m->groups[i].live_bytes);
        wrote = snprintf(out + used, size - used, "%s%s %s", used ? ", " : "", m->groups[i].name, mb);
        if( wrote < 0 || (size_t)wrote >= size - used )
            break;
        used += (size_t)wrote;
    }
    if( used == 0 )
        snprintf(out, size, "-");
    else if( used + 3 < size )
        snprintf(out + used, size - used, " MB");
}

/* A worker figure: "last: " ahead of what a lost worker said, the reason
 * where there is no number. */
static void
cs_status_worker_row(struct ClientSettingsStatus* st, int row, bool stale, int state, char const* text)
{
    if( state == TORIRS_MONITOR_KNOWN )
        snprintf(st->text[row], CS_ST_TEXT_MAX, "%s%s", stale ? "last: " : "", text);
    else
        snprintf(st->text[row], CS_ST_TEXT_MAX, "%s", cs_status_why(state));
}

/* The worker thread's rows. */
static void
cs_status_worker(struct ClientSettingsStatus* st, struct ToriRS_ClientMonitor const* m)
{
    char text[CS_ST_TEXT_MAX];
    char a[16];
    char b[16];
    bool const stale = m->worker_stale;

    st->worker_rows = m->worker_state != TORIRS_MONITOR_WORKER_NONE;
    switch( m->worker_state )
    {
    case TORIRS_MONITOR_WORKER_NONE:
        snprintf(st->text[CS_ST_W_STATE], CS_ST_TEXT_MAX, "no worker on this device");
        return;
    case TORIRS_MONITOR_WORKER_NOT_STARTED:
        snprintf(st->text[CS_ST_W_STATE], CS_ST_TEXT_MAX, "not started");
        break;
    case TORIRS_MONITOR_WORKER_STARTING:
        snprintf(st->text[CS_ST_W_STATE], CS_ST_TEXT_MAX, "starting");
        break;
    case TORIRS_MONITOR_WORKER_LOST:
        snprintf(st->text[CS_ST_W_STATE], CS_ST_TEXT_MAX, "lost");
        break;
    default:
        assert(m->worker_state == TORIRS_MONITOR_WORKER_RUNNING);
        if( m->worker_jobs_state == TORIRS_MONITOR_KNOWN )
            snprintf(st->text[CS_ST_W_STATE], CS_ST_TEXT_MAX, "running, %d job%s", m->worker_jobs,
                m->worker_jobs == 1 ? "" : "s");
        else
            snprintf(st->text[CS_ST_W_STATE], CS_ST_TEXT_MAX, "running");
        break;
    }
    {
        char busy[24];
        char cpu[32];
        if( m->worker_busy_state == TORIRS_MONITOR_KNOWN )
            snprintf(busy, sizeof(busy), "%u%%", (m->worker_busy_permille + 5u) / 10u);
        else
            snprintf(busy, sizeof(busy), "%s", cs_status_why(m->worker_busy_state));
        if( m->worker_cpu_state == TORIRS_MONITOR_KNOWN )
            snprintf(cpu, sizeof(cpu), "%u%%", (m->worker_cpu_permille + 5u) / 10u);
        else
            snprintf(cpu, sizeof(cpu), "%s", cs_status_why(m->worker_cpu_state));
        snprintf(text, sizeof(text), "%s, CPU %s", busy, cpu);
        /* Two figures with reasons of their own: the row says both. */
        snprintf(st->text[CS_ST_W_BUSY], CS_ST_TEXT_MAX, "%s%s", stale ? "last: " : "", text);
    }
    st->worker_heap_percent = 0;
    if( m->worker_heap_state == TORIRS_MONITOR_KNOWN )
    {
        cs_status_mb(a, sizeof(a), m->worker_heap_in_use_bytes);
        if( m->worker_heap_size_state == TORIRS_MONITOR_KNOWN && m->worker_heap_size_bytes > 0 )
        {
            uint64_t const pct = m->worker_heap_in_use_bytes * 100u / m->worker_heap_size_bytes;
            cs_status_mb(b, sizeof(b), m->worker_heap_size_bytes);
            snprintf(text, sizeof(text), "%s of %s MB", a, b);
            st->worker_heap_percent = pct > 100u ? 100 : (int)pct;
        }
        else
            /* Natively the worker's blocks are the process's heap's: no size
             * of its own to set them against. */
            snprintf(text, sizeof(text), "%s MB (size n/a on this OS)", a);
        cs_status_worker_row(st, CS_ST_W_HEAP, stale, TORIRS_MONITOR_KNOWN, text);
    }
    else
        cs_status_worker_row(st, CS_ST_W_HEAP, stale, m->worker_heap_state, "");
    if( m->worker_store_state == TORIRS_MONITOR_KNOWN )
        snprintf(text, sizeof(text), "%u/s, %u not resident", m->worker_store_reads_per_s, m->worker_store_misses);
    cs_status_worker_row(st, CS_ST_W_STORE, stale, m->worker_store_state, text);
    if( m->worker_tasks_state == TORIRS_MONITOR_KNOWN )
    {
        snprintf(text, sizeof(text), "%d thread, %d inline", m->worker_opens_thread, m->worker_opens_inline);
        cs_status_worker_row(st, CS_ST_W_OPENS, false, TORIRS_MONITOR_KNOWN, text);
        snprintf(text, sizeof(text), "%d, %d", m->worker_restarts, m->worker_lost);
        cs_status_worker_row(st, CS_ST_W_RESTARTS, false, TORIRS_MONITOR_KNOWN, text);
    }
    else
    {
        snprintf(st->text[CS_ST_W_OPENS], CS_ST_TEXT_MAX, "no task service");
        snprintf(st->text[CS_ST_W_RESTARTS], CS_ST_TEXT_MAX, "no task service");
    }
    if( m->worker_decode_state == TORIRS_MONITOR_KNOWN )
    {
        snprintf(text, sizeof(text), "sent %u, answered %u", m->worker_decode_sent, m->worker_decode_answered);
        cs_status_worker_row(st, CS_ST_W_DECODE, false, TORIRS_MONITOR_KNOWN, text);
    }
    else
        snprintf(st->text[CS_ST_W_DECODE], CS_ST_TEXT_MAX, "none sent");
}

/* The sample, as the rows say it. */
static void
cs_status_format(struct ClientSettingsStatus* st, struct ToriRS_ClientMonitor const* m)
{
    char a[16];
    char b[16];

    assert(st);
    assert(m);
    st->budget_us = m->budget_us;
    st->browser = m->js_heap_state != TORIRS_MONITOR_ABSENT;
    snprintf(st->text[CS_ST_FPS], CS_ST_TEXT_MAX, "%d fps", m->fps);
    if( m->frames > 0 )
    {
        /* Tenths under 100 ms; whole milliseconds above, so a boot's 2 s
         * frame still fits the row. */
        char avg[16];
        char p99[16];
        char max[16];
        cs_status_ms(avg, sizeof(avg), m->work_mean_us);
        cs_status_ms(p99, sizeof(p99), m->work_p99_us);
        cs_status_ms(max, sizeof(max), m->work_max_us);
        snprintf(st->text[CS_ST_WORK], CS_ST_TEXT_MAX, "%s avg, %s p99, %s max ms", avg, p99, max);
    }
    else
        snprintf(st->text[CS_ST_WORK], CS_ST_TEXT_MAX, "-");
    {
        static char const* const labels[TORIRS_RENDERER_COUNT] = TORIRS_RENDERER_LABELS;
        assert(m->renderer >= 0);
        assert(m->renderer < TORIRS_RENDERER_COUNT);
        snprintf(st->text[CS_ST_RENDERER], CS_ST_TEXT_MAX, "%s", labels[m->renderer]);
    }
    /* Each cut to what one row holds beside its label: a driver's strings run
     * to sixty bytes and more. */
    if( m->gpu_state == TORIRS_MONITOR_KNOWN )
    {
        snprintf(st->text[CS_ST_GPU], CS_ST_TEXT_MAX, "%.38s", m->gpu);
        snprintf(st->text[CS_ST_DRIVER], CS_ST_TEXT_MAX, "%.38s", m->gpu_version);
    }
    else
    {
        snprintf(st->text[CS_ST_GPU], CS_ST_TEXT_MAX, "%s", cs_status_why(m->gpu_state));
        snprintf(st->text[CS_ST_DRIVER], CS_ST_TEXT_MAX, "%s", cs_status_why(m->gpu_state));
    }
    {
        static char const* const context[] = { "none (software)", "live", "lost", "fell back to software" };
        assert(m->context >= 0);
        assert(m->context < (int)(sizeof(context) / sizeof(context[0])));
        snprintf(st->text[CS_ST_CONTEXT], CS_ST_TEXT_MAX, "%s", context[m->context]);
    }
    if( m->gpu_bytes_state == TORIRS_MONITOR_KNOWN )
    {
        cs_status_mb(a, sizeof(a), m->gpu_bytes);
        snprintf(st->text[CS_ST_GPU_MEMORY], CS_ST_TEXT_MAX, "%s MB", a);
    }
    else
        snprintf(st->text[CS_ST_GPU_MEMORY], CS_ST_TEXT_MAX, "%s", cs_status_why(m->gpu_bytes_state));
    {
        char busy[24];
        char cpu[32];
        if( m->busy_state == TORIRS_MONITOR_KNOWN )
            snprintf(busy, sizeof(busy), "%u%%", (m->busy_permille + 5u) / 10u);
        else
            snprintf(busy, sizeof(busy), "%s", cs_status_why(m->busy_state));
        if( m->cpu_state == TORIRS_MONITOR_KNOWN )
            snprintf(cpu, sizeof(cpu), "%u%%", (m->cpu_permille + 5u) / 10u);
        else
            snprintf(cpu, sizeof(cpu), "%s", cs_status_why(m->cpu_state));
        snprintf(st->text[CS_ST_BUSY], CS_ST_TEXT_MAX, "%s, CPU %s", busy, cpu);
    }
    cs_status_mb(a, sizeof(a), m->heap_in_use_bytes);
    st->heap_bar = m->heap_size_state == TORIRS_MONITOR_KNOWN && m->heap_size_bytes > 0;
    if( st->heap_bar )
    {
        uint64_t pct = m->heap_in_use_bytes * 100u / m->heap_size_bytes;
        cs_status_mb(b, sizeof(b), m->heap_size_bytes);
        snprintf(st->text[CS_ST_HEAP], CS_ST_TEXT_MAX, "%s of %s MB", a, b);
        st->heap_percent = pct > 100u ? 100 : (int)pct;
    }
    else
    {
        /* In use, and no bar: no heap size to put it against here. */
        snprintf(st->text[CS_ST_HEAP], CS_ST_TEXT_MAX, "%s MB (size n/a on this OS)", a);
        st->heap_percent = 0;
    }
    /* Two a row: the names and figures of three do not fit the page's 320. */
    cs_status_groups(st->text[CS_ST_GROUPS_A], CS_ST_TEXT_MAX, m, 0, 2);
    cs_status_groups(st->text[CS_ST_GROUPS_B], CS_ST_TEXT_MAX, m, 2, 2);
    cs_status_groups(st->text[CS_ST_GROUPS_C], CS_ST_TEXT_MAX, m, 4, 2);
    if( m->process_state == TORIRS_MONITOR_KNOWN )
    {
        cs_status_mb(a, sizeof(a), m->process_bytes);
        snprintf(st->text[CS_ST_PROCESS], CS_ST_TEXT_MAX, st->browser ? "%s MB wasm memory" : "%s MB resident", a);
    }
    else
        snprintf(st->text[CS_ST_PROCESS], CS_ST_TEXT_MAX, "%s", cs_status_why(m->process_state));
    if( m->js_heap_state == TORIRS_MONITOR_KNOWN )
    {
        cs_status_mb(a, sizeof(a), m->js_heap_bytes);
        snprintf(st->text[CS_ST_JS_HEAP], CS_ST_TEXT_MAX, "%s MB", a);
    }
    else if( m->js_heap_state != TORIRS_MONITOR_ABSENT )
        snprintf(st->text[CS_ST_JS_HEAP], CS_ST_TEXT_MAX, "%s", cs_status_why(m->js_heap_state));
    {
        /* The page's low-memory decision (torirs_host.js lowMemoryDecide),
         * and why. */
        char const* why = getenv("TORIRS_LOW_MEMORY_WHY");
        if( cs_low_memory() )
            snprintf(st->text[CS_ST_MEM_CLASS], CS_ST_TEXT_MAX, "low (%s)", why && why[0] ? why : "set");
        else
            snprintf(st->text[CS_ST_MEM_CLASS], CS_ST_TEXT_MAX, "normal%s%s%s", why && why[0] ? " (" : "",
                why && why[0] ? why : "", why && why[0] ? ")" : "");
    }
    if( m->net_state == TORIRS_MONITOR_KNOWN )
    {
        cs_status_rate(a, sizeof(a), m->net_in_bytes_per_s);
        cs_status_rate(b, sizeof(b), m->net_out_bytes_per_s);
        snprintf(st->text[CS_ST_NETWORK], CS_ST_TEXT_MAX, "in %s, out %s", a, b);
    }
    else if( m->net_state == TORIRS_MONITOR_ABSENT )
        snprintf(st->text[CS_ST_NETWORK], CS_ST_TEXT_MAX, "no connection");
    else
        snprintf(st->text[CS_ST_NETWORK], CS_ST_TEXT_MAX, "%s", cs_status_why(m->net_state));
    cs_status_worker(st, m);
    if( m->audio_state == TORIRS_MONITOR_KNOWN )
        snprintf(st->text[CS_ST_AUDIO], CS_ST_TEXT_MAX, "%d voices, %d dropped, %d stolen", m->audio_voices,
            m->audio_dropped_frames, m->audio_stolen_voices);
    else if( m->audio_state == TORIRS_MONITOR_ABSENT )
        snprintf(st->text[CS_ST_AUDIO], CS_ST_TEXT_MAX, "no audio");
    else
        snprintf(st->text[CS_ST_AUDIO], CS_ST_TEXT_MAX, "no audio device");
}

/* Every row "-" until the first sample. The two facts that decide the row
 * SET -- a heap bar or a plain row, a JS heap row or none -- are this lane's,
 * so they are known now rather than learnt at the first sample, which would
 * make the first open a rebuild. The sample still has the last word. */
static void
cs_status_blank(struct ClientSettingsStatus* st)
{
    assert(st);
    for( int i = 0; i < CS_ST_COUNT; i++ )
        snprintf(st->text[i], CS_ST_TEXT_MAX, "-");
#if defined(_WIN32) || defined(__APPLE__)
    st->heap_bar = false;
#else
    st->heap_bar = true;
#endif
#if defined(__EMSCRIPTEN__)
    st->browser = true;
    st->worker_heap_bar = true;
#else
    st->browser = false;
    st->worker_heap_bar = false;
#endif
    /* Until the first sample says this device has none. */
    st->worker_rows = true;
}

/* The 500 ms sample: the monitor, the frames, and a re-describe. Porcelain
 * compares every row and sets only the ones that moved; the chart's paint key
 * is the sample, so the well repaints once a sample. */
static void
cs_status_tick(struct ToriRS_Api* api, void* user, uint64_t elapsed_ms)
{
    struct ClientSettingsState* state = user;
    struct ClientSettingsStatus* st;
    struct ToriRS_ClientMonitor m;

    (void)elapsed_ms;
    assert(api);
    assert(state);
    st = &state->status;
    assert(st->armed);
    memset(&m, 0, sizeof(m));
    m.struct_size = sizeof(m);
    api->client->monitor(api, &m);
    st->sample_serial = m.sample_serial;
    cs_status_format(st, &m);
    st->frames = api->client->frame_history(api, st->work_us, st->interval_us, CS_ST_FRAMES);
    cs_telemetry_read(api, state);
    Porcelain_Note(state->porcelain, PORCELAIN_INPUT_EXPLICIT);
    /* Telemetry turned off elsewhere (the agent API): stop at this sample. */
    if( !cs_monitor_allowed(state) )
        cs_status_follow(api, state);
}

/* The monitor is telemetry's client_monitor source: sampled only while the
 * master and the source are on. */
static bool
cs_monitor_allowed(struct ClientSettingsState const* state)
{
    struct ToriRS_Telemetry const* t = &state->telemetry;
    if( !t->compiled || !t->on )
        return false;
    for( int i = 0; i < t->source_count && i < TORIRS_TELEMETRY_SOURCES_MAX; i++ )
        if( strcmp(t->sources[i].name, "client_monitor") == 0 )
            return t->sources[i].on;
    return false;
}

/*
 * The monitor follows the page and the telemetry: armed, sampled now and then
 * every 500 ms while the page is shown and telemetry lets it; otherwise
 * cancelled and disarmed, so a closed page -- or telemetry off -- leaves no
 * timer, no twin and no sample.
 */
static void
cs_status_follow(struct ToriRS_Api* api, struct ClientSettingsState* state)
{
    struct ClientSettingsStatus* st = &state->status;
    bool const want = st->shown && cs_monitor_allowed(state);
    bool const off = st->shown && !cs_monitor_allowed(state);

    if( off != st->telemetry_off )
    {
        st->telemetry_off = off;
        Porcelain_Note(state->porcelain, PORCELAIN_INPUT_EXPLICIT);
    }
    if( want && !st->armed && !st->unsupported )
    {
        if( api->client->monitor_arm(api, true) != TORIRS_RESULT_OK )
        {
            st->unsupported = true;
            Porcelain_Note(state->porcelain, PORCELAIN_INPUT_EXPLICIT);
            return;
        }
        st->armed = true;
        cs_status_tick(api, state, 0);
        Porcelain_EveryMs(state->porcelain, CS_ST_SAMPLE_MS, cs_status_tick, state);
    }
    else if( !want && st->armed )
    {
        Porcelain_CancelEvery(state->porcelain, cs_status_tick, state);
        (void)api->client->monitor_arm(api, false);
        st->armed = false;
    }
}

static void
cs_on_panel_shown(struct ToriRS_Api* api, void* state_ptr, bool shown)
{
    struct ClientSettingsState* state = state_ptr;

    assert(api);
    assert(state);
    state->status.shown = shown;
    if( shown )
        cs_telemetry_read(api, state);
    cs_status_follow(api, state);
}

/* The colour of a frame's bar: over budget amber, over twice red. */
static uint32_t
cs_status_bar_rgb(uint32_t work_us, uint32_t budget_us)
{
    if( work_us > 2u * budget_us )
        return 0xD0524Au;
    if( work_us > budget_us )
        return 0xE0A040u;
    return 0x6FB36Fu;
}

/*
 * The chart: the last 240 frames, right-aligned, work solid over a lighter
 * interval behind it; the frame budget ruled across; the histogram of the
 * whole history down the right edge on the same scale. At most 60 columns
 * of two rects, 12 histogram rects and two lines.
 */
static void
cs_status_paint(struct ToriRS_Api* api, void* user, char const* key, struct ToriRS_Graphics* draw)
{
    struct ClientSettingsState* state = user;
    struct ClientSettingsStatus* st;
    struct ToriRS_DrawContext context = { .struct_size = sizeof(context) };
    uint32_t budget;
    uint32_t scale;
    uint32_t window_max = 0;
    int w;
    int h;
    int chart_w;
    int first;
    int shown;
    int columns;
    int per;
    int col_w;
    int x0;
    uint32_t bins[CS_ST_BINS];
    uint32_t bin_max = 0;

    (void)api;
    (void)key;
    assert(state);
    assert(draw);
    st = &state->status;
    if( !draw->context(draw, &context) || context.bounds.width <= CS_ST_HIST_W + 8 || context.bounds.height <= 0 )
        return;
    w = context.bounds.width;
    h = context.bounds.height;
    chart_w = w - CS_ST_HIST_W - 2;
    budget = st->budget_us > 0 ? st->budget_us : 16667u;
    shown = st->frames < CS_ST_CHART_FRAMES ? st->frames : CS_ST_CHART_FRAMES;
    first = st->frames - shown;
    for( int i = first; i < st->frames; i++ )
    {
        if( st->work_us[i] > window_max )
            window_max = st->work_us[i];
        if( st->interval_us[i] > window_max )
            window_max = st->interval_us[i];
    }
    /* Twice the budget, stepping to four and eight times when the window's
     * worst frame would leave the top. */
    scale = 2u * budget;
    if( window_max > scale )
        scale = 4u * budget;
    if( window_max > scale )
        scale = 8u * budget;

    columns = chart_w < CS_ST_CHART_COLUMNS ? chart_w : CS_ST_CHART_COLUMNS;
    per = shown > 0 ? (shown + columns - 1) / columns : 1;
    col_w = chart_w / columns;
    if( col_w < 1 )
        col_w = 1;
    x0 = chart_w - ((shown + per - 1) / per) * col_w;
    for( int c = 0; c * per < shown; c++ )
    {
        uint32_t work = 0;
        uint32_t interval = 0;
        int bar_h;
        int back_h;
        for( int i = first + c * per; i < first + (c + 1) * per && i < st->frames; i++ )
        {
            if( st->work_us[i] > work )
                work = st->work_us[i];
            if( st->interval_us[i] > interval )
                interval = st->interval_us[i];
        }
        back_h = (int)((uint64_t)(interval < scale ? interval : scale) * (uint64_t)h / scale);
        bar_h = (int)((uint64_t)(work < scale ? work : scale) * (uint64_t)h / scale);
        if( back_h > 0 )
            draw->rect(draw, (struct ToriRS_Rect){ x0 + c * col_w, h - back_h, col_w > 1 ? col_w - 1 : 1, back_h },
                0x46505Cu, 255);
        if( bar_h > 0 )
            draw->rect(draw, (struct ToriRS_Rect){ x0 + c * col_w, h - bar_h, col_w > 1 ? col_w - 1 : 1, bar_h },
                cs_status_bar_rgb(work, budget), 255);
    }
    {
        int const y = h - (int)((uint64_t)budget * (uint64_t)h / scale);
        draw->line(draw, 0, y, chart_w, y, 0xC8C8C8u, 160);
    }

    memset(bins, 0, sizeof(bins));
    for( int i = 0; i < st->frames; i++ )
    {
        uint64_t bin = (uint64_t)st->work_us[i] * CS_ST_BINS / scale;
        if( bin >= CS_ST_BINS )
            bin = CS_ST_BINS - 1;
        bins[bin]++;
    }
    for( int b = 0; b < CS_ST_BINS; b++ )
        if( bins[b] > bin_max )
            bin_max = bins[b];
    draw->line(draw, chart_w + 1, 0, chart_w + 1, h, 0x5A6470u, 255);
    for( int b = 0; b < CS_ST_BINS && bin_max > 0; b++ )
    {
        int const y0 = h - (b + 1) * h / CS_ST_BINS;
        int const y1 = h - b * h / CS_ST_BINS;
        int const bw = (int)((uint64_t)bins[b] * CS_ST_HIST_W / bin_max);
        uint32_t const mid_us = (uint32_t)(((uint64_t)b * 2u + 1u) * scale / (2u * CS_ST_BINS));
        if( bw > 0 && y1 > y0 )
            draw->rect(draw, (struct ToriRS_Rect){ chart_w + 2, y0, bw, y1 - y0 }, cs_status_bar_rgb(mid_us, budget),
                200);
    }
}

/* The Status rows, below the inputs. The row set never changes with the
 * figures -- only their texts -- so a sample is setters, not a rebuild. */
static void
cs_status_describe(struct ToriRS_PorcelainDescribe* describe, struct ClientSettingsState* state)
{
    struct ClientSettingsStatus* st = &state->status;
    struct PorcelainRow row;

    memset(&row, 0, sizeof(row));
    row.key = "st_heading";
    row.kind = PORCELAIN_ROW_HEADING;
    row.text = "Status";
    Porcelain_Row(describe, &row);
    if( st->unsupported )
    {
        memset(&row, 0, sizeof(row));
        row.key = "st_none";
        row.kind = PORCELAIN_ROW_LABEL;
        row.text = "Client monitor not available in this host";
        Porcelain_Row(describe, &row);
        return;
    }
    if( st->telemetry_off )
    {
        memset(&row, 0, sizeof(row));
        row.key = "st_none";
        row.kind = PORCELAIN_ROW_LABEL;
        row.text = "Off: telemetry is off";
        Porcelain_Row(describe, &row);
        return;
    }
    for( int i = 0; i < CS_ST_COUNT; i++ )
    {
        if( i == CS_ST_BUSY )
        {
            memset(&row, 0, sizeof(row));
            row.key = "st_main";
            row.kind = PORCELAIN_ROW_HEADING;
            row.text = "Main thread";
            Porcelain_Row(describe, &row);
        }
        if( i == CS_ST_W_STATE )
        {
            memset(&row, 0, sizeof(row));
            row.key = "st_worker";
            row.kind = PORCELAIN_ROW_HEADING;
            row.text = "Worker thread";
            Porcelain_Row(describe, &row);
        }
        /* A device with no worker: the state row says so, and nothing else. */
        if( i > CS_ST_W_STATE && i <= CS_ST_W_DECODE && !st->worker_rows )
            continue;
        if( i == CS_ST_AUDIO )
        {
            memset(&row, 0, sizeof(row));
            row.key = "st_other";
            row.kind = PORCELAIN_ROW_HEADING;
            row.text = "Other threads";
            Porcelain_Row(describe, &row);
        }
        /* The JS heap is a browser's alone. */
        if( i == CS_ST_JS_HEAP && !st->browser )
            continue;
        memset(&row, 0, sizeof(row));
        row.key = CS_ST_KEY[i];
        row.kind = (i == CS_ST_HEAP && st->heap_bar) || (i == CS_ST_W_HEAP && st->worker_heap_bar)
                       ? PORCELAIN_ROW_PROGRESS
                       : PORCELAIN_ROW_KEY_VALUE;
        row.label = CS_ST_LABEL[i];
        row.text = st->text[i];
        row.value = i == CS_ST_HEAP ? st->heap_percent : i == CS_ST_W_HEAP ? st->worker_heap_percent : 0;
        Porcelain_Row(describe, &row);
        if( i == CS_ST_WORK )
        {
            memset(&row, 0, sizeof(row));
            row.key = CS_ST_CHART_KEY;
            row.kind = PORCELAIN_ROW_CUSTOM;
            row.height = CS_ST_WELL_H;
            row.paint_key = st->sample_serial;
            row.paint = cs_status_paint;
            row.user = state;
            Porcelain_Row(describe, &row);
        }
    }
}

#else /* !TORIRS_CLIENT_MONITOR */

static void
cs_status_describe(struct ToriRS_PorcelainDescribe* describe, struct ClientSettingsState* state)
{
    struct PorcelainRow row;

    (void)state;
    memset(&row, 0, sizeof(row));
    row.key = "st_heading";
    row.kind = PORCELAIN_ROW_HEADING;
    row.text = "Status";
    Porcelain_Row(describe, &row);
    memset(&row, 0, sizeof(row));
    row.key = "st_none";
    row.kind = PORCELAIN_ROW_LABEL;
    row.text = TORIRS_CLIENT_MONITOR_NOT_COMPILED_IN;
    Porcelain_Row(describe, &row);
}

#endif /* TORIRS_CLIENT_MONITOR */

/*
 * The page, described.
 *
 * `view` is not read. The page and the settings face show the same rows,
 * because these ARE the settings; PORCELAIN_FACE_BOTH is where that is said.
 */
static void
cs_describe(struct ToriRS_PorcelainDescribe* describe, void* user)
{
    struct ClientSettingsState* state = user;
    struct ToriRS_Api* api = state->api;
    struct ToriRS_SelectOption scale_options[CS_SCALE_ROWS];
    struct ToriRS_SelectOption filter_options[CS_FILTER_ROWS];
    struct ToriRS_SelectOption stretch_options[CS_STRETCH_ROWS];
    struct ToriRS_SelectOption limit_options[CS_PIXEL_LIMIT_ROWS];
    struct ToriRS_SelectOption frame_filter_options[CS_FRAME_FILTER_ROWS];
    struct ToriRS_SelectOption high_dpi_options[CS_HIGH_DPI_ROWS];
    /* Default, then one per kind. */
    struct ToriRS_SelectOption renderer_options[TORIRS_RENDERER_COUNT + 1];
    struct PorcelainRow row;
    int value = 0, min = 0, max = 0, width = 0;
    int stretch = -1;

    assert(describe);
    assert(state);
    assert(api);
    assert(api->client);
    state->renderer_now[0] = '\0';
    cs_renderer_row(describe, state, api, renderer_options);
    cs_dual_core_row(describe, state, api);

    if( api->client->display_get(
            api, TORIRS_DISPLAY_UI_SCALE, &value, &min, &max) )
    {
        int const at = cs_nearest_row(value, min, 25, CS_SCALE_ROWS);
        (void)max;
        cs_static_options(scale_options, CS_SCALE_VALUE, CS_SCALE_LABEL, CS_SCALE_ROWS);
        memset(&row, 0, sizeof(row));
        row.key = CS_ID_SCALE;
        row.kind = PORCELAIN_ROW_SELECT;
        row.label = "Interface scaling";
        row.text = CS_SCALE_VALUE[at];
        row.options = scale_options;
        row.option_count = CS_SCALE_ROWS;
        row.on_action = cs_pick_scale;
        row.user = state;
        Porcelain_Row(describe, &row);
    }
    if( api->client->display_get(api, TORIRS_DISPLAY_STRETCH_MODE, &stretch, NULL, NULL) )
    {
        memset(&row, 0, sizeof(row));
        row.key = CS_ID_INTEGER_SCALING;
        row.kind = PORCELAIN_ROW_TOGGLE;
        row.label = "Integer scaling";
        row.value = stretch == CS_STRETCH_INTEGER;
        row.on_action = cs_toggle_integer_scaling;
        row.user = state;
        Porcelain_Row(describe, &row);
    }
    if( api->client->display_get(
            api, TORIRS_DISPLAY_UI_SCALE_FILTER, &value, &min, &max) )
    {
        int const at = cs_nearest_row(value, min, 1, CS_FILTER_ROWS);
        (void)max;
        cs_static_options(filter_options, CS_FILTER_VALUE, CS_FILTER_LABEL, CS_FILTER_ROWS);
        memset(&row, 0, sizeof(row));
        row.key = CS_ID_FILTER;
        row.kind = PORCELAIN_ROW_SELECT;
        row.label = "Interface filter";
        row.text = CS_FILTER_VALUE[at];
        row.options = filter_options;
        row.option_count = CS_FILTER_ROWS;
        row.on_action = cs_pick_filter;
        row.user = state;
        Porcelain_Row(describe, &row);
    }

    /*
     * Stretch mode only where it can be seen.
     *
     * A resizable buffer is the window's own shape -- the pixel limit and the
     * interface scale shrink both axes by one factor -- so keep aspect and
     * stretch draw the same picture there. They differ only when the buffer
     * could not follow the window: a fixed frame, or a resizable one raised
     * to the frame's minimum because the window could not hold it. Whole
     * pixels decides the placement itself, so the row is not offered then.
     */
    if( stretch >= 0 && stretch != CS_STRETCH_INTEGER )
    {
        int fixed = 0;
        int adjusted = 0;
        bool const shape_can_differ =
            (cs_display_value(api, TORIRS_DISPLAY_WINDOW_FIXED, &fixed) && fixed) ||
            (cs_display_value(api, TORIRS_DISPLAY_SCALE_ADJUSTED, &adjusted) &&
             (adjusted & TORIRS_DISPLAY_ADJUSTED_LOWERED_TO_FIT));
        if( shape_can_differ )
        {
            int at = cs_value_row(CS_STRETCH_VALUE, CS_STRETCH_ROWS, stretch);
            assert(at >= 0);
            cs_static_options(stretch_options, CS_STRETCH_VALUE, CS_STRETCH_LABEL, CS_STRETCH_ROWS);
            cs_select_row(describe, state, CS_ID_STRETCH, "Stretch mode", CS_STRETCH_VALUE[at],
                stretch_options, CS_STRETCH_ROWS, cs_pick_stretch);
        }
    }
    if( api->client->display_get(api, TORIRS_DISPLAY_MAX_PIXEL_HEIGHT, &value, &min, &max) &&
        api->client->display_get(api, TORIRS_DISPLAY_MAX_PIXEL_WIDTH, &width, NULL, NULL) )
    {
        char current[32];
        int count = CS_PIXEL_LIMIT_LISTED;
        int at = -1;
        char const* selected;

        if( value == 0 && width == 0 )
            snprintf(current, sizeof(current), "0");
        else
            snprintf(current, sizeof(current), "%dx%d", width, value);
        for( int i = 0; i < CS_PIXEL_LIMIT_LISTED; i++ )
            if( strcmp(CS_PIXEL_LIMIT_VALUE[i], current) == 0 ) at = i;
        cs_static_options(
            limit_options, CS_PIXEL_LIMIT_VALUE, CS_PIXEL_LIMIT_LABEL, CS_PIXEL_LIMIT_LISTED);
        if( at >= 0 )
            selected = CS_PIXEL_LIMIT_VALUE[at];
        else
        {
            /* A value only preferences.ini could hold -- or one half of a
             * pair, which a file written before the limit was a resolution
             * holds. Shown as itself rather than snapped to a neighbour, which
             * would claim a limit the client is not applying. */
            snprintf(state->pixel_limit_value, sizeof(state->pixel_limit_value), "%s", current);
            if( width == 0 )
                snprintf(state->pixel_limit_label, sizeof(state->pixel_limit_label),
                    "Any x %d", value);
            else if( value == 0 )
                snprintf(state->pixel_limit_label, sizeof(state->pixel_limit_label),
                    "%d x any", width);
            else
                snprintf(state->pixel_limit_label, sizeof(state->pixel_limit_label),
                    "%dx%d", width, value);
            memset(&limit_options[count], 0, sizeof(limit_options[count]));
            limit_options[count].struct_size = sizeof(limit_options[count]);
            limit_options[count].value = state->pixel_limit_value;
            limit_options[count].label = state->pixel_limit_label;
            limit_options[count].enabled = true;
            count++;
            selected = state->pixel_limit_value;
        }
        cs_select_row(describe, state, CS_ID_PIXEL_LIMIT, "Render resolution", selected, limit_options,
            count, cs_pick_pixel_limit);
    }
    if( api->client->display_get(api, TORIRS_DISPLAY_FRAME_FILTER, &value, &min, &max) )
    {
        int at = cs_value_row(CS_FRAME_FILTER_VALUE, CS_FRAME_FILTER_ROWS, value);
        assert(at >= 0);
        cs_static_options(
            frame_filter_options, CS_FRAME_FILTER_VALUE, CS_FRAME_FILTER_LABEL, CS_FRAME_FILTER_ROWS);
        cs_select_row(describe, state, CS_ID_FRAME_FILTER, "Frame filter", CS_FRAME_FILTER_VALUE[at],
            frame_filter_options, CS_FRAME_FILTER_ROWS, cs_pick_frame_filter);
    }
    if( api->client->display_get(api, TORIRS_DISPLAY_HIGH_DPI, &value, &min, &max) )
    {
        int at = cs_value_row(CS_HIGH_DPI_VALUE, CS_HIGH_DPI_ROWS, value);
        int in_force = 0;
        assert(at >= 0);
        cs_static_options(high_dpi_options, CS_HIGH_DPI_VALUE, CS_HIGH_DPI_LABEL, CS_HIGH_DPI_ROWS);
        /* Automatic names what it means on this lane, so choosing it is not a
         * guess. */
        if( cs_display_value(api, TORIRS_DISPLAY_HIGH_DPI_IN_FORCE, &in_force) && in_force >= 1 &&
            in_force < CS_HIGH_DPI_ROWS )
        {
            snprintf(state->high_dpi_auto_label, sizeof(state->high_dpi_auto_label),
                "Automatic (%s)", CS_HIGH_DPI_NAME[in_force]);
            if( value == 0 )
                high_dpi_options[0].label = state->high_dpi_auto_label;
            else
                high_dpi_options[0].label = CS_HIGH_DPI_LABEL[0];
        }
        cs_select_row(describe, state, CS_ID_HIGH_DPI, "HighDPI", CS_HIGH_DPI_VALUE[at],
            high_dpi_options, CS_HIGH_DPI_ROWS, cs_pick_high_dpi);
        cs_high_dpi_now(api, state->high_dpi_now, sizeof(state->high_dpi_now));
        if( state->high_dpi_now[0] )
        {
            memset(&row, 0, sizeof(row));
            row.key = CS_ID_HIGH_DPI_NOW;
            row.kind = PORCELAIN_ROW_LABEL;
            row.text = state->high_dpi_now;
            Porcelain_Row(describe, &row);
        }
    }
    /* The platform's one worker thread: off runs every job on the game
     * thread. Shown only where the device has one to give. */
    if( cs_display_value(api, TORIRS_DISPLAY_WORKER_THREAD, &value) )
    {
        memset(&row, 0, sizeof(row));
        row.key = CS_ID_WORKER_THREAD;
        row.kind = PORCELAIN_ROW_TOGGLE;
        row.label = "Worker thread";
        row.value = value != 0;
        row.on_action = cs_toggle_worker_thread;
        row.user = state;
        Porcelain_Row(describe, &row);
        /* The thread is started when the client starts or not at all. */
        if( value == 0 )
        {
            memset(&row, 0, sizeof(row));
            row.key = CS_ID_WORKER_THREAD_NOTE;
            row.kind = PORCELAIN_ROW_LABEL;
            row.text = "If it was off at launch, on takes effect at the next launch.";
            Porcelain_Row(describe, &row);
        }
    }

    cs_display_signature(api, state->display_seen, sizeof(state->display_seen));
    cs_scaling_now(api, state->scaling_now, sizeof(state->scaling_now));
    if( state->scaling_now[0] )
    {
        memset(&row, 0, sizeof(row));
        row.key = CS_ID_SCALING_NOW;
        row.kind = PORCELAIN_ROW_LABEL;
        row.text = state->scaling_now;
        Porcelain_Row(describe, &row);

        memset(&row, 0, sizeof(row));
        row.key = CS_ID_SCALING_HOW;
        row.kind = PORCELAIN_ROW_PARAGRAPH;
        row.text = "The world is drawn at the window's resolution, or the render resolution if "
                   "smaller. Interface scaling sizes only the interface drawn over it; the frame "
                   "filter fits the result to the window.";
        Porcelain_Row(describe, &row);
    }

    memset(&row, 0, sizeof(row));
    row.key = "note";
    row.kind = PORCELAIN_ROW_LABEL;
    row.text = "Interface scaling sizes the interface; the 3D world keeps its resolution.";
    Porcelain_Row(describe, &row);

    cs_status_describe(describe, state);
    cs_telemetry_describe(describe, state);
}

static void
cs_on_start(struct ToriRS_Api* api, void* state_ptr)
{
    struct ClientSettingsState* state = state_ptr;
    assert(api);
    assert(state);
    assert(api->client);
    /* An essential settings page with no layer is a page that cannot exist. */
    assert(api->porcelain);
    state->api = api;
#if TORIRS_CLIENT_MONITOR
    cs_status_blank(&state->status);
#endif
    cs_telemetry_read(api, state);
    state->porcelain = Porcelain_Open(api, &TORIRS_PLUGIN_CLIENT_SETTINGS, state);
    Porcelain_Panel(state->porcelain, NULL, TORIRS_PANEL_WIDTH_DEFAULT, PORCELAIN_FACE_BOTH);
    /*
     * There was a Porcelain_ExpectUnsupported("gameframe_id_ceiling") here,
     * and it is gone with the limitation it declared. A declaration has to be
     * true in both directions or it is not evidence: the row model's option
     * strings reach the host's own 192 now, which is wider than any id, label
     * or reason the frame API can carry, so nothing is ever dropped for it.
     * @see the static assertions at the top of this file.
     */
    Porcelain_Describe(state->porcelain, cs_describe, state);
}

static void
cs_on_stop(struct ToriRS_Api* api, void* state_ptr)
{
    struct ClientSettingsState* state = state_ptr;
    assert(api);
    assert(state);
#if TORIRS_CLIENT_MONITOR
    /* Stopped with the page up: the host said hidden first, so this is only
     * the belt to that brace. */
    if( state->status.armed )
        cs_on_panel_shown(api, state, false);
#endif
    Porcelain_Close(state->porcelain);
    state->porcelain = NULL;
}

/*
 * The display readouts, watched: none of them is one of Porcelain's inputs,
 * so the plugin compares them and forwards a change.
 */
static void
cs_on_frame_start(
    struct ToriRS_Api* api,
    void* state_ptr,
    struct ToriRS_FrameEvent const* event)
{
    struct ClientSettingsState* state = state_ptr;
    (void)event;
    assert(api);
    assert(state);
    {
        /* The readout moves without any setting moving -- a window drag, the
         * pixel limit raising the scale -- and a setting can move without this
         * page, so both are compared, not assumed. */
        char now[PORCELAIN_ROW_TEXT_MAX];
        char seen[PORCELAIN_ROW_TEXT_MAX];
        char dpi[PORCELAIN_ROW_TEXT_MAX];
        cs_scaling_now(api, now, sizeof(now));
        cs_display_signature(api, seen, sizeof(seen));
        cs_high_dpi_now(api, dpi, sizeof(dpi));
        if( strcmp(now, state->scaling_now) != 0 || strcmp(seen, state->display_seen) != 0 ||
            strcmp(dpi, state->high_dpi_now) != 0 )
            Porcelain_Note(state->porcelain, PORCELAIN_INPUT_EXPLICIT);
    }
    Porcelain_Fence(state->porcelain);
    Porcelain_Commit(api);
}

static void
cs_on_ui_build(
    struct ToriRS_Api* api,
    void* state_ptr,
    struct ToriRS_PanelBuilder* panel,
    int view)
{
    struct ClientSettingsState* state = state_ptr;
    (void)api;
    assert(state);
    assert(panel);
    /* The same description on both faces: these ARE the settings. */
    Porcelain_PanelBuild(state->porcelain, panel, view);
}

/* The Status chart's well: Porcelain routes the paint by key. */
static void
cs_on_ui_draw(
    struct ToriRS_Api* api,
    void* state_ptr,
    char const* node,
    struct ToriRS_Graphics* draw)
{
    struct ClientSettingsState* state = state_ptr;
    (void)api;
    assert(state);
    assert(node);
    assert(draw);
    (void)Porcelain_PanelDraw(state->porcelain, node, draw);
}

static void
cs_on_ui_action(
    struct ToriRS_Api* api,
    void* state_ptr,
    struct ToriRS_PanelActionEvent const* event)
{
    struct ClientSettingsState* state = state_ptr;
    (void)api;
    assert(state);
    assert(event);
    (void)Porcelain_PanelAction(state->porcelain, event);
}

struct ToriRS_PluginDef const TORIRS_PLUGIN_CLIENT_SETTINGS = {
    .struct_size = sizeof(TORIRS_PLUGIN_CLIENT_SETTINGS),
    .id = "client-settings",
    .title = "Client Settings",
    .version = "2.0.0",
    .state_size = sizeof(struct ClientSettingsState),
    .flags = TORIRS_PLUGIN_ESSENTIAL,
    .event_priority = 999,
    .callbacks = {
        .struct_size = sizeof(struct ToriRS_PluginCallbacks),
        .on_start = cs_on_start,
        .on_stop = cs_on_stop,
        .on_frame_start = cs_on_frame_start,
        .on_ui_build = cs_on_ui_build,
        .on_ui_action = cs_on_ui_action,
        .on_ui_draw = cs_on_ui_draw,
#if TORIRS_CLIENT_MONITOR
        .on_panel_shown = cs_on_panel_shown,
#endif
    },
};
