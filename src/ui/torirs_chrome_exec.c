#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"
#include "torirs_chrome_exec.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A full restatement emits one global style command, four commands per panel
 * (OPEN, RECT, TAB, MODE), nine fixed commands per widget (ADD, HIDDEN,
 * CHECKED, FOCUS, SELECTED, the OPTIONS or GRAPH header, VALUE, TOOLTIP, and
 * one of HEIGHT or CHORD -- HEIGHT is CUSTOM's and GRAPH's, CHORD BUTTON's and
 * ICONBUTTON's, so no widget sends both), then one command per retained
 * option, visible row, span and graph item -- each bounded by its pool.
 * Include BEGIN/END because WEB's atomic-array ceiling counts its markers
 * too. Keeping this proof beside
 * the serializer makes a future model-cap increase fail the build instead of
 * creating a snapshot that can never recover. */
_Static_assert(
    2 + 1 + 4 * TORIRS_CHROME_MAX_PANELS +
            9 * TORIRS_CHROME_MAX_WIDGETS +
            TORIRS_CHROME_LEGACY_OPTIONS_TOTAL_MAX +
            TORIRS_CHROME_SELECT_OPTIONS_MAX + TORIRS_CHROME_VROW_POOL +
            TORIRS_CHROME_SPAN_POOL + TORIRS_CHROME_GRAPH_ITEMS_MAX <=
        TORIRS_CHROME_PROTOCOL_COMMAND_MAX,
    "chrome: a legal full model exceeds the atomic web transaction cap");

/* ---- helpers ------------------------------------------------------------- */

static void
chrome_copy(char* dst, int cap, char const* src)
{
    int i = 0;
    if( src )
        for( ; i < cap - 1 && src[i]; i++ )
            dst[i] = src[i];
    dst[i] = '\0';
}

/** Start a command with everything cleared and the handles set. */
static void
cmd_init(struct ToriRSChromeCmd* cmd, int kind, int panel, int widget)
{
    memset(cmd, 0, sizeof(*cmd));
    cmd->kind = kind;
    cmd->panel = panel;
    cmd->widget = widget;
    cmd->tab = -1;
    cmd->value = 0;
    /* Not zero: zero is a perfectly good widget handle, so the memset default
     * would read as "insert before widget 0" on every command that never
     * thought about position. Append is the neutral answer. */
    cmd->before_widget = -1;
}

static void
sync_emit_raw(struct ToriRSChromeSync* sync, struct ToriRSChromeCmd const* cmd)
{
    sync->cmd_count++;
    if( sync->exec.apply )
        sync->exec.apply(sync->exec.user, cmd);
}

static void
sync_transaction_begin(struct ToriRSChromeSync* sync)
{
    struct ToriRSChromeCmd begin;

    if( sync->transaction_open )
        return;
    cmd_init(&begin, TORIRS_CHROME_CMD_SYNC_BEGIN, -1, -1);
    begin.value = sync->transaction_restate ? 1 : 0;
    begin.serial = sync->transaction_restate ? sync->page_epoch : 0;
    sync_emit_raw(sync, &begin);
    sync->transaction_open = 1;
}

/** Open the executor transaction only when a real semantic delta exists. */
static void
sync_emit(struct ToriRSChromeSync* sync, struct ToriRSChromeCmd const* cmd)
{
    sync_transaction_begin(sync);
    sync_emit_raw(sync, cmd);
}

static int
sync_transaction_end(struct ToriRSChromeSync* sync, int before)
{
    struct ToriRSChromeCmd end;
    int payload;

    if( !sync->transaction_open )
        return 0;
    /* Count before END: the transaction currently contains BEGIN plus all
     * payload commands. Public Run returns payload count, as it always has. */
    payload = sync->cmd_count - before - 1;
    cmd_init(&end, TORIRS_CHROME_CMD_SYNC_END, -1, -1);
    sync_emit_raw(sync, &end);
    sync->transaction_open = 0;
    if( sync->exec.take_snapshot_request &&
        sync->exec.take_snapshot_request(sync->exec.user) )
    {
        /* END is the executor's atomic commit point. If it could not publish
         * the complete transaction, none of the speculative shadow writes
         * above describe delivered state. Forget them and keep the model's
         * journal pending; the next Run restates one authoritative snapshot. */
        ToriRSChromeSync_Invalidate(sync, sync->page_epoch);
        return -1;
    }
    return payload;
}

/** The commonest shape: a kind, a widget and an int. */
static void
sync_emit_value(struct ToriRSChromeSync* sync, int kind, int panel, int widget, int value)
{
    struct ToriRSChromeCmd cmd;
    cmd_init(&cmd, kind, panel, widget);
    cmd.value = value;
    sync_emit(sync, &cmd);
}

/**
 * Restate a widget's whole borrowed list: the count, then one command per entry.
 *
 * Clamped to what the widget says it has rather than trusting the pointer,
 * because a list is borrowed and a caller that shrank its array without telling
 * the widget would otherwise have this walk off the end of it.
 */
static void
sync_emit_options(
    struct ToriRSChromeSync* sync,
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* w,
    int panel,
    int widget)
{
    struct ToriRSChromeCmd cmd;

    cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_OPTIONS, panel, widget);
    cmd.value = w->option_count;
    cmd.x = w->structured_options ? 1 : 0;
    sync_emit(sync, &cmd);
    for( int i = 0; i < w->option_count; i++ )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_OPTION, panel, widget);
        cmd.value = i;
        if( w->structured_options )
        {
            int const at = w->structured_option_first + i;
            struct ToriRSChromeSelectOption const* option;

            if( w->structured_option_first < 0 || at < 0 ||
                at >= ui->select_option_count )
                continue;
            option = &ui->select_options[at];
            chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, option->value);
            chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, option->label);
            chrome_copy(cmd.detail, TORIRS_CHROME_TEXT_MAX, option->detail);
            cmd.x = option->enabled ? 1 : 0;
        }
        else
        {
            if( !w->options )
                continue;
            chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, w->options[i]);
        }
        sync_emit(sync, &cmd);
    }
}

/* ---- sync ---------------------------------------------------------------- */

#define SYNC_PANELS_BYTES ((size_t)TORIRS_CHROME_MAX_PANELS * sizeof(struct ToriRSChromeShadowPanel))
#define SYNC_WIDGETS_BYTES ((size_t)TORIRS_CHROME_MAX_WIDGETS * sizeof(struct ToriRSChromeShadowWidget))

void
ToriRSChromeSync_Invalidate(struct ToriRSChromeSync* sync, uint32_t page_epoch)
{
    assert(sync);
    sync->page_epoch = page_epoch;

    /* The shadow and the flags derived from it, and nothing else: `exec` and
     * `live` describe the BINDING, which has not changed -- this is a page
     * boundary, not a rebind, and taking the executor down and up again here
     * would close and reopen the window. */
    assert(sync->panels);
    assert(sync->widgets);
    memset(sync->panels, 0, SYNC_PANELS_BYTES);
    memset(sync->widgets, 0, SYNC_WIDGETS_BYTES);
    sync->primed = 0;
    /* Announced to the executor by the next transaction's SYNC_BEGIN, so the
     * drop and the replacement are one ordered pair rather than two events on
     * two frames. @see TORIRS_CHROME_CMD_SYNC_BEGIN. */
    sync->restate = 1;
    /* @see ToriRSChromeSync::check_style -- an executor that was re-mounted
     * has not been told the style either. (The scale is the binding's, which
     * a page boundary does not touch: @see ToriRSChromeSync::scale_value.) */
    sync->check_style = -1;
}

int
ToriRSChromeSync_Init(struct ToriRSChromeSync* sync, struct ToriRSChromeExec const* exec)
{
    struct ToriRSChromeShadowPanel* panels;
    struct ToriRSChromeShadowWidget* widgets;

    assert(sync);
    assert(exec);

    /* The shadow is made on the first bind and kept across rebinds (a
     * refused executor falls back to the buffer one with a second Init). */
    panels = sync->panels;
    widgets = sync->widgets;
    if( !panels )
    {
        panels = ToriMem_Alloc(ToriMem_Ui(), SYNC_PANELS_BYTES);
        assert(panels);
    }
    if( !widgets )
    {
        widgets = ToriMem_Alloc(ToriMem_Ui(), SYNC_WIDGETS_BYTES);
        assert(widgets);
    }
    memset(panels, 0, SYNC_PANELS_BYTES);
    memset(widgets, 0, SYNC_WIDGETS_BYTES);
    memset(sync, 0, sizeof(*sync));
    sync->panels = panels;
    sync->widgets = widgets;
    sync->exec = *exec;
    /* Not a style any model can hold, so the first Run states the real one --
     * @see ToriRSChromeSync::check_style. The scale is the executor's own
     * default instead -- @see ToriRSChromeSync::scale_value. */
    sync->check_style = -1;
    sync->scale_value = TORIRS_CHROME_SCALE_Q_ONE;
    sync->scale_den = TORIRS_CHROME_SCALE_Q_ONE;
    /*
     * A fresh binding is the same fact as an invalidated one -- the executor
     * holds nothing -- so the first transaction says so too. That keeps the
     * flag's meaning one sentence: SYNC_BEGIN carries 1 exactly when what
     * follows is the whole page rather than a patch to one, and an executor
     * never has to ask whether "first" and "new" are different cases.
     */
    sync->restate = 1;
    /* A fresh binding replaces no page, so it states no identity. */
    sync->page_epoch = 0;
    /* No begin at all is a valid executor -- the buffer one has nothing to
     * bring up -- and counts as having come up. */
    if( sync->exec.begin && !sync->exec.begin(sync->exec.user) )
    {
        sync->live = 0;
        return 0;
    }
    sync->live = 1;
    return 1;
}

