/*
 * The client-owned settings page, against a fake engine seam.
 *
 * What is under test is the SEAM: the plugin describes rows, the Porcelain
 * row reconciler turns that description into builder->node calls and panel
 * setters, and this file is the engine end of those calls. Every ledger row
 * for this plugin is a statement about what reaches the seam and what does
 * not -- which is why the checks below count calls rather than inspect the
 * plugin's own state, and why the fake is the real one's contract and not a
 * stub that says OK to everything.
 *
 * Three things the old hand-rolled version could not check, and now does:
 * that the same description serves both faces; that a catalogue which GROWS
 * or SHRINKS costs a setter and not a page (host fix H3); and that a settled
 * page costs nothing at all -- no builder call, no setter, no invalidate.
 */

#include "plugin/porcelain/torirs_porcelain.h"
#include "plugin/torirs_plugin_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern struct ToriRS_PluginDef const TORIRS_PLUGIN_CLIENT_SETTINGS;

static int checks;
static int failures;
#define CHECK(c, m) do { checks++; if( !(c) ) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (m)); } } while( 0 )

#define CS_OPTION_ROWS_MAX 33
/* The settings, the Status section and the Telemetry rows. */
#define FAKE_ROWS_MAX 64

/* ------------------------------------------------------------ fake engine */

struct FakeRow
{
    char id[TORIRS_PLUGIN_WIDGET_ID_MAX];
    char label[TORIRS_UI_LABEL_MAX];
    char text[192];
    int kind;
    int option_count;
    char option_value[CS_OPTION_ROWS_MAX][PORCELAIN_OPTION_VALUE_MAX];
    char option_label[CS_OPTION_ROWS_MAX][TORIRS_UI_LABEL_MAX];
    char option_detail[CS_OPTION_ROWS_MAX][PORCELAIN_OPTION_DETAIL_MAX];
    char selected_value[PORCELAIN_OPTION_VALUE_MAX];
    int value;
};

struct Fake
{
    int requests;
    int invalidates;
    int option_sets;
    int text_sets;
    int label_sets;
    int scroll;
    int value_sets;
    int height_sets;
    int reidentifies;
    int redraws;
    int nodes;
    int config_writes;
    int logs;
    char last_log[256];

    /* The page, as the host would hold it. */
    struct FakeRow rows[FAKE_ROWS_MAX];
    int row_count;

    int ui_scale;
    int ui_scale_filter;
    bool display_present;
    /* Every setting past the filter, by its enum value. */
    int display[TORIRS_DISPLAY_SETTING_COUNT];
    /* The read-only readouts answer only once a frame has been "presented". */
    bool readout_present;
    int display_sets;
    /* The telemetry module, as the host would answer it. */
    bool telemetry_on;
    int telemetry_sets;
    int telemetry_reads;
    /* The client monitor's readers, as the host counts them. */
    int monitor_armed;
    int monitor_samples;
};
static struct Fake fake;

static struct FakeRow*
fake_row(char const* id)
{
    for( int i = 0; i < fake.row_count; i++ )
        if( strcmp(fake.rows[i].id, id) == 0 ) return &fake.rows[i];
    return NULL;
}

static void
fake_log(struct ToriRS_Api* api, char const* format, ...)
{
    (void)api;
    fake.logs++;
    snprintf(fake.last_log, sizeof(fake.last_log), "%s", format);
}

static enum ToriRS_Result
fake_panel_request(struct ToriRS_Api* api, struct ToriRS_PanelDescriptor const* desc)
{ (void)api; (void)desc; fake.requests++; return TORIRS_RESULT_OK; }

/* A rebuild: the host clears the page and calls the plugin back for a fresh
 * declaration. The page really is emptied here, because a reconciler that
 * could not tell a rebuild from a patch is the whole point of the counters. */
static void
fake_panel_invalidate(struct ToriRS_Api* api)
{ (void)api; fake.invalidates++; }

static enum ToriRS_Result
fake_panel_set_text(struct ToriRS_Api* api, char const* id, char const* text)
{
    struct FakeRow* row = fake_row(id);
    (void)api;
    fake.text_sets++;
    if( !row ) return TORIRS_RESULT_NOT_FOUND;
    snprintf(row->text, sizeof(row->text), "%s", text ? text : "");
    return TORIRS_RESULT_OK;
}

static enum ToriRS_Result
fake_panel_set_label(struct ToriRS_Api* api, char const* id, char const* label)
{
    struct FakeRow* row = fake_row(id);
    (void)api;
    fake.label_sets++;
    if( !row ) return TORIRS_RESULT_NOT_FOUND;
    snprintf(row->label, sizeof(row->label), "%s", label ? label : "");
    return TORIRS_RESULT_OK;
}

/* The page is at the top and stays there: nothing in this plugin scrolls, and
 * a fake that answered 0 for "no page" would make the two indistinguishable. */
static int
fake_panel_scroll(struct ToriRS_Api* api)
{ (void)api; return fake.scroll; }

static enum ToriRS_Result
fake_panel_scroll_to(struct ToriRS_Api* api, int scroll)
{ (void)api; fake.scroll = scroll; return TORIRS_RESULT_OK; }

static enum ToriRS_Result
fake_panel_set_value(struct ToriRS_Api* api, char const* id, int value)
{ (void)api; (void)value; fake.value_sets++; return fake_row(id) ? TORIRS_RESULT_OK : TORIRS_RESULT_NOT_FOUND; }

