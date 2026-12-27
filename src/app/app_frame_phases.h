#ifndef SRC_APP_APP_FRAME_PHASES_H
#define SRC_APP_APP_FRAME_PHASES_H

/*
 * The phases of one App_RunOnce (app_run_once_body, app/app_frame.c).
 *
 * The body is the frame's table of contents: it calls these in order, and
 * the order is the contract -- each call site says what has to have run
 * before it. A phase that can end the frame returns 0 and leaves App_RunOnce's
 * return value in f->result (app_frame_withheld names the reason); the rest
 * return nothing.
 *
 * Private to the frame's translation units: app_frame.c, app_turn.c,
 * app_frame_click.c, app_frame_intents.c, app_frame_keys.c and
 * app_frame_publish.c.
 */

#include "app/app_internal.h"

#include <stdint.h>

/* What one frame's phases hand each other. Lives on app_run_once_body's
 * stack; nothing keeps a pointer to it past the frame. */
struct AppFrame
{
    /* The frame's game time (GameClock's game_ms), set by app_frame_begin. */
    uint64_t now_ms;
    struct LibToriRS_Input* input;
    /* The interact walk's answer (app_frame_interact). The click and intent
     * phases filter its intents in place as other owners take them. */
    struct UIInteractOut out;
    /* A hook or default row was dispatched: the scripts are settled before
     * the frame is published (app_frame_settle_after_input). */
    int ran_cs2;
    /* A left press over a filled inventory slot: the slot machine owns it,
     * and the generic click paths and click intents stand aside. */
    int pressed_filled_obj;
    /* The login form took this frame's keys; the in-game key passes must not
     * act on them too. */
    int title_captures_keys;
    /* The dat1 chat line was sent this frame: its focus goes with it. */
    int chat_submit_pending;
    /* App_RunOnce's return value when a phase ends the frame. */
    int result;
};

/* app_frame.c */
int
app_frame_withheld(
    struct App* app,
    enum SettleGateWithhold why);
enum TaskRunnerStat
app_pump_parallel(
    struct App* app,
    int booting,
    int* steps_out,
    int* progressed);
enum TaskRunnerStat
app_frame_settle_and_layout(
    struct App* app,
    char const* mark);
void
app_frame_reconcile(
    struct App* app,
    struct App_WorldView* other,
    struct App_WorldView* back);

/* Say, under TORIRS_FRAME_LATCH=1, what is holding the frame; NULL: nothing. */
void
app_frame_latch_note(
    struct App* app,
    char const* reason);
/* End the frame here: sets f->result and returns 0. */
int
app_frame_stop(
    struct App* app,
    struct AppFrame* f,
    enum SettleGateWithhold why);

/* app_turn.c */
int
app_frame_turn(
    struct App* app,
    struct AppFrame* f);

/* app_frame_click.c */
void
app_frame_interact(
    struct App* app,
    struct AppFrame* f);
void
app_frame_route_clicks(
    struct App* app,
    struct AppFrame* f);

/* app_frame_intents.c */
void
app_frame_dispatch_intents(
    struct App* app,
    struct AppFrame* f);
void
app_frame_drag_pickup(
    struct App* app,
    struct LibToriRS_Input* input);
typedef int (*AppIntentKeep)(
    struct App* app,
    struct UIInteractOut const* out,
    struct UIIntent const* intent);
void
app_frame_intents_keep(
    struct App* app,
    struct UIInteractOut* out,
    AppIntentKeep keep);

/* app_frame_keys.c */
void
app_frame_route_keys(
    struct App* app,
    struct AppFrame* f);

/* app_frame_publish.c */
int
app_frame_publish(struct App* app);

#endif