void
ToriRSChromeSync_Shutdown(struct ToriRSChromeSync* sync)
{
    assert(sync);
    if( sync->live && sync->exec.end )
        sync->exec.end(sync->exec.user);
    ToriRSChromeSync_Free(sync);
}

void
ToriRSChromeSync_Free(struct ToriRSChromeSync* sync)
{
    if( !sync )
        return;
    ToriMem_Free(ToriMem_Ui(), sync->panels);
    ToriMem_Free(ToriMem_Ui(), sync->widgets);
    memset(sync, 0, sizeof(*sync));
}

/**
 * Is this widget one the executor should be told about at all?
 *
 * Hidden rows ARE announced -- an executor may want to keep the control and
 * hide it, exactly as the chrome does -- but a free slot is not a widget, and
 * a widget on a panel that is closed is covered by the panel's own CLOSE.
 */

/* ---- the map editor's widgets ------------------------------------------ */

/** WIDGET_ADD's two shape fields for a widget. */
static void
sync_add_shape(
    struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int* out_w, int* out_h)
{
    switch( w->kind )
    {
    case TORIRS_CHROME_W_LABEL:
        *out_w = w->label_style;
        *out_h = w->rows;
        return;
    case TORIRS_CHROME_W_CUSTOM:
    case TORIRS_CHROME_W_GRAPH:
        *out_w = 0;
        *out_h = ToriRSChrome_UnscalePx(ui->scale_q, w->view_h);
        return;
    case TORIRS_CHROME_W_TREE:
    case TORIRS_CHROME_W_RADIO:
        *out_w = w->iaux;
        *out_h = w->rows;
        return;
    case TORIRS_CHROME_W_ICONBUTTON:
        *out_w = w->ivalue;
        *out_h = 0;
        return;
    case TORIRS_CHROME_W_VLIST:
        /* A cells list (ToriRSChrome_VListCells) is shape: its rows read as
         * cells from the add on. */
        *out_w = w->iaux ? TORIRS_CHROME_VLIST_CELLS | (w->iaux & TORIRS_CHROME_VLIST_CELLS_WIDE) : 0;
        *out_h = w->rows;
        return;
    default:
        *out_w = (w->row_action ? TORIRS_CHROME_ROW_ACTION : 0) |
                 (w->row_locked ? TORIRS_CHROME_ROW_LOCKED : 0);
        *out_h = w->rows;
        return;
    }
}

static int
sync_is_editor_kind(int kind)
{
    return kind == TORIRS_CHROME_W_TREE || kind == TORIRS_CHROME_W_VLIST ||
           kind == TORIRS_CHROME_W_ICONBUTTON || kind == TORIRS_CHROME_W_SLIDER ||
           kind == TORIRS_CHROME_W_RADIO || kind == TORIRS_CHROME_W_CODE ||
           kind == TORIRS_CHROME_W_GRAPH;
}

static uint64_t
sync_ext_hash(struct ToriRSChromeWidget const* w)
{
    int const fields[6] = {
        w->ivalue, w->imin, w->imax, w->istep,
        w->kind == TORIRS_CHROME_W_CODE ? w->caret : w->iaux, w->kind
    };
    uint64_t hash = 1469598103934665603ull;
    for( int i = 0; i < 6; i++ )
    {
        hash ^= (uint64_t)(uint32_t)fields[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

/** The pool content of a VLIST/CODE/GRAPH: rows in the window with their
 *  spans, or the graph's items, restated in full. */
static void
sync_emit_rows(
    struct ToriRSChromeSync* sync,
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* w,
    int widget)
{
    struct ToriRSChromeCmd cmd;

    if( w->kind == TORIRS_CHROME_W_GRAPH )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_GRAPH, w->panel, widget);
        cmd.value = w->graph_count;
        sync_emit(sync, &cmd);
        for( int i = 0; i < w->graph_count; i++ )
        {
            struct ToriRSChromeGraphItem const* it = &ui->graph_items[w->graph_first + i];
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_GRAPH_ITEM, w->panel, widget);
            cmd.tab = it->kind;
            cmd.x = it->x;
            cmd.y = it->y;
            cmd.w = it->w;
            cmd.h = it->h;
            /* An IMAGE is never keyed and has no colour: its value is the
             * scene sprite and its colour the transparency. */
            cmd.color = it->kind == TORIRS_CHROME_GRAPH_IMAGE ? (uint32_t)it->trans : it->color;
            cmd.value = it->kind == TORIRS_CHROME_GRAPH_IMAGE ? it->scene_id : it->key;
            chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, it->text);
            sync_emit(sync, &cmd);
        }
        return;
    }
    if( w->vrow_first < 0 || w->rows <= 0 )
        return;
    for( int r = w->imin; r < w->imin + w->rows && r < w->imax; r++ )
    {
        struct ToriRSChromeVRow const* slot = &ui->vrows[w->vrow_first + r % w->rows];
        if( slot->index != r )
            continue;
        cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_ROW, w->panel, widget);
        cmd.value = r;
        chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, slot->text);
        sync_emit(sync, &cmd);
        if( w->kind != TORIRS_CHROME_W_CODE )
            continue;
        for( int s = 0; s < ui->span_count; s++ )
        {
            struct ToriRSChromeSpan const* sp = &ui->spans[s];
            if( sp->owner != widget || sp->line != r )
                continue;
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_SPAN, w->panel, widget);
            cmd.value = r;
            cmd.x = sp->start;
            cmd.y = sp->len;
            cmd.color = sp->color;
            sync_emit(sync, &cmd);
        }
    }
}

/** VALUE, TOOLTIP and pool content for one widget, as far as `flags` says
 *  anything moved. The shadow says what this executor was last told. */
static void
sync_emit_editor(
    struct ToriRSChromeSync* sync,
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* w,
    int widget,
    struct ToriRSChromeShadowWidget* sw,
    uint32_t flags)
{
    struct ToriRSChromeCmd cmd;

    if( (flags & TORIRS_CHROME_CHANGE_WIDGET_TOOLTIP) &&
        (strcmp(sw->tooltip, w->tooltip) != 0 ||
         strcmp(sw->tooltip_chord, w->tooltip_chord) != 0) )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_TOOLTIP, w->panel, widget);
        chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, w->tooltip);
        chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, w->tooltip_chord);
        sync_emit(sync, &cmd);
        chrome_copy(sw->tooltip, TORIRS_CHROME_LABEL_MAX, w->tooltip);
        chrome_copy(sw->tooltip_chord, TORIRS_CHROME_CHORD_MAX, w->tooltip_chord);
    }
    /* The keycap or badge: BUTTON and ICONBUTTON only, which is also what
     * keeps the snapshot bound -- neither kind ever sends a HEIGHT. */
    if( (flags & TORIRS_CHROME_CHANGE_WIDGET_CHORD) &&
        (w->kind == TORIRS_CHROME_W_BUTTON || w->kind == TORIRS_CHROME_W_ICONBUTTON) &&
        strcmp(sw->chord, w->chord) != 0 )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_CHORD, w->panel, widget);
        chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, w->chord);
        sync_emit(sync, &cmd);
        chrome_copy(sw->chord, TORIRS_CHROME_CHORD_MAX, w->chord);
    }
    if( !sync_is_editor_kind(w->kind) )
        return;
    if( flags & (TORIRS_CHROME_CHANGE_WIDGET_VALUE | TORIRS_CHROME_CHANGE_WIDGET_ROWS) )
    {
        uint64_t const hash = sync_ext_hash(w);
        if( !sw->ext_known || sw->ext_hash != hash )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_VALUE, w->panel, widget);
            cmd.value = w->ivalue;
            cmd.x = w->imin;
            cmd.y = w->imax;
            cmd.w = w->istep;
            cmd.h = w->kind == TORIRS_CHROME_W_CODE ? w->caret : w->iaux;
            sync_emit(sync, &cmd);
            sw->ext_known = 1;
            sw->ext_hash = hash;
        }
    }
    if( (flags & TORIRS_CHROME_CHANGE_WIDGET_ROWS) &&
        (w->kind == TORIRS_CHROME_W_VLIST || w->kind == TORIRS_CHROME_W_CODE ||
         w->kind == TORIRS_CHROME_W_GRAPH) &&
        (!sw->rows_known || sw->rows_rev != w->rows_rev) )
    {
        sync_emit_rows(sync, ui, w, widget);
        sw->rows_known = 1;
        sw->rows_rev = w->rows_rev;
    }
}