static enum ToriRS_Result
fake_panel_set_height(struct ToriRS_Api* api, char const* id, int height)
{ (void)api; (void)height; fake.height_sets++; return fake_row(id) ? TORIRS_RESULT_OK : TORIRS_RESULT_NOT_FOUND; }

static void
fake_panel_redraw(struct ToriRS_Api* api, char const* id)
{ (void)api; (void)id; fake.redraws++; }

static enum ToriRS_Result
fake_panel_reidentify(struct ToriRS_Api* api, char const* id)
{ (void)api; (void)id; fake.reidentifies++; return TORIRS_RESULT_OK; }

static void
fake_store_options(
    struct FakeRow* row,
    char const* value,
    struct ToriRS_SelectOption const* options,
    int count)
{
    row->option_count = count;
    snprintf(row->selected_value, sizeof(row->selected_value), "%s", value ? value : "");
    for( int i = 0; i < count && i < CS_OPTION_ROWS_MAX; i++ )
    {
        snprintf(row->option_value[i], sizeof(row->option_value[i]), "%s", options[i].value);
        snprintf(row->option_label[i], sizeof(row->option_label[i]), "%s", options[i].label);
        snprintf(row->option_detail[i], sizeof(row->option_detail[i]), "%s",
            options[i].detail ? options[i].detail : "");
    }
}

static enum ToriRS_Result
fake_panel_set_options(
    struct ToriRS_Api* api,
    char const* id,
    char const* value,
    struct ToriRS_SelectOption const* options,
    int count)
{
    struct FakeRow* row = fake_row(id);
    (void)api;
    fake.option_sets++;
    if( !row ) return TORIRS_RESULT_NOT_FOUND;
    fake_store_options(row, value, options, count);
    return TORIRS_RESULT_OK;
}

/* The builder. `node` is the only verb Porcelain uses, so it is the only one
 * that has to be true; the shorthands are here because the host's struct has
 * them and a plugin that reached for one should fail loudly rather than
 * dereference a hole. */
static enum ToriRS_Result
fake_node(struct ToriRS_PanelBuilder* panel, struct ToriRS_PanelNode const* node)
{
    struct FakeRow* row;
    (void)panel;
    fake.nodes++;
    if( fake.row_count >= FAKE_ROWS_MAX ) return TORIRS_RESULT_BUDGET;
    row = &fake.rows[fake.row_count++];
    memset(row, 0, sizeof(*row));
    snprintf(row->id, sizeof(row->id), "%s", node->id ? node->id : "");
    snprintf(row->label, sizeof(row->label), "%s", node->label ? node->label : "");
    snprintf(row->text, sizeof(row->text), "%s", node->text ? node->text : "");
    row->kind = node->kind;
    row->value = node->value;
    if( node->option_count > 0 )
        fake_store_options(row, node->text, node->options, node->option_count);
    return TORIRS_RESULT_OK;
}

static bool
fake_display_get(struct ToriRS_Api* api, int setting, int* value, int* min, int* max)
{
    (void)api;
    if( !fake.display_present ) return false;
    if( setting == TORIRS_DISPLAY_UI_SCALE )
    {
        if( value ) *value = fake.ui_scale;
        if( min ) *min = 100;
        if( max ) *max = 400;
        return true;
    }
    if( setting == TORIRS_DISPLAY_UI_SCALE_FILTER )
    {
        if( value ) *value = fake.ui_scale_filter;
        if( min ) *min = 10;
        if( max ) *max = 12;
        return true;
    }
    /* The window mode answers before a frame, as the client's does. */
    if( setting >= TORIRS_DISPLAY_EFFECTIVE_UI_SCALE && setting < TORIRS_DISPLAY_SETTING_COUNT &&
        setting != TORIRS_DISPLAY_WINDOW_FIXED && !fake.readout_present )
        return false;
    if( setting > TORIRS_DISPLAY_UI_SCALE_FILTER && setting < TORIRS_DISPLAY_SETTING_COUNT )
    {
        if( value ) *value = fake.display[setting];
        if( min ) *min = 0;
        if( max ) *max = 4320;
        return true;
    }
    return false;
}

static enum ToriRS_Result
fake_display_set(struct ToriRS_Api* api, int setting, int value)
{
    (void)api;
    if( !fake.display_present ) return TORIRS_RESULT_NOT_FOUND;
    if( setting == TORIRS_DISPLAY_UI_SCALE )
    {
        fake.ui_scale = value;
        return TORIRS_RESULT_OK;
    }
    if( setting == TORIRS_DISPLAY_UI_SCALE_FILTER )
    {
        fake.ui_scale_filter = value;
        return TORIRS_RESULT_OK;
    }
    if( setting > TORIRS_DISPLAY_UI_SCALE_FILTER && setting < TORIRS_DISPLAY_EFFECTIVE_UI_SCALE )
    {
        fake.display[setting] = value;
        fake.display_sets++;
        return TORIRS_RESULT_OK;
    }
    if( setting == TORIRS_DISPLAY_DUAL_CORE )
    {
        if( value != 0 && value != 1 )
            return TORIRS_RESULT_NOT_FOUND;
        fake.display[setting] = value;
        fake.display_sets++;
        return TORIRS_RESULT_OK;
    }
    /* The client's own fence: only a renderer this lane can start. */
    if( setting == TORIRS_DISPLAY_RENDERER )
    {
        if( value < 0 || value > TORIRS_RENDERER_COUNT ||
            (value > 0 && !(fake.display[TORIRS_DISPLAY_RENDERERS_AVAILABLE] & (1 << (value - 1)))) )
            return TORIRS_RESULT_NOT_FOUND;
        fake.display[setting] = value;
        fake.display_sets++;
        return TORIRS_RESULT_OK;
    }
    return TORIRS_RESULT_NOT_FOUND;
}