/** PANEL_MODE, when a panel's modal flag or dock differs from what was sent.
 *  A panel in the default mode is never told it. */
static void
sync_emit_panel_mode(
    struct ToriRSChromeSync* sync,
    struct ToriRSChromePanel const* p,
    int panel,
    struct ToriRSChromeShadowPanel* sp)
{
    struct ToriRSChromeCmd cmd;
    int const flags = p->modal ? TORIRS_CHROME_PANEL_MODE_MODAL : 0;
    int const known = sp->mode_known ? 1 : 0;

    if( known && sp->mode_flags == flags && sp->dock == p->dock && sp->dock_size == p->dock_size )
        return;
    if( !known && flags == 0 && p->dock == TORIRS_CHROME_DOCK_NONE )
    {
        sp->mode_known = 1;
        return;
    }
    cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_MODE, panel, -1);
    cmd.value = flags;
    cmd.x = p->dock;
    cmd.w = p->dock_size;
    sync_emit(sync, &cmd);
    sp->mode_known = 1;
    sp->mode_flags = flags;
    sp->dock = p->dock;
    sp->dock_size = p->dock_size;
}

static int
sync_widget_relevant(struct ToriRSChrome const* ui, int widget)
{
    struct ToriRSChromeWidget const* w = &ui->widgets[widget];
    if( w->kind == TORIRS_CHROME_W_FREE )
        return 0;
    if( w->panel < 0 || w->panel >= ui->panel_count )
        return 0;
    return ui->panels[w->panel].visible;
}

/**
 * Which row a freshly added one must precede, named by handle. -1 = append.
 *
 * The model's own row list is the order the page is in, so the answer is the
 * first later sibling the executor ALREADY HAS. A later sibling it does not
 * have yet cannot be an anchor -- naming it would leave the presentation to
 * guess -- and there is never one behind such a row either, because the walk
 * that creates them runs in row order. So the two cases collapse: append.
 *
 * This is what makes a re-identified row stay put. Its own shadow was just
 * cleared by the REMOVE, its neighbours' were not, and the row after it is
 * still live -- so the ADD that follows names it and lands back in place
 * instead of at the bottom of the page.
 */
static int
sync_insert_before(
    struct ToriRSChromeSync const* sync, struct ToriRSChrome const* ui, int widget)
{
    assert(sync);
    assert(ui);
    assert(widget >= 0);
    assert(widget < ui->widget_count);

    for( int at = ui->widgets[widget].next; at >= 0; at = ui->widgets[at].next )
    {
        if( !sync_widget_relevant(ui, at) )
            continue;
        if( sync->widgets[at].live )
            return at;
    }
    return -1;
}

static int
sync_gcd(int a, int b)
{
    while( b )
    {
        int const t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/**
 * State the page zoom, if this executor does not hold it: SCALE with
 * `value` / `w` = (q * 100) / (4 * density), q the page's scale and density
 * its own device pixels per CSS pixel (ToriRSChrome_SetPageScale), reduced by
 * gcd(100, density) -- q / 4 on a page of density 100, as before. Compared
 * against what the executor holds as a ratio, so a 2x chrome on a 2x page
 * (8 / 8) is the same no-zoom as the seed (4 / 4) and sends nothing.
 * @see TORIRS_CHROME_CMD_SCALE.
 */
static void
sync_scale(struct ToriRSChromeSync* sync, struct ToriRSChrome const* ui)
{
    struct ToriRSChromeCmd cmd;
    int const q = ui->page_scale_q > 0 ? ui->page_scale_q : ui->scale_q;
    int const density = ui->page_density_percent;
    int const g = sync_gcd(100, density);
    int const value = q * (100 / g);
    int const den = TORIRS_CHROME_SCALE_Q_ONE * (density / g);

    assert(density > 0);
    if( (long long)value * sync->scale_den == (long long)sync->scale_value * den &&
        sync->scale_text == ui->text_smooth )
        return;
    cmd_init(&cmd, TORIRS_CHROME_CMD_SCALE, -1, -1);
    cmd.value = value;
    cmd.w = den;
    cmd.h = ui->text_smooth;
    sync_emit(sync, &cmd);
    sync->scale_value = value;
    sync->scale_den = den;
    sync->scale_text = ui->text_smooth;
}

/**
 * A CUSTOM well's height in the LOGICAL units a command carries.
 *
 * One formula, used by the ADD that first states it and by the comparison that
 * notices it moved -- two spellings of this rounded differently at some scales
 * and would resend the height every frame, or never.
 */
static int
sync_custom_logical_h(
    struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    return ToriRSChrome_UnscalePx(ui->scale_q, w->view_h);
}

/** Full catch-up only: initial bind, explicit rebind, or lost change queue. */
static int
sync_snapshot(struct ToriRSChromeSync* sync, struct ToriRSChrome const* ui)
{
    int const before = sync->cmd_count;
    struct ToriRSChromeCmd cmd;

    assert(sync);
    assert(ui);
    if( !sync->live )
        return 0;
    /* A snapshot replaces the executor's retained page as one transaction. */
    sync->transaction_restate = 1;
    sync_transaction_begin(sync);

    /*
     * The checkbox style, before any panel.
     *
     * First because it is a property of the whole chrome and an executor that
     * hears it after the rows have been declared has already placed and sized
     * every checkbox against the wrong art. Ahead of the panel CLOSE pass too,
     * which costs nothing: closes carry no geometry.
     */
    if( sync->check_style != ui->check_style )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_CHECK_STYLE, -1, -1);
        cmd.value = ui->check_style;
        sync_emit(sync, &cmd);
        sync->check_style = ui->check_style;
    }
    /* The scale, for the same reason and in the same place. */
    sync_scale(sync, ui);

    /*
     * Panels first, and closes before opens.
     *
     * An executor is entitled to assume a widget's panel exists when it hears
     * about the widget, and that nothing survives a panel it was told closed.
     * Doing the closes in their own pass is what makes that true even when a
     * panel is hidden in the same frame another is shown.
     */
    for( int i = 0; i < TORIRS_CHROME_MAX_PANELS; i++ )
    {
        struct ToriRSChromeShadowPanel* sp = &sync->panels[i];
        int const alive = i < ui->panel_count && ui->panels[i].visible;

        if( sp->live && !alive )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_CLOSE, i, -1);
            sync_emit(sync, &cmd);
            memset(sp, 0, sizeof(*sp));
            /* Every row of it went with it, so the shadow must forget them or
             * the next Run would emit a REMOVE for each one on a panel the
             * executor no longer has. */
            for( int j = 0; j < TORIRS_CHROME_MAX_WIDGETS; j++ )
                if( sync->widgets[j].live && sync->widgets[j].panel == i )
                    memset(&sync->widgets[j], 0, sizeof(sync->widgets[j]));
        }
    }

    for( int i = 0; i < ui->panel_count; i++ )
    {
        struct ToriRSChromePanel const* p = &ui->panels[i];
        struct ToriRSChromeShadowPanel* sp = &sync->panels[i];

        if( !p->visible )
            continue;

        if( !sp->live )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_OPEN, i, -1);
            cmd.value = p->style;
            chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, p->title);
            sync_emit(sync, &cmd);
            sp->live = 1;
            sp->mount = ++sync->next_panel_mount;
            if( sp->mount == 0 )
                sp->mount = ++sync->next_panel_mount;
            sp->style = p->style;
            chrome_copy(sp->title, TORIRS_CHROME_LABEL_MAX, p->title);
            /* Force the rect and tab below to be sent for a new panel. */
            sp->x = sp->y = sp->w = sp->h = -1;
            sp->active_tab = -1;
        }
        else if( strcmp(sp->title, p->title) != 0 )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_TITLE, i, -1);
            chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, p->title);
            sync_emit(sync, &cmd);
            chrome_copy(sp->title, TORIRS_CHROME_LABEL_MAX, p->title);
        }

        if( sp->x != p->x || sp->y != p->y || sp->w != p->w || sp->h != p->h )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_RECT, i, -1);
            cmd.x = p->x;
            cmd.y = p->y;
            cmd.w = p->w;
            cmd.h = p->h;
            sync_emit(sync, &cmd);
            sp->x = p->x;
            sp->y = p->y;
            sp->w = p->w;
            sp->h = p->h;
        }
        if( sp->active_tab != p->active_tab )
        {
            sync_emit_value(sync, TORIRS_CHROME_CMD_PANEL_TAB, i, -1, p->active_tab);
            sp->active_tab = p->active_tab;
        }
        sync_emit_panel_mode(sync, p, i, sp);
    }

    /* Removals before additions, for the same reason panel closes come first:
     * a handle freed this frame can be reused by an add in the same frame, and
     * an executor told "add 7" before "remove 7" would end up with neither. */
    for( int i = 0; i < TORIRS_CHROME_MAX_WIDGETS; i++ )
    {
        struct ToriRSChromeShadowWidget* sw = &sync->widgets[i];
        if( !sw->live )
            continue;
        if( i < ui->widget_count && sync_widget_relevant(ui, i) &&
            ui->widgets[i].serial == sw->serial &&
            (ui->widgets[i].intent_serial
                 ? ui->widgets[i].intent_serial
                 : (uint32_t)ui->widgets[i].serial) == sw->intent_serial )
            continue;
        sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_REMOVE, sw->panel, i, 0);
        memset(sw, 0, sizeof(*sw));
    }

    /*
     * In ROW order, walking each panel's own list -- not by handle index.
     *
     * The array order is allocation order, and the free list makes those two
     * diverge the moment a panel is cleared and rebuilt. An executor that
     * creates its controls in the order the ADDs arrive would then lay the
     * window out in the order rows were first created rather than the order
     * they are in now -- the Save button above the settings it commits, which
     * is exactly how this was found. The row list is the model's own order, so
     * emitting in it means an executor never has to sort.
     */
    for( int p = 0; p < ui->panel_count; p++ )
    {
        if( !ui->panels[p].visible )
            continue;
    for( int i = ui->panels[p].first_widget; i >= 0; i = ui->widgets[i].next )
    {
        struct ToriRSChromeWidget const* w = &ui->widgets[i];
        struct ToriRSChromeShadowWidget* sw = &sync->widgets[i];

        if( !sync_widget_relevant(ui, i) )
            continue;

        if( !sw->live )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_ADD, w->panel, i);
            cmd.value = w->kind;
            cmd.tab = w->tab;
            cmd.color = w->color;
            /* Kind-specific immutable shape. LISTROW carries its furniture;
             * LABEL carries the semantic component kind the DOM must create.
             * A shape change is a new widget with a new serial, never a
             * property patch. */
            sync_add_shape(ui, w, &cmd.w, &cmd.h);
            cmd.serial = w->intent_serial ? w->intent_serial : (uint32_t)w->serial;
            cmd.before_widget = sync_insert_before(sync, ui, i);
            chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, w->label);
            chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, w->text);
            sync_emit(sync, &cmd);

            sw->live = 1;
            sw->serial = w->serial;
            sw->intent_serial = cmd.serial;
            sw->kind = w->kind;
            sw->panel = w->panel;
            sw->panel_mount = sync->panels[w->panel].mount;
            sw->tab = w->tab;
            sw->color = w->color;
            chrome_copy(sw->label, TORIRS_CHROME_LABEL_MAX, w->label);
            chrome_copy(sw->text, TORIRS_CHROME_INPUT_MAX, w->text);
            /* Everything below is compared against a value the ADD did not
             * carry, so seed the shadow with an impossible one to force the
             * first statement of each. */
            sw->hidden = -1;
            sw->checked = -1;
            sw->selected = -2;
            sw->option_count = -1;
            sw->options_hash = 0;
            sw->focused = -1;
            /* The ADD *did* carry this one, so the shadow starts from what the
             * executor was told rather than from an impossible value. */
            sw->view_h = cmd.h;
        }
        else
        {
            if( (w->kind == TORIRS_CHROME_W_CUSTOM || w->kind == TORIRS_CHROME_W_GRAPH) &&
                sw->view_h != sync_custom_logical_h(ui, w) )
            {
                cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_HEIGHT, w->panel, i);
                cmd.h = sync_custom_logical_h(ui, w);
                sync_emit(sync, &cmd);
                sw->view_h = cmd.h;
            }
            if( strcmp(sw->label, w->label) != 0 )
            {
                cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_LABEL, w->panel, i);
                chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, w->label);
                sync_emit(sync, &cmd);
                chrome_copy(sw->label, TORIRS_CHROME_LABEL_MAX, w->label);
            }
            if( strcmp(sw->text, w->text) != 0 )
            {
                cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_TEXT, w->panel, i);
                chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, w->text);
                sync_emit(sync, &cmd);
                chrome_copy(sw->text, TORIRS_CHROME_INPUT_MAX, w->text);
            }
            if( sw->color != w->color )
            {
                cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_COLOR, w->panel, i);
                cmd.color = w->color;
                sync_emit(sync, &cmd);
                sw->color = w->color;
            }
        }

        if( sw->hidden != w->hidden )
        {
            sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_HIDDEN, w->panel, i, w->hidden);
            sw->hidden = w->hidden;
        }
        if( sw->checked != w->checked )
        {
            sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_CHECKED, w->panel, i, w->checked);
            sw->checked = w->checked;
        }
        {
            int const focused = ui->focus == i ? 1 : 0;
            if( sw->focused != focused )
            {
                sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_FOCUS, w->panel, i, focused);
                sw->focused = focused;
            }
        }
        /* The list before the selection into it: an executor that rebuilds a
         * DOM select on OPTIONS would otherwise clamp a selection it
         * has not been told how to hold. */
        if( sw->option_count != w->option_count ||
            sw->options_hash != w->options_hash )
        {
            sync_emit_options(sync, ui, w, w->panel, i);
            sw->option_count = w->option_count;
            sw->options_hash = w->options_hash;
            /* The list changed under it, so the selection must be restated
             * whether or not its index happens to be the same number. */
            sw->selected = -2;
        }
        {
            /* What "selected" means, per kind -- see the command's own note.
             * A TEXTAREA's is WHICH LINE IS AT THE TOP of its box, which is the
             * one thing a presentation that cannot scroll a control of its own
             * (the in-canvas buffer, whose rows are drawn) needs in order
             * to show the same window of a long list the model is showing. */
            int const sel =
                w->kind == TORIRS_CHROME_W_TEXTAREA ? w->scroll : w->selected;
            if( sw->selected != sel )
            {
                /* The chosen option's own string rides along with its index,
                 * for the same reason INTENT_PICK carries both: an executor
                 * that shows the value as TEXT (the in-canvas closed
                 * dropdown) would otherwise need its own copy of the whole
                 * list just to turn the index back into a word. Executors
                 * holding a DOM select may ignore it. */
                cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_SELECTED, w->panel, i);
                cmd.value = sel;
                if( sel >= 0 && sel < w->option_count )
                    chrome_copy(
                        cmd.text,
                        TORIRS_CHROME_TEXT_MAX,
                        w->structured_options
                            ? ToriRSChrome_DropdownOptionValue(ui, i, sel)
                            : (w->options ? w->options[sel] : ""));
                sync_emit(sync, &cmd);
                sw->selected = sel;
            }
        }
        sync_emit_editor(sync, ui, w, i, sw, TORIRS_CHROME_CHANGE_WIDGET_ALL);
    }
    }

    sync->primed = 1;
    return sync_transaction_end(sync, before);
}