/* This plugin has no config schema at all, so a write here is the ledger row
 * "never writes plugin config" failing. */
static enum ToriRS_Result
fake_config_set(struct ToriRS_Api* api, char const* key, char const* value)
{ (void)api; (void)key; (void)value; fake.config_writes++; return TORIRS_RESULT_OK; }
static bool
fake_config_has(struct ToriRS_Api* api, char const* key)
{ (void)api; (void)key; return false; }

/* The module's reading: compiled, the master as the fake holds it, rated
 * from the second reading on, two sources of which one is on. */
static void
fake_telemetry(struct ToriRS_Api* a, struct ToriRS_Telemetry* out)
{
    (void)a;
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->compiled = true;
    out->on = fake.telemetry_on;
    out->rated = fake.telemetry_reads++ > 0;
    snprintf(out->cost, sizeof(out->cost), "1.5 us/f, 12 hooks, 2 ev/min, 1.0 KB/min");
    snprintf(out->heaviest, sizeof(out->heaviest), "telemetry 0.25 us");
    out->source_count = 3;
    snprintf(out->sources[2].name, sizeof(out->sources[2].name), "client_monitor");
    out->sources[2].on = fake.telemetry_on;
    snprintf(out->sources[0].name, sizeof(out->sources[0].name), "telemetry");
    out->sources[0].on = fake.telemetry_on;
    out->sources[0].us_per_frame = 0.25;
    out->sources[0].hooks_per_frame = 2.0;
    snprintf(out->sources[1].name, sizeof(out->sources[1].name), "fps");
    out->sources[1].on = false;
}

static enum ToriRS_Result
fake_telemetry_set(struct ToriRS_Api* a, int source, bool on)
{
    (void)a;
    fake.telemetry_sets++;
    if( source == -1 )
        fake.telemetry_on = on;
    return TORIRS_RESULT_OK;
}

static enum ToriRS_Result
fake_monitor_arm(struct ToriRS_Api* a, bool on)
{
    (void)a;
    fake.monitor_armed += on ? 1 : -1;
    return TORIRS_RESULT_OK;
}

static void
fake_monitor(struct ToriRS_Api* a, struct ToriRS_ClientMonitor* out)
{
    (void)a;
    fake.monitor_samples++;
    out->sample_serial = (uint64_t)fake.monitor_samples;
    out->renderer = 0;
    out->context = 0;
    out->gpu_state = TORIRS_MONITOR_NOT_ON_RENDERER;
    out->gpu_bytes_state = TORIRS_MONITOR_NOT_ON_RENDERER;
    out->busy_state = TORIRS_MONITOR_NOT_YET;
    out->cpu_state = TORIRS_MONITOR_NOT_YET;
    out->process_state = TORIRS_MONITOR_NOT_ON_PLATFORM;
    out->js_heap_state = TORIRS_MONITOR_ABSENT;
    out->net_state = TORIRS_MONITOR_ABSENT;
    out->audio_state = TORIRS_MONITOR_ABSENT;
}

static int
fake_frame_history(struct ToriRS_Api* a, uint32_t* work, uint32_t* interval, int capacity)
{
    (void)a;
    (void)work;
    (void)interval;
    (void)capacity;
    return 0;
}

/* ------------------------------------------------------------------ setup */

static struct ToriRS_Api api;
static struct ToriRS_ClientApi client;
static struct ToriRS_PanelBuilder builder;

/** A frame in which the page is up: the fence, then the host's build if the
 *  reconciler asked for one. */
static void
frame_with_page(void* state, int view)
{
    int const invalidates = fake.invalidates;
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_frame_start(&api, state, NULL);
    if( fake.invalidates != invalidates )
    {
        fake.row_count = 0;
        TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_ui_build(&api, state, &builder, view);
    }
}

/** The host's own build: the page is cleared and re-declared. */
static void
build_page(void* state, int view)
{
    fake.row_count = 0;
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_ui_build(&api, state, &builder, view);
}

static void
pick(void* state, char const* id, char const* value)
{
    struct ToriRS_PanelActionEvent action;
    memset(&action, 0, sizeof(action));
    action.id = id;
    action.action = TORIRS_PANEL_ACTION_PICK;
    action.text = value;
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_ui_action(&api, state, &action);
}

static void
toggle(void* state, char const* id, int value)
{
    struct ToriRS_PanelActionEvent action;
    memset(&action, 0, sizeof(action));
    action.id = id;
    action.action = TORIRS_PANEL_ACTION_TOGGLE;
    action.value = value;
    action.text = "";
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_ui_action(&api, state, &action);
}

static int
row_index(char const* id)
{
    for( int i = 0; i < fake.row_count; i++ )
        if( strcmp(fake.rows[i].id, id) == 0 ) return i;
    return -1;
}

/*
 * Every row on the page says what it is: a control or a reading has its
 * label, a heading or a sentence its text, and no string holds a `<` -- the
 * in-canvas chrome draws in the cache's fonts, where `<` opens a markup tag
 * and swallows the rest of the line, which is how an unlabelled empty button
 * reached every phone (2026-12-03). A custom well draws itself and is exempt.
 */