/** Refresh one queued panel only; never discovers work by walking siblings. */
static void
sync_refresh_panel(
    struct ToriRSChromeSync* sync,
    struct ToriRSChrome const* ui,
    int panel,
    uint32_t flags)
{
    struct ToriRSChromeShadowPanel* sp;
    struct ToriRSChromePanel const* p;
    struct ToriRSChromeCmd cmd;
    int alive;

    if( panel < 0 || panel >= TORIRS_CHROME_MAX_PANELS )
        return;
    sp = &sync->panels[panel];
    alive = panel < ui->panel_count && ui->panels[panel].visible;
    if( sp->live &&
        (((flags & TORIRS_CHROME_CHANGE_PANEL_LIFECYCLE) && !alive) ||
         (alive && sp->style != ui->panels[panel].style)) )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_CLOSE, panel, -1);
        sync_emit(sync, &cmd);
        /* Children are invalidated by this mount changing. No widget-shadow
         * scan is needed here; a later refresh compares its saved mount. */
        sp->live = 0;
    }
    if( !alive )
        return;

    p = &ui->panels[panel];
    if( !sp->live )
    {
        uint32_t mount;
        cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_OPEN, panel, -1);
        cmd.value = p->style;
        chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, p->title);
        sync_emit(sync, &cmd);
        mount = ++sync->next_panel_mount;
        if( mount == 0 )
            mount = ++sync->next_panel_mount;
        memset(sp, 0, sizeof(*sp));
        sp->live = 1;
        sp->mount = mount;
        sp->style = p->style;
        chrome_copy(sp->title, TORIRS_CHROME_LABEL_MAX, p->title);
        sp->x = sp->y = sp->w = sp->h = -1;
        sp->active_tab = -1;
        flags |= TORIRS_CHROME_CHANGE_PANEL_ALL;
    }
    else if( (flags & TORIRS_CHROME_CHANGE_PANEL_TITLE) &&
             strcmp(sp->title, p->title) != 0 )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_TITLE, panel, -1);
        chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, p->title);
        sync_emit(sync, &cmd);
        chrome_copy(sp->title, TORIRS_CHROME_LABEL_MAX, p->title);
    }

    if( (flags & TORIRS_CHROME_CHANGE_PANEL_RECT) &&
        (sp->x != p->x || sp->y != p->y || sp->w != p->w || sp->h != p->h) )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_RECT, panel, -1);
        cmd.x = p->x;
        cmd.y = p->y;
        cmd.w = p->w;
        cmd.h = p->h;
        sync_emit(sync, &cmd);
        sp->x = p->x;
        sp->y = p->y;
        sp->w = p->w;
        sp->h = p->h;
    }
    if( (flags & TORIRS_CHROME_CHANGE_PANEL_TAB) &&
        sp->active_tab != p->active_tab )
    {
        sync_emit_value(sync, TORIRS_CHROME_CMD_PANEL_TAB, panel, -1, p->active_tab);
        sp->active_tab = p->active_tab;
    }
    if( flags & TORIRS_CHROME_CHANGE_PANEL_MODE )
        sync_emit_panel_mode(sync, p, panel, sp);
}

static void
sync_close_panel(struct ToriRSChromeSync* sync, int panel)
{
    struct ToriRSChromeCmd cmd;

    if( panel < 0 || panel >= TORIRS_CHROME_MAX_PANELS || !sync->panels[panel].live )
        return;
    cmd_init(&cmd, TORIRS_CHROME_CMD_PANEL_CLOSE, panel, -1);
    sync_emit(sync, &cmd);
    /* Keep the mount number. Its inequality is the O(1) invalidation of all
     * child shadows that belonged to the closed executor subtree. */
    sync->panels[panel].live = 0;
}

static uint32_t
sync_widget_identity(struct ToriRSChromeWidget const* w)
{
    return w->intent_serial ? w->intent_serial : (uint32_t)w->serial;
}

/** Refresh one queued widget only, comparing its constant-size field set. */
static void
sync_refresh_widget(
    struct ToriRSChromeSync* sync,
    struct ToriRSChrome const* ui,
    int widget,
    int serial,
    uint32_t flags)
{
    struct ToriRSChromeWidget const* w;
    struct ToriRSChromeShadowWidget* sw;
    struct ToriRSChromeShadowPanel* sp;
    struct ToriRSChromeCmd cmd;
    uint32_t identity;

    if( widget < 0 || widget >= ui->widget_count ||
        ui->widgets[widget].kind == TORIRS_CHROME_W_FREE ||
        ui->widgets[widget].serial != serial )
        return;
    w = &ui->widgets[widget];
    if( !sync_widget_relevant(ui, widget) )
        return;

    /* A correctly recorded open precedes its child refresh. Keep this guard so
     * a recovered/custom producer cannot violate the command-stream contract. */
    if( !sync->panels[w->panel].live )
        sync_refresh_panel(sync, ui, w->panel, TORIRS_CHROME_CHANGE_PANEL_ALL);
    sp = &sync->panels[w->panel];
    if( !sp->live )
        return;

    sw = &sync->widgets[widget];
    if( sw->live && sw->panel_mount != sp->mount )
        memset(sw, 0, sizeof(*sw));

    identity = sync_widget_identity(w);
    if( sw->live &&
        (sw->serial != w->serial || sw->intent_serial != identity ||
         sw->kind != w->kind || sw->panel != w->panel || sw->tab != w->tab) )
    {
        sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_REMOVE, sw->panel, widget, 0);
        memset(sw, 0, sizeof(*sw));
    }

    if( !sw->live )
    {
        cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_ADD, w->panel, widget);
        cmd.value = w->kind;
        cmd.tab = w->tab;
        cmd.color = w->color;
        sync_add_shape(ui, w, &cmd.w, &cmd.h);
        cmd.serial = identity;
        /* The row that carried the REMOVE just above is coming back between
         * the same neighbours. Without this the executor appends and a
         * re-identified middle row drops to the bottom of the page. */
        cmd.before_widget = sync_insert_before(sync, ui, widget);
        chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, w->label);
        chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, w->text);
        sync_emit(sync, &cmd);

        sw->live = 1;
        sw->serial = w->serial;
        sw->intent_serial = identity;
        sw->kind = w->kind;
        sw->panel = w->panel;
        sw->panel_mount = sp->mount;
        sw->tab = w->tab;
        sw->color = w->color;
        sw->view_h = cmd.h;
        chrome_copy(sw->label, TORIRS_CHROME_LABEL_MAX, w->label);
        chrome_copy(sw->text, TORIRS_CHROME_INPUT_MAX, w->text);
        sw->hidden = -1;
        sw->checked = -1;
        sw->selected = -2;
        sw->option_count = -1;
        sw->options_hash = 0;
        sw->focused = -1;
        flags |= TORIRS_CHROME_CHANGE_WIDGET_ALL;
    }
    else
    {
        if( (flags & TORIRS_CHROME_CHANGE_WIDGET_HEIGHT) &&
            (w->kind == TORIRS_CHROME_W_CUSTOM || w->kind == TORIRS_CHROME_W_GRAPH) &&
            sw->view_h != sync_custom_logical_h(ui, w) )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_HEIGHT, w->panel, widget);
            cmd.h = sync_custom_logical_h(ui, w);
            sync_emit(sync, &cmd);
            sw->view_h = cmd.h;
        }
        if( (flags & TORIRS_CHROME_CHANGE_WIDGET_LABEL) &&
            strcmp(sw->label, w->label) != 0 )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_LABEL, w->panel, widget);
            chrome_copy(cmd.label, TORIRS_CHROME_LABEL_MAX, w->label);
            sync_emit(sync, &cmd);
            chrome_copy(sw->label, TORIRS_CHROME_LABEL_MAX, w->label);
        }
        if( (flags & TORIRS_CHROME_CHANGE_WIDGET_TEXT) &&
            strcmp(sw->text, w->text) != 0 )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_TEXT, w->panel, widget);
            chrome_copy(cmd.text, TORIRS_CHROME_TEXT_MAX, w->text);
            sync_emit(sync, &cmd);
            chrome_copy(sw->text, TORIRS_CHROME_INPUT_MAX, w->text);
        }
        if( (flags & TORIRS_CHROME_CHANGE_WIDGET_COLOR) && sw->color != w->color )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_COLOR, w->panel, widget);
            cmd.color = w->color;
            sync_emit(sync, &cmd);
            sw->color = w->color;
        }
    }

    if( (flags & TORIRS_CHROME_CHANGE_WIDGET_HIDDEN) && sw->hidden != w->hidden )
    {
        sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_HIDDEN, w->panel, widget, w->hidden);
        sw->hidden = w->hidden;
    }
    if( (flags & TORIRS_CHROME_CHANGE_WIDGET_CHECKED) && sw->checked != w->checked )
    {
        sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_CHECKED, w->panel, widget, w->checked);
        sw->checked = w->checked;
    }
    {
        int const focused = ui->focus == widget ? 1 : 0;
        if( (flags & TORIRS_CHROME_CHANGE_WIDGET_FOCUS) && sw->focused != focused )
        {
            sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_FOCUS, w->panel, widget, focused);
            sw->focused = focused;
        }
    }
    if( (flags & TORIRS_CHROME_CHANGE_WIDGET_OPTIONS) &&
        (sw->option_count != w->option_count ||
         sw->options_hash != w->options_hash) )
    {
        sync_emit_options(sync, ui, w, w->panel, widget);
        sw->option_count = w->option_count;
        sw->options_hash = w->options_hash;
        sw->selected = -2;
    }
    {
        int const selected =
            w->kind == TORIRS_CHROME_W_TEXTAREA ? w->scroll : w->selected;
        if( (flags & (TORIRS_CHROME_CHANGE_WIDGET_SELECTED |
                      TORIRS_CHROME_CHANGE_WIDGET_OPTIONS)) &&
            sw->selected != selected )
        {
            cmd_init(&cmd, TORIRS_CHROME_CMD_WIDGET_SELECTED, w->panel, widget);
            cmd.value = selected;
            if( selected >= 0 && selected < w->option_count )
                chrome_copy(
                    cmd.text,
                    TORIRS_CHROME_TEXT_MAX,
                    w->structured_options
                        ? ToriRSChrome_DropdownOptionValue(ui, widget, selected)
                        : (w->options ? w->options[selected] : ""));
            sync_emit(sync, &cmd);
            sw->selected = selected;
        }
    }
    sync_emit_editor(sync, ui, w, widget, sw, flags);
}

static void
sync_remove_widget(
    struct ToriRSChromeSync* sync, int panel, int widget, int serial)
{
    struct ToriRSChromeShadowWidget* sw;

    if( widget < 0 || widget >= TORIRS_CHROME_MAX_WIDGETS )
        return;
    sw = &sync->widgets[widget];
    if( !sw->live || sw->serial != serial )
        return;
    /* A close already removed this subtree at the executor. */
    if( panel >= 0 && panel < TORIRS_CHROME_MAX_PANELS &&
        sync->panels[panel].live && sw->panel_mount == sync->panels[panel].mount )
        sync_emit_value(sync, TORIRS_CHROME_CMD_WIDGET_REMOVE, panel, widget, 0);
    memset(sw, 0, sizeof(*sw));
}