static void
check_rows_say_what_they_are(char const* when)
{
    for( int i = 0; i < fake.row_count; i++ )
    {
        struct FakeRow const* r = &fake.rows[i];
        char message[160];
        bool const labelled = r->kind == TORIRS_PANEL_TOGGLE || r->kind == TORIRS_PANEL_SELECT ||
                              r->kind == TORIRS_PANEL_KEY_VALUE || r->kind == TORIRS_PANEL_PROGRESS;
        if( r->kind == TORIRS_PANEL_CUSTOM )
            continue;
        snprintf(message, sizeof(message), "%s: row '%s' says what it is", when, r->id);
        CHECK(labelled ? r->label[0] != '\0' : r->text[0] != '\0', message);
        snprintf(message, sizeof(message), "%s: row '%s' holds no markup", when, r->id);
        CHECK(!strchr(r->label, '<') && !strchr(r->text, '<'), message);
    }
}

static void
key_sequence(char* out, size_t out_size)
{
    size_t at = 0;
    out[0] = '\0';
    for( int i = 0; i < fake.row_count; i++ )
        at += (size_t)snprintf(out + at, out_size - at, "%s:%d|",
            fake.rows[i].id, fake.rows[i].kind);
}

int
main(void)
{
    void* state;
    int invalidates, option_sets, text_sets, nodes;
    char page_keys[512];
    char settings_keys[512];
    struct FakeRow const* row;

    memset(&fake, 0, sizeof(fake));
    Porcelain_ResetForTesting();

    memset(&client, 0, sizeof(client));
    client.struct_size = sizeof(client);
    client.display_get = fake_display_get;
    client.display_set = fake_display_set;
    client.telemetry = fake_telemetry;
    client.telemetry_set = fake_telemetry_set;
    client.monitor_arm = fake_monitor_arm;
    client.monitor = fake_monitor;
    client.frame_history = fake_frame_history;
    fake.telemetry_on = true;

    memset(&builder, 0, sizeof(builder));
    builder.struct_size = sizeof(builder);
    builder.node = fake_node;

    memset(&api, 0, sizeof(api));
    api.struct_size = sizeof(api);
    api.major_version = TORIRS_PLUGIN_API_MAJOR;
    api.minor_version = TORIRS_PLUGIN_API_MINOR;
    api.core.log = fake_log;
    api.panel.request = fake_panel_request;
    api.panel.invalidate = fake_panel_invalidate;
    api.panel.set_text = fake_panel_set_text;
    api.panel.set_label = fake_panel_set_label;
    api.panel.set_value = fake_panel_set_value;
    api.panel.set_height = fake_panel_set_height;
    api.panel.set_options = fake_panel_set_options;
    api.panel.redraw = fake_panel_redraw;
    api.panel.reidentify = fake_panel_reidentify;
    api.panel.scroll = fake_panel_scroll;
    api.panel.scroll_to = fake_panel_scroll_to;
    api.config.set = fake_config_set;
    api.config.has = fake_config_has;
    api.client = &client;
    api.porcelain = ToriRS_PorcelainApiTable();
    /* api.widgets is left entirely NULL on purpose. This page owns no widget
     * -- every row of it is a panel declaration -- so a describe or a commit
     * that reached widgets.revalidate would crash here rather than quietly
     * add a revalidate to the frame's budget. */
    state = calloc(1, TORIRS_PLUGIN_CLIENT_SETTINGS.state_size);

    /* -------------------------------------------- essential registration */

    CHECK(TORIRS_PLUGIN_CLIENT_SETTINGS.flags & TORIRS_PLUGIN_ESSENTIAL,
        "client settings is essential");
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_start(&api, state);
    CHECK(fake.requests == 1, "start registers one shared panel");

    /* --------------------------------------------------- the page, built */

    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(fake_row("gameframe") == NULL && fake_row("gameframe_detail") == NULL,
        "the page offers no gameframe: plugins do not provide one");
    row = fake_row("note");
    CHECK(row && strcmp(row->text,
              "Interface scaling sizes the interface; the 3D world keeps its resolution.") == 0,
        "the explanatory note is a static label");
    CHECK(fake.config_writes == 0, "the page writes no plugin config");

    /* --------------------------- the same description serves both faces */

    key_sequence(page_keys, sizeof(page_keys));
    build_page(state, TORIRS_PANEL_VIEW_SETTINGS);
    key_sequence(settings_keys, sizeof(settings_keys));
    CHECK(strcmp(page_keys, settings_keys) == 0,
        "the settings face declares the same rows as the page face");
    build_page(state, TORIRS_PANEL_VIEW_PAGE);

    /* ------------------------------------------ the steady state is free */

    invalidates = fake.invalidates;
    option_sets = fake.option_sets;
    text_sets = fake.text_sets;
    nodes = fake.nodes;
    for( int i = 0; i < 8; i++ )
        frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(fake.invalidates == invalidates, "an unchanged page is retained");
    CHECK(fake.option_sets == option_sets && fake.text_sets == text_sets &&
          fake.value_sets == 0 && fake.height_sets == 0,
        "eight settled frames cost zero panel setters");
    CHECK(fake.nodes == nodes && fake.reidentifies == 0 && fake.redraws == 0,
        "eight settled frames declare nothing and re-identify nothing");

    /* ---------------------------------------------- the display controls */

    free(state);
    memset(&fake, 0, sizeof(fake));
    Porcelain_ResetForTesting();
    fake.display_present = true;
    /* 138 and not a round number: it is 13 past 125 and 12 short of 150, so a
     * row that TRUNCATED rather than snapped would read 125 and a test that
     * used any multiple of 25 could not tell the two apart. */
    fake.ui_scale = 138;
    fake.ui_scale_filter = 11;
    state = calloc(1, TORIRS_PLUGIN_CLIENT_SETTINGS.state_size);
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_start(&api, state);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);

    row = fake_row("ui_scale");
    CHECK(row && row->option_count == 13, "thirteen scaling steps");
    CHECK(row && strcmp(row->option_value[0], "100") == 0 &&
          strcmp(row->option_label[0], "100%") == 0,
        "scaling steps carry a percent label and an absolute value");
    CHECK(row && strcmp(row->option_value[12], "400") == 0, "the last step is 400%");
    CHECK(row && strcmp(row->selected_value, "150") == 0,
        "the live scale snaps to the nearest step");
    row = fake_row("ui_scale_filter");
    CHECK(row && row->option_count == 3, "three scaling filters");
    CHECK(row && strcmp(row->option_label[1], "Linear") == 0, "the filters are named");
    CHECK(row && strcmp(row->selected_value, "1") == 0,
        "the filter row is offset from the store's own minimum");

    pick(state, "ui_scale", "250");
    CHECK(fake.ui_scale == 250, "a scale pick writes the absolute value to the store");
    pick(state, "ui_scale_filter", "2");
    CHECK(fake.ui_scale_filter == 12,
        "a filter pick offsets its index by the store's minimum");
    CHECK(fake.config_writes == 0, "no display setting is written to plugin config");

    /* ------------------------------------------------ client scaling rows */

    CHECK(!fake_row("stretch_mode"),
        "a resizable window hides stretch mode: its buffer is the window's shape");
    row = fake_row("integer_scaling");
    CHECK(row && row->kind == TORIRS_PANEL_TOGGLE && row->value == 0 &&
          row_index("integer_scaling") == row_index("ui_scale") + 1,
        "integer scaling is a toggle beside interface scaling, off by default");
    row = fake_row("max_pixel_height");
    CHECK(row && strcmp(row->label, "Render resolution") == 0, "the limit is the render resolution");
    CHECK(row && row->option_count == 19, "nineteen listed pixel limits");
    CHECK(row && strcmp(row->option_label[0], "Match window") == 0, "the first limit is none");
    CHECK(row && strcmp(row->option_value[1], "640x360") == 0 &&
          strcmp(row->option_value[18], "7680x4320") == 0,
        "the limits are resolutions, from small to large");
    CHECK(row && strcmp(row->selected_value, "0") == 0, "no limit is the default");
    row = fake_row("high_dpi");
    CHECK(row && row->option_count == 3, "three HighDPI modes");
    CHECK(row && strcmp(row->selected_value, "0") == 0 &&
          strcmp(row->option_label[0], "Automatic") == 0,
        "automatic is the default, and unnamed before the client says what it means");
    CHECK(!fake_row("pixel_limit_policy"), "the limit has no policy: it always caps the pixels");
    row = fake_row("frame_filter");
    CHECK(row && row->option_count == 4, "four frame filters");
    CHECK(row && strcmp(row->option_label[0], "Same as interface filter") == 0,
        "the frame filter defaults to following the interface filter");
    CHECK(!fake_row("scaling_now") && !fake_row("scaling_how"),
        "no readout before anything has been presented");

    toggle(state, "integer_scaling", 1);
    CHECK(fake.display[TORIRS_DISPLAY_STRETCH_MODE] == 1, "integer scaling on is integer");
    toggle(state, "integer_scaling", 0);
    CHECK(fake.display[TORIRS_DISPLAY_STRETCH_MODE] == 0, "integer scaling off is keep aspect");

    /* The worker thread: the row reads the store, and the toggle writes it
     * both ways (the client stores it inverted; this layer never sees that). */
    row = fake_row("worker_thread");
    CHECK(row && row->kind == TORIRS_PANEL_TOGGLE && row->value == 0 &&
          strcmp(row->label, "Worker thread") == 0,
        "a Worker thread toggle reads the store");
    toggle(state, "worker_thread", 1);
    CHECK(fake.display[TORIRS_DISPLAY_WORKER_THREAD] == 1, "the Worker thread toggle turns it on");
    toggle(state, "worker_thread", 0);
    CHECK(fake.display[TORIRS_DISPLAY_WORKER_THREAD] == 0, "and off");

    /* A fixed window shows stretch mode, with integer left to the toggle. */
    fake.display[TORIRS_DISPLAY_WINDOW_FIXED] = 1;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("stretch_mode");
    CHECK(row && row->option_count == 3 && strcmp(row->option_label[0], "Keep aspect ratio") == 0 &&
          strcmp(row->option_label[1], "Stretch to fill") == 0 &&
          strcmp(row->option_label[2], "Don't stretch") == 0,
        "a fixed window offers keep aspect, stretch and don't stretch");
    pick(state, "stretch_mode", "2");
    CHECK(fake.display[TORIRS_DISPLAY_STRETCH_MODE] == 2, "stretch pick writes the store");
    fake.display[TORIRS_DISPLAY_STRETCH_MODE] = 1;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(!fake_row("stretch_mode") && fake_row("integer_scaling")->value == 1,
        "integer scaling on hides stretch mode: it places the frame itself");
    fake.display[TORIRS_DISPLAY_WINDOW_FIXED] = 0;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);

    pick(state, "max_pixel_height", "1920x1080");
    pick(state, "frame_filter", "3");
    pick(state, "high_dpi", "2");
    CHECK(fake.display[TORIRS_DISPLAY_MAX_PIXEL_WIDTH] == 1920 &&
          fake.display[TORIRS_DISPLAY_MAX_PIXEL_HEIGHT] == 1080,
        "a resolution pick writes both halves of the limit");
    CHECK(fake.display[TORIRS_DISPLAY_HIGH_DPI] == 2, "HighDPI pick writes the store");
    CHECK(fake.display[TORIRS_DISPLAY_FRAME_FILTER] == 3, "frame filter pick writes the store");
    CHECK(fake.config_writes == 0, "client scaling is not written to plugin config either");

    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("max_pixel_height");
    CHECK(row && strcmp(row->selected_value, "1920x1080") == 0, "the picked resolution is selected");

    /* A limit only preferences.ini could hold is shown as itself -- here a
     * height with no width, which a file from before resolutions holds. */
    fake.display[TORIRS_DISPLAY_MAX_PIXEL_WIDTH] = 0;
    fake.display[TORIRS_DISPLAY_MAX_PIXEL_HEIGHT] = 600;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("max_pixel_height");
    CHECK(row && row->option_count == 20 && strcmp(row->selected_value, "0x600") == 0 &&
          strcmp(row->option_label[19], "Any x 600") == 0,
        "a limit written elsewhere re-describes the page, offered as its own row rather than "
        "snapped to a neighbour");
    pick(state, "max_pixel_height", "0");
    CHECK(fake.display[TORIRS_DISPLAY_MAX_PIXEL_WIDTH] == 0 &&
          fake.display[TORIRS_DISPLAY_MAX_PIXEL_HEIGHT] == 0,
        "no limit clears both halves");

    /* The readout: what the settings add up to, and why the scale moved. */
    fake.ui_scale = 150;
    fake.readout_present = true;
    fake.display[TORIRS_DISPLAY_EFFECTIVE_UI_SCALE] = 100;
    fake.display[TORIRS_DISPLAY_LAYOUT_WIDTH] = 1920;
    fake.display[TORIRS_DISPLAY_LAYOUT_HEIGHT] = 1080;
    fake.display[TORIRS_DISPLAY_RENDER_WIDTH] = 1920;
    fake.display[TORIRS_DISPLAY_RENDER_HEIGHT] = 1080;
    fake.display[TORIRS_DISPLAY_OUTPUT_WIDTH] = 1920;
    fake.display[TORIRS_DISPLAY_OUTPUT_HEIGHT] = 1080;
    fake.display[TORIRS_DISPLAY_SCALE_ADJUSTED] = TORIRS_DISPLAY_ADJUSTED_INTEGER_ROUNDED;
    fake.display[TORIRS_DISPLAY_DENSITY] = 200;
    fake.display[TORIRS_DISPLAY_HIGH_DPI_IN_FORCE] = 2;
    fake.display[TORIRS_DISPLAY_HIGH_DPI] = 0;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("scaling_now");
    CHECK(row && strcmp(row->text,
                     "Now: world 1920x1080, interface 1920x1080 at 100%, shown 1920x1080. "
                     "150% rounded down for integer scaling.") == 0,
        "the readout says integer rounded the chosen scale down");
    row = fake_row("high_dpi_now");
    CHECK(row && strcmp(row->text, "Display density 2.00x detected; using window points.") == 0,
        "the detected density is shown under the HighDPI row");
    row = fake_row("high_dpi");
    CHECK(row && strcmp(row->option_label[0], "Automatic (window points)") == 0,
        "automatic names what it resolved to");
    CHECK(fake_row("scaling_how") != NULL, "and how the settings combine");

    fake.display[TORIRS_DISPLAY_EFFECTIVE_UI_SCALE] = 200;
    fake.display[TORIRS_DISPLAY_SCALE_ADJUSTED] = TORIRS_DISPLAY_ADJUSTED_LIMIT_RAISED;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("scaling_now");
    CHECK(row && strstr(row->text, "at 200%") && strstr(row->text, "150% of the render resolution, not of the window."),
        "a readout change re-describes the page without any setting changing");
    fake.display[TORIRS_DISPLAY_STRETCH_MODE] = 0;
    fake.display[TORIRS_DISPLAY_SCALE_ADJUSTED] =
        TORIRS_DISPLAY_ADJUSTED_LIMIT_RAISED | TORIRS_DISPLAY_ADJUSTED_LOWERED_TO_FIT;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("scaling_now");
    CHECK(row && strstr(row->text, "Lowered from 150%: the render resolution cannot fit the frame.") &&
          fake_row("stretch_mode"),
        "a limit too small for the frame names the limit, and shows stretch mode: the buffer "
        "is no longer the window's shape");

    /* ------------------------------------------------------------ renderer */

    /* One renderer on offer is not a choice: no row. */
    fake.display[TORIRS_DISPLAY_RENDERER] = 0;
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_SOFTWARE;
    fake.display[TORIRS_DISPLAY_RENDERERS_AVAILABLE] = 1 << TORIRS_RENDERER_SOFTWARE;
    fake.display[TORIRS_DISPLAY_RENDERER_REFUSED] = 0;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(!fake_row("renderer") && !fake_row("renderer_now"),
        "a lane with a single renderer offers no renderer row");

    /* A desktop GL build: Default, then Software and both OpenGL passes.
     * Default is named after the renderer it stands for (the desktop lane's
     * is Software) and is what shows with no pick saved. */
    fake.display[TORIRS_DISPLAY_RENDERER_DEFAULT] = TORIRS_RENDERER_SOFTWARE;
    fake.display[TORIRS_DISPLAY_RENDERERS_AVAILABLE] = (1 << TORIRS_RENDERER_SOFTWARE) |
                                                     (1 << TORIRS_RENDERER_OPENGL3) |
                                                     (1 << TORIRS_RENDERER_OPENGL3_DEPTH);
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer");
    CHECK(row && row->option_count == 4 && strcmp(row->option_label[0], "Default (Software)") == 0 &&
          strcmp(row->option_label[1], "Software") == 0 && strcmp(row->option_label[2], "OpenGL") == 0 &&
          strcmp(row->option_label[3], "OpenGL (depth buffer)") == 0,
        "the renderer row lists Default, then exactly what the lane can start, in order");
    CHECK(row && strcmp(row->selected_value, "0") == 0, "no pick saved: Default is selected");
    CHECK(!fake_row("renderer_now"), "nothing to explain while the pick is what is drawing");

    pick(state, "renderer", "2");
    CHECK(fake.display[TORIRS_DISPLAY_RENDERER] == 2, "a renderer pick writes the store as kind + 1");
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer_now");
    CHECK(row && strcmp(row->text, "Switching to OpenGL.") == 0,
        "until the client has swapped, the page says it is switching");

    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_OPENGL3;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer");
    CHECK(row && strcmp(row->selected_value, "2") == 0 && !fake_row("renderer_now"),
        "the swap landing re-describes the page on its own, with no status left");

    /* The start failed and the client fell back. */
    pick(state, "renderer", "3");
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_SOFTWARE;
    fake.display[TORIRS_DISPLAY_RENDERER_REFUSED] = 3;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer_now");
    CHECK(row && strcmp(row->text, "Could not start OpenGL (depth buffer). Using Software.") == 0,
        "a refused start names what was asked for and what is drawing instead");

    /* A renderer this lane does not have is refused at the fence and the
     * control is restated, not left showing it. */
    {
        int const logs = fake.logs;
        pick(state, "renderer", "6");
        CHECK(fake.display[TORIRS_DISPLAY_RENDERER] == 3 && fake.logs == logs + 1,
            "a pick the lane cannot start is refused and logged");
    }

    /* Android: Default names the GPU renderer it stands for on this device,
     * a pick of Software is stored as one, and Default again clears it. */
    fake.display[TORIRS_DISPLAY_RENDERER_REFUSED] = 0;
    fake.display[TORIRS_DISPLAY_RENDERER] = 0;
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_GLES3;
    fake.display[TORIRS_DISPLAY_RENDERER_DEFAULT] = TORIRS_RENDERER_GLES3;
    fake.display[TORIRS_DISPLAY_RENDERERS_AVAILABLE] =
        (1 << TORIRS_RENDERER_SOFTWARE) | (1 << TORIRS_RENDERER_GLES2) | (1 << TORIRS_RENDERER_GLES3);
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer");
    CHECK(row && row->option_count == 4 && strcmp(row->option_label[0], "Default (OpenGL ES 3)") == 0 &&
          strcmp(row->selected_value, "0") == 0,
        "Android's Default says it is the OpenGL ES 3 painter, and is selected");
    pick(state, "renderer", "1");
    CHECK(fake.display[TORIRS_DISPLAY_RENDERER] == 1, "Software is a pick, and stored");
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_SOFTWARE;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer");
    CHECK(row && strcmp(row->selected_value, "1") == 0 &&
          strcmp(row->option_label[0], "Default (OpenGL ES 3)") == 0,
        "under a saved Software, Default still names the painter");
    pick(state, "renderer", "0");
    CHECK(fake.display[TORIRS_DISPLAY_RENDERER] == 0, "Default clears the saved pick");
    /* On a device with no ES 3 the launch's default is the ES 2 painter. */
    fake.display[TORIRS_DISPLAY_RENDERER_DEFAULT] = TORIRS_RENDERER_GLES2;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("renderer");
    CHECK(row && strcmp(row->option_label[0], "Default (OpenGL ES 2)") == 0, "no ES 3: Default is OpenGL ES 2");

    /* ------------------------------------------------------------ dual-core */

    /* Only under a renderer that honours it: Android's two painters. */
    fake.display[TORIRS_DISPLAY_RENDERER_REFUSED] = 0;
    fake.display[TORIRS_DISPLAY_DUAL_CORE] = 0;
    fake.display[TORIRS_DISPLAY_RENDERERS_AVAILABLE] = (1 << TORIRS_RENDERER_SOFTWARE) |
                                                     (1 << TORIRS_RENDERER_GLES2) |
                                                     (1 << TORIRS_RENDERER_GLES3) |
                                                     (1 << TORIRS_RENDERER_GLES3_DEPTH);
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_SOFTWARE;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(!fake_row("dual_core"), "Software offers no Dual-core row");
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_GLES3_DEPTH;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(!fake_row("dual_core"), "the GLES3 depth renderer offers no Dual-core row");
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_GLES3;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("dual_core");
    CHECK(row && row->kind == TORIRS_PANEL_TOGGLE && row->value == 0,
        "the GLES3 painter offers Dual-core, off by default");
    toggle(state, "dual_core", 1);
    CHECK(fake.display[TORIRS_DISPLAY_DUAL_CORE] == 1, "the toggle writes the store");
    /* This fake drops set_value, so the read-back is the host's own re-declare. */
    fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_GLES2;
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("dual_core");
    CHECK(row && row->value == 1, "the GLES2 painter offers it too, and it reads back on");
    toggle(state, "dual_core", 0);
    CHECK(fake.display[TORIRS_DISPLAY_DUAL_CORE] == 0, "and turns off");
    check_rows_say_what_they_are("a painter drawing");

    /* A row that goes takes its control with it: the renderer falls back to
     * Software and the page has one row fewer, no Dual-core control and no
     * gap where it was -- the Renderer row is followed by what followed
     * Dual-core. */
    {
        int const with = fake.row_count;
        int const at = row_index("dual_core");
        char before_id[TORIRS_PLUGIN_WIDGET_ID_MAX];
        char after_id[TORIRS_PLUGIN_WIDGET_ID_MAX];
        CHECK(at > 0 && at + 1 < fake.row_count, "Dual-core sits between two rows");
        snprintf(before_id, sizeof(before_id), "%s", fake.rows[at - 1].id);
        snprintf(after_id, sizeof(after_id), "%s", fake.rows[at + 1].id);
        fake.display[TORIRS_DISPLAY_RENDERER_ACTIVE] = TORIRS_RENDERER_SOFTWARE;
        frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
        build_page(state, TORIRS_PANEL_VIEW_PAGE);
        CHECK(!fake_row("dual_core") && fake.row_count == with - 1,
            "the painter gone, its Dual-core row is gone and nothing stands in for it");
        CHECK(row_index(after_id) == row_index(before_id) + 1,
            "the rows either side of it close up");
        check_rows_say_what_they_are("Software drawing");
    }

    /* ------------------------------------------------------- Telemetry */

    /* The master is a toggle that sets the module's master, the cost row
     * says "off" while it is off, and the heaviest sources are the module's
     * own words. A fresh page, the master on and the module already rated
     * (its reading at start is the second). */
    free(state);
    memset(&fake.rows, 0, sizeof(fake.rows));
    fake.row_count = 0;
    fake.telemetry_on = true;
    fake.telemetry_reads = 1;
    fake.telemetry_sets = 0;
    Porcelain_ResetForTesting();
    state = calloc(1, TORIRS_PLUGIN_CLIENT_SETTINGS.state_size);
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_start(&api, state);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("tel_master");
    CHECK(row && row->kind == TORIRS_PANEL_TOGGLE && row->value == 1, "the Telemetry toggle reads the master on");
    row = fake_row("tel_cost");
    CHECK(row && strcmp(row->text, "1.5 us/f, 12 hooks, 2 ev/min, 1.0 KB/min") == 0, "the cost row is the module's");
    row = fake_row("tel_heaviest");
    CHECK(row && strcmp(row->text, "telemetry 0.25 us") == 0, "and so is the heaviest row");
    CHECK(fake.row_count <= 48, "the page stays inside the host's 48 controls");
    check_rows_say_what_they_are("telemetry on");
    toggle(state, "tel_master", 0);
    CHECK(fake.telemetry_sets == 1 && !fake.telemetry_on, "the toggle turns the master off");
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("tel_cost");
    CHECK(row && strcmp(row->text, "off") == 0, "and the cost row says off");
    check_rows_say_what_they_are("telemetry off");
    toggle(state, "tel_master", 1);
    CHECK(fake.telemetry_on, "and on again");

    /* The Status section is telemetry's client_monitor: shown with the
     * master off it arms nothing and samples nothing, and says so; the
     * master on arms it, off disarms it, and hidden disarms it. */
    fake.monitor_armed = 0;
    fake.monitor_samples = 0;
    toggle(state, "tel_master", 0);
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_panel_shown(&api, state, true);
    CHECK(fake.monitor_armed == 0 && fake.monitor_samples == 0, "shown with telemetry off: no arm, no sample");
    frame_with_page(state, TORIRS_PANEL_VIEW_PAGE);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    row = fake_row("st_none");
    CHECK(row && strcmp(row->text, "Off: telemetry is off") == 0, "and the section says why");
    toggle(state, "tel_master", 1);
    CHECK(fake.monitor_armed == 1 && fake.monitor_samples == 1, "telemetry on: armed and sampled at once");
    toggle(state, "tel_master", 0);
    CHECK(fake.monitor_armed == 0, "telemetry off again: disarmed");
    toggle(state, "tel_master", 1);
    CHECK(fake.monitor_armed == 1, "on: armed");
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_panel_shown(&api, state, false);
    CHECK(fake.monitor_armed == 0, "hidden: disarmed");
    toggle(state, "tel_master", 0);
    toggle(state, "tel_master", 1);
    CHECK(fake.monitor_armed == 0, "a hidden page is not armed by telemetry coming on");

    /* A build with no display store declares neither row -- the same page the
     * unported plugin built, and the reason the two reads are a gate. */
    free(state);
    memset(&fake.rows, 0, sizeof(fake.rows));
    fake.row_count = 0;
    fake.display_present = false;
    Porcelain_ResetForTesting();
    state = calloc(1, TORIRS_PLUGIN_CLIENT_SETTINGS.state_size);
    TORIRS_PLUGIN_CLIENT_SETTINGS.callbacks.on_start(&api, state);
    build_page(state, TORIRS_PANEL_VIEW_PAGE);
    CHECK(!fake_row("ui_scale") && !fake_row("ui_scale_filter"),
        "a build with no display store declares no display rows");
    CHECK(fake_row("note"), "and still declares the note");

    free(state);
    printf("client_settings_test: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