int
ToriRSChromeSync_Run(struct ToriRSChromeSync* sync, struct ToriRSChrome* ui)
{
    int const before = sync ? sync->cmd_count : 0;
    int payload;
    int full;

    assert(sync);
    assert(ui);
    sync->last_run_restate = 0;
    if( !sync->live )
        return 0;
    if( sync->exec.take_snapshot_request &&
        sync->exec.take_snapshot_request(sync->exec.user) )
        /* The executor retained an incomplete/failed transaction. Treat that
         * exactly like a reconnect: replace its page once before any delta. */
        ToriRSChromeSync_Invalidate(sync, sync->page_epoch);
    /* BUFFER is not an external executor. Its authoritative retained model is
     * drawn directly in-canvas, so acknowledge queued semantic events without
     * building commands or shadows that nobody can consume. A later WEB/
     * BROWSER bind starts with its mandatory full snapshot. */
    if( !sync->exec.apply )
    {
        ToriRSChrome_ChangeJournalAcknowledge(ui);
        sync->primed = 1;
        sync->restate = 0;
        return 0;
    }

    full = !sync->primed || sync->restate || ui->change_lost;
    sync->transaction_open = 0;
    sync->transaction_restate = full;
    if( full )
    {
        memset(sync->panels, 0, SYNC_PANELS_BYTES);
        memset(sync->widgets, 0, SYNC_WIDGETS_BYTES);
        sync->check_style = -1;
        payload = sync_snapshot(sync, ui);
        if( payload < 0 )
            return 0;
        sync->restate = 0;
        ToriRSChrome_ChangeJournalAcknowledge(ui);
        sync->last_run_restate = 1;
        return payload;
    }

    /* The steady-state retained path: one count test, no transaction and no
     * tree/shadow walk on an idle frame. */
    if( ui->change_count == 0 )
        return 0;

    /* Validate once, then drain in protocol order. The five bounded passes are
     * still O(number of queued changes); unlike the old implementation none
     * ranges over panel/widget capacity. Removals precede additions even when
     * a handle was recycled earlier in the same model frame. */
    for( int i = 0; i < ui->change_count; i++ )
    {
        sync->change_visit_count++;
        if( ui->changes[i].kind == 0 )
            continue;
        else if( ui->changes[i].kind < TORIRS_CHROME_CHANGE_PANEL ||
                 ui->changes[i].kind > TORIRS_CHROME_CHANGE_SCALE )
            ui->change_lost = 1;
    }
    if( ui->change_lost )
    {
        /* Commit no prefix from a corrupt journal. The next Run performs the
         * same one-shot full recovery used for an ordinary queue overflow. */
        ToriRSChrome_ChangeJournalAcknowledge(ui);
        ui->change_lost = 1;
        return 0;
    }
    for( int i = 0; i < ui->change_count; i++ )
    {
        sync->change_visit_count++;
        if( ui->changes[i].kind == TORIRS_CHROME_CHANGE_CHECK_STYLE &&
            sync->check_style != ui->check_style )
        {
            struct ToriRSChromeCmd cmd;
            cmd_init(&cmd, TORIRS_CHROME_CMD_CHECK_STYLE, -1, -1);
            cmd.value = ui->check_style;
            sync_emit(sync, &cmd);
            sync->check_style = ui->check_style;
        }
        else if( ui->changes[i].kind == TORIRS_CHROME_CHANGE_SCALE )
            sync_scale(sync, ui);
    }
    for( int i = 0; i < ui->change_count; i++ )
    {
        sync->change_visit_count++;
        if( ui->changes[i].kind == TORIRS_CHROME_CHANGE_PANEL_CLOSE )
            sync_close_panel(sync, ui->changes[i].panel);
    }
    for( int i = 0; i < ui->change_count; i++ )
    {
        sync->change_visit_count++;
        if( ui->changes[i].kind == TORIRS_CHROME_CHANGE_PANEL )
            sync_refresh_panel(
                sync,
                ui,
                ui->changes[i].panel,
                ui->changes[i].flags);
    }
    /* A lifecycle refresh may have closed the whole panel. Do it before child
     * removals so those removals collapse against the invalidated mount rather
     * than sending one redundant command per row immediately before CLOSE. */
    for( int i = 0; i < ui->change_count; i++ )
    {
        sync->change_visit_count++;
        if( ui->changes[i].kind == TORIRS_CHROME_CHANGE_WIDGET_REMOVE )
            sync_remove_widget(
                sync,
                ui->changes[i].panel,
                ui->changes[i].widget,
                ui->changes[i].serial);
    }
    for( int i = 0; i < ui->change_count; i++ )
    {
        sync->change_visit_count++;
        if( ui->changes[i].kind == TORIRS_CHROME_CHANGE_WIDGET )
            sync_refresh_widget(
                sync,
                ui,
                ui->changes[i].widget,
                ui->changes[i].serial,
                ui->changes[i].flags);
    }
    payload = sync_transaction_end(sync, before);
    if( payload < 0 )
        return 0;
    ToriRSChrome_ChangeJournalAcknowledge(ui);
    return payload;
}

/* ---- intents ------------------------------------------------------------- */

/** The intent names a live widget of `kind`. */
static int
intent_widget_is(
    struct ToriRSChrome const* ui, struct ToriRSChromeIntent const* intent, int kind)
{
    return intent->widget >= 0 && intent->widget < ui->widget_count &&
           ui->widgets[intent->widget].kind == kind;
}

/**
 * A GESTURE intent's numbers, "dx dy fingers scale_q16 radians_q16 phase":
 * six decimal ints, single spaces or more. 0 when the text is not that --
 * the browser's word, so a bad one is dropped like any unknown intent.
 */
static int
intent_gesture_numbers(char const* text, struct ToriRSChromeGesture* out)
{
    long values[6];
    char const* at = text;

    for( int i = 0; i < 6; i++ )
    {
        long v = 0;
        int negative = 0;
        int digits = 0;
        while( *at == ' ' )
            at++;
        if( *at == '-' )
        {
            negative = 1;
            at++;
        }
        while( *at >= '0' && *at <= '9' && digits < 10 )
        {
            v = v * 10 + (*at - '0');
            at++;
            digits++;
        }
        if( digits == 0 || (*at >= '0' && *at <= '9') )
            return 0;
        values[i] = negative ? -v : v;
        if( values[i] > 2147483000L || values[i] < -2147483000L )
            return 0;
    }
    while( *at == ' ' )
        at++;
    if( *at != '\0' )
        return 0;
    if( values[5] < TORIRS_CHROME_GESTURE_BEGIN || values[5] > TORIRS_CHROME_GESTURE_END )
        return 0;
    memset(out, 0, sizeof(*out));
    out->dx = (int)values[0];
    out->dy = (int)values[1];
    out->fingers = (int)values[2];
    out->scale_q16 = (int)values[3];
    out->radians_q16 = (int)values[4];
    out->phase = (int)values[5];
    return 1;
}

int
ToriRSChromeIntent_Apply(struct ToriRSChrome* ui, struct ToriRSChromeIntent const* intent)
{
    assert(ui);
    assert(intent);

    switch( intent->kind )
    {
    case TORIRS_CHROME_INTENT_TOGGLE:
        if( intent->widget < 0 || intent->widget >= ui->widget_count ||
            ui->widgets[intent->widget].kind == TORIRS_CHROME_W_FREE )
            return 0;
        /* A radio is chosen, never un-chosen: its group clears the rest. */
        if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_RADIO )
        {
            if( !intent->value || ui->widgets[intent->widget].checked )
                return 0;
            ToriRSChrome_RadioSelect(ui, intent->widget);
            ui->activated = intent->widget;
            ui->activated_action = 0;
            return 1;
        }
        if( ui->widgets[intent->widget].checked == (intent->value ? 1 : 0) )
            return 0;
        ToriRSChrome_SetChecked(ui, intent->widget, intent->value);
        /* A DOM checkbox is one gesture carrying its resulting state. The
         * in-canvas path both changes the value and raises the activation latch;
         * doing only the first here made semantic plugin toggles render yet
         * never reach their active plugin callback. */
        ui->activated = intent->widget;
        ui->activated_action = 0;
        return 1;

    case TORIRS_CHROME_INTENT_TEXT:
    {
        char before[TORIRS_CHROME_INPUT_MAX];
        int selected;

        if( intent->widget < 0 || intent->widget >= ui->widget_count ||
            ui->widgets[intent->widget].kind == TORIRS_CHROME_W_FREE )
            return 0;
        chrome_copy(
            before, (int)sizeof(before), ui->widgets[intent->widget].text);
        selected = ui->widgets[intent->widget].selected;
        ToriRSChrome_SetText(ui, intent->widget, intent->text);
        /* A colour field's text is a RENDERING of its value, so an edit that
         * arrives from a presentation has to be resolved into one -- and the
         * commit rewrites the field to the palette entry it landed on, which is
         * how a web executor's unquantised "#12ff34" comes back snapped to
         * something the renderer can actually produce. */
        if( intent->widget >= 0 && intent->widget < ui->widget_count &&
            ui->widgets[intent->widget].kind == TORIRS_CHROME_W_COLORPICK )
            ToriRSChrome_ColorPickCommitText(ui, intent->widget);
        return strcmp(before, ui->widgets[intent->widget].text) != 0 ||
               selected != ui->widgets[intent->widget].selected;
    }

    case TORIRS_CHROME_INTENT_PICK:
        /* A colour's "index" is its packed HSL16 -- the same field, a different
         * palette. @see TORIRS_CHROME_W_COLORPICK. */
        if( intent->widget >= 0 && intent->widget < ui->widget_count &&
            ui->widgets[intent->widget].kind == TORIRS_CHROME_W_VLIST )
        {
            if( intent->value < 0 || intent->value >= ui->widgets[intent->widget].imax )
                return 0;
            /* A cells list's PICK names its cell in `x`: 0 the row body, n
             * the n-th keycap (ToriRSChrome_VListPickedCell). Wire data: a
             * cell past the keycaps a row can hold is the body. */
            ui->widgets[intent->widget].vlist_cell =
                ui->widgets[intent->widget].iaux && intent->x > 0 && intent->x <= TORIRS_CHROME_CELL_KEYS_MAX
                    ? intent->x
                    : 0;
            ToriRSChrome_VListSetSelected(ui, intent->widget, intent->value);
            ui->activated = intent->widget;
            return 1;
        }
        if( intent->widget >= 0 && intent->widget < ui->widget_count &&
            ui->widgets[intent->widget].kind == TORIRS_CHROME_W_COLORPICK )
        {
            ToriRSChrome_ColorPickSet(ui, intent->widget, intent->value);
            ui->activated = intent->widget;
            return 1;
        }
        if( intent->widget < 0 || intent->widget >= ui->widget_count ||
            ui->widgets[intent->widget].kind != TORIRS_CHROME_W_DROPDOWN )
            return 0;
        if( ui->widgets[intent->widget].structured_options &&
            (!ToriRSChrome_DropdownOptionEnabled(
                 ui, intent->widget, intent->value) ||
             strcmp(
                 intent->text,
                 ToriRSChrome_DropdownOptionValue(
                     ui, intent->widget, intent->value)) != 0) )
            return 0;
        ToriRSChrome_DropdownSetSelected(ui, intent->widget, intent->value);
        /* Latched as activated too, exactly as choosing a row in the
         * in-canvas list does: a plugin-owned dropdown dispatches to its
         * plugin off that latch, and a pick that skipped it worked for
         * staged settings while silently dropping plugin controls. */
        ui->activated = intent->widget;
        return 1;

    case TORIRS_CHROME_INTENT_TAB:
        if( intent->panel < 0 || intent->panel >= ui->panel_count )
            return 0;
        {
            int const before = ui->panels[intent->panel].active_tab;
            ToriRSChrome_PanelSetActiveTab(ui, intent->panel, intent->value);
            return before != ui->panels[intent->panel].active_tab;
        }

    case TORIRS_CHROME_INTENT_ACTIVATE:
        /*
         * Straight into the latch the in-canvas path uses, so a host draining
         * ToriRSChrome_TakeActivated reacts to a click in either web executor
         * and an in-canvas row through one code path. That
         * shared drain is the whole point of routing intents at the model
         * rather than at the host's own handlers.
         */
        if( intent->widget >= 0 && intent->widget < ui->widget_count )
        {
            /* A text input's activation is a click on the field, and what the
             * model does with a click on a field is take the FOCUS -- the same
             * focus the in-canvas MouseDown sets -- so the host's keyboard
             * routing lands typing in it. Latching it as `activated` instead
             * would be a no-op: the staged-settings drain ignores config rows. */
            if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_TEXTINPUT ||
                ui->widgets[intent->widget].kind == TORIRS_CHROME_W_TEXTAREA )
                return ToriRSChrome_FocusWidget(
                    ui,
                    intent->widget,
                    (int)strlen(ui->widgets[intent->widget].text));
            /* A colour row has two zones and the executor says which fired by
             * WHICH INTENT it sends: ACTIVATE is the swatch, so it toggles the
             * axis popup, and ACTION is the field, so it takes the focus. The
             * alternative -- one intent plus a coordinate -- would make every
             * executor carry the row's geometry, which is precisely what the
             * seam exists to avoid. */
            if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_COLORPICK )
            {
                ToriRSChrome_ColorPickSetOpen(
                    ui, intent->widget, !ToriRSChrome_ColorPickIsOpen(ui, intent->widget));
                return 1;
            }
            if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_FREE )
                return 0;
            if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_TREE )
            {
                ToriRSChrome_TreeSelect(ui, intent->widget);
                ui->activated_expand = 0;
            }
            if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_ICONBUTTON &&
                ui->widgets[intent->widget].disabled )
                return 0;
            ui->activated = intent->widget;
            return 1;
        }
        return 0;

    case TORIRS_CHROME_INTENT_ACTION:
        /* The same latch, with the flag that says which zone fired it -- so a
         * host draining TakeActivated + ActivationWasAction reads a gear click
         * from a web executor exactly as it reads one from the canvas. */
        if( intent->widget >= 0 && intent->widget < ui->widget_count )
        {
            /* A colour row's second zone is its HEX FIELD, and what a click on
             * a field does is take the focus -- exactly as ACTIVATE on a text
             * input does, and latching it as `activated` instead would be the
             * same no-op it would be there. */
            if( ui->widgets[intent->widget].kind == TORIRS_CHROME_W_COLORPICK )
                return ToriRSChrome_FocusWidget(
                    ui,
                    intent->widget,
                    (int)strlen(ui->widgets[intent->widget].text));
            ui->activated = intent->widget;
            ui->activated_action = 1;
            return 1;
        }
        return 0;

    case TORIRS_CHROME_INTENT_CLOSE:
        /*
         * A panel this model does not have is a message from a presentation
         * that has drifted -- a page holding a handle from before a rebuild,
         * or one that never learned which panel its window was showing. It is
         * dropped rather than asserted on, exactly as a widget intent naming
         * an unknown handle is: the far side is versioned separately and a
         * stale tab must not be able to abort the client.
         *
         * But it is answered with 0, not the 1 this used to give unasked.
         * `Pump` returns how many intents CHANGED something, and a close that
         * hid nothing while reporting success is precisely how the web
         * window's close mark stayed dead: every layer said it had worked.
         */
        if( intent->panel < 0 || intent->panel >= ui->panel_count ||
            !ui->panels[intent->panel].visible )
            return 0;
        ToriRSChrome_PanelSetVisible(ui, intent->panel, 0);
        return 1;

    case TORIRS_CHROME_INTENT_CUSTOM_ACTIVATE:
        if( !ToriRSChrome_CustomActivate(
                ui, intent->widget, intent->x, intent->y) )
        {
            if( ToriTelemetry_DebugEnv("TORIRS_CHROME_DEBUG") )
                fprintf(
                    stderr, "chrome: well click on widget %d at %d,%d is outside its model box\n",
                    intent->widget, intent->x, intent->y);
            return 0;
        }
        ui->activated_selection_generation = intent->selection_generation;
        ui->activated_widget_serial = intent->widget_serial;
        return 1;

    case TORIRS_CHROME_INTENT_CUSTOM_MENU:
        /* The same fences as above, and deliberately the same order: the
         * generation and serial are stamped AFTER the latch, because the latch
         * zeroes them and a presentation's own identity must outrank the
         * library's default of "this frame". */
        if( !ToriRSChrome_CustomMenu(
                ui, intent->widget, intent->x, intent->y) )
            return 0;
        ui->activated_selection_generation = intent->selection_generation;
        ui->activated_widget_serial = intent->widget_serial;
        return 1;

    case TORIRS_CHROME_INTENT_EXPAND:
        if( !intent_widget_is(ui, intent, TORIRS_CHROME_W_TREE) )
            return 0;
        ToriRSChrome_TreeSetExpander(ui, intent->widget, intent->value);
        ui->activated = intent->widget;
        ui->activated_expand = 1;
        return 1;

    case TORIRS_CHROME_INTENT_SCROLL:
        if( !intent_widget_is(ui, intent, TORIRS_CHROME_W_VLIST) &&
            !intent_widget_is(ui, intent, TORIRS_CHROME_W_CODE) )
            return 0;
        {
            int const before = ui->widgets[intent->widget].imin;
            ToriRSChrome_VListSetScroll(ui, intent->widget, intent->value);
            return before != ui->widgets[intent->widget].imin;
        }

    case TORIRS_CHROME_INTENT_VALUE:
        if( !intent_widget_is(ui, intent, TORIRS_CHROME_W_SLIDER) ||
            ui->widgets[intent->widget].disabled )
            return 0;
        ToriRSChrome_SliderSet(ui, intent->widget, intent->value);
        ui->activated = intent->widget;
        return 1;

    case TORIRS_CHROME_INTENT_SPLIT:
        if( intent->panel < 0 || intent->panel >= ui->panel_count ||
            ui->panels[intent->panel].dock == TORIRS_CHROME_DOCK_NONE )
            return 0;
        ToriRSChrome_PanelSetDockSize(ui, intent->panel, intent->value);
        return 1;

    case TORIRS_CHROME_INTENT_CODE_EDIT:
    {
        struct ToriRSChromeEvent ev;
        if( !intent_widget_is(ui, intent, TORIRS_CHROME_W_CODE) ||
            (intent->x != TORIRS_CHROME_EVENT_CODE_REPLACE &&
             intent->x != TORIRS_CHROME_EVENT_CODE_SPLIT &&
             intent->x != TORIRS_CHROME_EVENT_CODE_JOIN) )
            return 0;
        memset(&ev, 0, sizeof(ev));
        ev.kind = intent->x;
        ev.widget = intent->widget;
        ev.serial = ui->widgets[intent->widget].serial;
        ev.line = intent->value;
        ev.col = intent->y;
        chrome_copy(ev.text, TORIRS_CHROME_INPUT_MAX, intent->text);
        if( !ToriRSChrome_PushEvent(ui, &ev) )
            return 0;
        /* The presentation already shows the edit; the model's visible line
         * follows it so a later restatement compares against what is shown. */
        if( ev.kind == TORIRS_CHROME_EVENT_CODE_REPLACE )
            ToriRSChrome_CodeSetLine(ui, intent->widget, ev.line, ev.text);
        return 1;
    }

    case TORIRS_CHROME_INTENT_GRAPH:
    case TORIRS_CHROME_INTENT_GRAPH_WHEEL:
    {
        struct ToriRSChromeEvent ev;
        if( !intent_widget_is(ui, intent, TORIRS_CHROME_W_GRAPH) )
            return 0;
        memset(&ev, 0, sizeof(ev));
        if( intent->kind == TORIRS_CHROME_INTENT_GRAPH_WHEEL )
        {
            ev.kind = TORIRS_CHROME_EVENT_GRAPH_WHEEL;
            ev.value = intent->value;
        }
        else if( intent->value == TORIRS_CHROME_EVENT_GRAPH_KEY )
        {
            /* A key on the focused well (the DOM's keydown): `x` the key as
             * the event's value says it, `y` the modifier bits. No point. */
            ev.kind = TORIRS_CHROME_EVENT_GRAPH_KEY;
            ev.widget = intent->widget;
            ev.serial = ui->widgets[intent->widget].serial;
            ev.value = intent->x;
            ev.col = intent->y;
            return ToriRSChrome_PushEvent(ui, &ev);
        }
        else
        {
            if( intent->value < TORIRS_CHROME_EVENT_GRAPH_PRESS ||
                intent->value > TORIRS_CHROME_EVENT_GRAPH_HOVER )
                return 0;
            ev.kind = intent->value;
        }
        ev.widget = intent->widget;
        ev.serial = ui->widgets[intent->widget].serial;
        ev.x = intent->x;
        ev.y = intent->y;
        ev.key = ToriRSChrome_GraphKeyAt(ui, intent->widget, intent->x, intent->y);
        return ToriRSChrome_PushEvent(ui, &ev);
    }

    case TORIRS_CHROME_INTENT_GESTURE:
    {
        struct ToriRSChromeGesture gesture;
        int kind;
        if( intent->widget < 0 || intent->widget >= ui->widget_count ||
            ui->widgets[intent->widget].kind == TORIRS_CHROME_W_FREE ||
            intent->value < TORIRS_CHROME_GESTURE_PAN || intent->value > TORIRS_CHROME_GESTURE_TWIST )
            return 0;
        kind = ui->widgets[intent->widget].kind;
        if( kind != TORIRS_CHROME_W_GRAPH && kind != TORIRS_CHROME_W_MODELVIEW &&
            kind != TORIRS_CHROME_W_VLIST && kind != TORIRS_CHROME_W_CODE )
            return 0;
        if( !intent_gesture_numbers(intent->text, &gesture) )
            return 0;
        gesture.kind = intent->value;
        gesture.x = intent->x;
        gesture.y = intent->y;
        return ToriRSChrome_GestureWidget(ui, intent->widget, &gesture);
    }

    default:
        return 0;
    }
}

int
ToriRSChromeSync_Pump(struct ToriRSChromeSync* sync, struct ToriRSChrome* ui)
{
    struct ToriRSChromeIntent batch[16];
    int applied = 0;
    int got;

    assert(sync);
    assert(ui);
    if( !sync->live || !sync->exec.poll )
        return 0;

    /* Drained in batches until the executor runs dry, so a burst of clicks
     * arriving in one frame is not spread over the next sixteen. */
    do
    {
        got = sync->exec.poll(sync->exec.user, batch, (int)(sizeof(batch) / sizeof(batch[0])));
        for( int i = 0; i < got; i++ )
            applied += ToriRSChromeIntent_Apply(ui, &batch[i]);
    } while( got == (int)(sizeof(batch) / sizeof(batch[0])) );

    return applied;
}

/* ---- the internal buffer fallback --------------------------------------- */

struct ToriRSChromeExec
ToriRSChromeExec_Buffer(void)
{
    struct ToriRSChromeExec exec;
    memset(&exec, 0, sizeof(exec));
    return exec;
}

/* ---- choosing one -------------------------------------------------------- */

struct ToriRSChromeExec
ToriRSChromeExec_ForKind(
    int kind, void* platform, int* out_kind)
{
    switch( kind )
    {
#if defined(TORIRS_CHROME_EXEC_WEB_AVAILABLE)
    case TORIRS_CHROME_EXEC_WEB:
        if( out_kind )
            *out_kind = TORIRS_CHROME_EXEC_WEB;
        return ToriRSChromeExec_Web();
#endif
#if defined(TORIRS_CHROME_EXEC_BROWSER_AVAILABLE)
    case TORIRS_CHROME_EXEC_BROWSER:
        if( out_kind )
            *out_kind = TORIRS_CHROME_EXEC_BROWSER;
        return ToriRSChromeExec_Browser(platform);
#endif
    /* A negative kind means "the supported web executor in this build". It
     * is intentionally not exposed as a parseable PLATFORM pseudo-executor. */
    case -1:
#if defined(TORIRS_CHROME_EXEC_WEB_AVAILABLE)
        if( out_kind )
            *out_kind = TORIRS_CHROME_EXEC_WEB;
        return ToriRSChromeExec_Web();
#elif defined(TORIRS_CHROME_EXEC_BROWSER_AVAILABLE)
        if( out_kind )
            *out_kind = TORIRS_CHROME_EXEC_BROWSER;
        return ToriRSChromeExec_Browser(platform);
#else
        break;
#endif
    default:
        break;
    }
    (void)platform;
    /* Everything else -- not compiled in, not implemented on this platform, or
     * simply not asked for -- lands on the one every build has. */
    if( out_kind )
        *out_kind = TORIRS_CHROME_EXEC_BUFFER;
    return ToriRSChromeExec_Buffer();
}

/* ---- the recorder -------------------------------------------------------- */

static int
recorder_begin(void* user)
{
    struct ToriRSChromeRecorder* rec = user;
    assert(rec);
    if( rec->refuse )
        return 0;
    rec->begun = 1;
    return 1;
}

static void
recorder_apply(void* user, struct ToriRSChromeCmd const* cmd)
{
    struct ToriRSChromeRecorder* rec = user;
    assert(rec);
    assert(cmd);
    if( rec->count >= TORIRS_CHROME_RECORD_MAX )
    {
        rec->overflow = 1;
        return;
    }
    rec->cmds[rec->count++] = *cmd;
}

static void
recorder_end(void* user)
{
    struct ToriRSChromeRecorder* rec = user;
    assert(rec);
    rec->begun = 0;
}

static int
recorder_poll(void* user, struct ToriRSChromeIntent* out, int max)
{
    struct ToriRSChromeRecorder* rec = user;
    int n;

    assert(rec);
    assert(out);
    n = rec->pending_count < max ? rec->pending_count : max;
    for( int i = 0; i < n; i++ )
        out[i] = rec->pending[i];
    for( int i = n; i < rec->pending_count; i++ )
        rec->pending[i - n] = rec->pending[i];
    rec->pending_count -= n;
    return n;
}

void
ToriRSChromeRecorder_Init(struct ToriRSChromeRecorder* rec)
{
    assert(rec);
    memset(rec, 0, sizeof(*rec));
}

struct ToriRSChromeExec
ToriRSChromeExec_Recorder(struct ToriRSChromeRecorder* rec)
{
    struct ToriRSChromeExec exec;
    assert(rec);
    memset(&exec, 0, sizeof(exec));
    exec.user = rec;
    exec.begin = recorder_begin;
    exec.apply = recorder_apply;
    exec.end = recorder_end;
    exec.poll = recorder_poll;
    return exec;
}

void
ToriRSChromeRecorder_PushIntent(
    struct ToriRSChromeRecorder* rec, struct ToriRSChromeIntent const* intent)
{
    assert(rec);
    assert(intent);
    if( rec->pending_count >= (int)(sizeof(rec->pending) / sizeof(rec->pending[0])) )
        return;
    rec->pending[rec->pending_count++] = *intent;
}

int
ToriRSChromeRecorder_CountKind(struct ToriRSChromeRecorder const* rec, int kind)
{
    int n = 0;
    assert(rec);
    for( int i = 0; i < rec->count; i++ )
        if( rec->cmds[i].kind == kind )
            n++;
    return n;
}

struct ToriRSChromeCmd const*
ToriRSChromeRecorder_Find(struct ToriRSChromeRecorder const* rec, int kind, int widget)
{
    assert(rec);
    for( int i = 0; i < rec->count; i++ )
        if( rec->cmds[i].kind == kind && rec->cmds[i].widget == widget )
            return &rec->cmds[i];
    return NULL;
}
