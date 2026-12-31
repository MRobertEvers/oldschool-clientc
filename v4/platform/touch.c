#include "platform/touch.h"

#include "cmd/cmdbus.h"
#include "input/torirs_input.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/platform_window.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct ScriptedTouch
{
    uint64_t at_ms;
    enum ToriRS_TouchPhase phase;
    int finger;
    int x;
    int y;
};

struct Touch
{
    struct PlatformWindow* window;
    bool mouse_is_finger;
    FILE* script_file;
    /* Of these two only: the window's own fingers are in the window. */
    struct ToriRS_Touch touch_state;
    struct ToriRS_CmdBus* raw_input; /* 128 KB. NULL: no mouse is a finger, and no file plays */
    bool button_is_down;             /* the mouse's button */
    bool has_next;
    struct ScriptedTouch next;
    uint64_t began_ms;
};

static void
read_next_touch(struct Touch* t)
{
    static char const* const phases[] = { "down", "move", "up", "cancel" };
    char phase[8];
    unsigned long long at;
    int i = 0;

    t->has_next = fscanf(
                      t->script_file,
                      "%llu %d %7s %d %d",
                      &at,
                      &t->next.finger,
                      phase,
                      &t->next.x,
                      &t->next.y) == 5;
    if( !t->has_next )
        return;
    while( i < 4 && strcmp(phase, phases[i]) != 0 )
        i++;
    assert(i < 4);
    t->next.phase = (enum ToriRS_TouchPhase)i;
    t->next.at_ms = at;
}

struct Touch*
Touch_New(
    struct PlatformWindow* window,
    bool mouse_is_finger,
    char const* path)
{
    struct Touch* const t = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*t));

    assert(t);
    assert(window);
    t->window = window;
    t->mouse_is_finger = mouse_is_finger;
    ToriRS_TouchReset(&t->touch_state);
    if( mouse_is_finger || path )
    {
        t->raw_input = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*t->raw_input));
        assert(t->raw_input);
        CmdBus_Init(t->raw_input);
    }
    if( !path )
        return t;
    t->script_file = fopen(path, "r");
    if( t->script_file )
    {
        read_next_touch(t);
        return t;
    }
    TORIRS_ERR("torirs4: --fingers: %s does not open\n", path);
    Touch_Free(t);
    return NULL;
}

void
Touch_Free(struct Touch* t)
{
    if( !t )
        return;
    if( t->script_file )
        fclose(t->script_file);
    ToriMem_Free(ToriMem_Process(), t->raw_input);
    ToriMem_Free(ToriMem_Process(), t);
}

void
Touch_SetHitTest(
    struct Touch* t,
    ToriRS_TouchOverlayFn is_on_interface,
    void* user)
{
    assert(t);
    PlatformWindow_SetTouchOverlayTest(t->window, is_on_interface, user);
    ToriRS_TouchSetOverlayTest(&t->touch_state, is_on_interface, user);
}

void
Touch_SetWorldView(
    struct Touch* t,
    int x,
    int y,
    int w,
    int h)
{
    assert(t);
    PlatformWindow_SetTouchViewport(t->window, x, y, w, h);
    ToriRS_TouchSetViewport(&t->touch_state, x, y, w, h);
}

struct ToriRS_CmdBus*
Touch_GetInputBus(
    struct Touch* t,
    struct ToriRS_CmdBus* bus)
{
    assert(t);
    return t->mouse_is_finger || t->script_file ? t->raw_input : bus;
}

static bool
is_pointer_or_key(uint32_t type)
{
    return type == TORIRS_CMD_INPUT_MOUSE_MOVE || type == TORIRS_CMD_INPUT_MOUSE_DOWN ||
           type == TORIRS_CMD_INPUT_MOUSE_UP || type == TORIRS_CMD_INPUT_MOUSE_WHEEL ||
           type == TORIRS_CMD_INPUT_MOUSE_LEAVE || type == TORIRS_CMD_INPUT_TOUCH_BEGAN ||
           type == TORIRS_CMD_INPUT_KEY_DOWN || type == TORIRS_CMD_INPUT_KEY_UP;
}

/* False: it is no finger's. */
static bool
convert_mouse_to_touch(
    struct Touch* t,
    struct ToriRS_CmdBus* bus,
    uint32_t type,
    void const* payload,
    uint64_t now_ms)
{
    struct ToriRS_CmdMouseMove move;
    struct ToriRS_CmdMouseButton button;

    if( type == TORIRS_CMD_INPUT_MOUSE_MOVE )
    {
        memcpy(&move, payload, sizeof(move));
        if( t->button_is_down )
            ToriRS_TouchEvent(&t->touch_state, bus, TORIRS_TOUCH_MOVED, 0, move.x, move.y, now_ms);
        return true; /* a finger over the glass is not felt */
    }
    if( type != TORIRS_CMD_INPUT_MOUSE_DOWN && type != TORIRS_CMD_INPUT_MOUSE_UP )
        return false;
    memcpy(&button, payload, sizeof(button));
    if( button.button != TORIRSM_LEFT )
        return true;
    t->button_is_down = type == TORIRS_CMD_INPUT_MOUSE_DOWN;
    ToriRS_TouchEvent(
        &t->touch_state,
        bus,
        t->button_is_down ? TORIRS_TOUCH_BEGAN : TORIRS_TOUCH_ENDED,
        0,
        button.x,
        button.y,
        now_ms);
    return true;
}

void
Touch_PushInput(
    struct Touch* t,
    struct ToriRS_CmdBus* bus,
    uint64_t now_ms,
    bool loading)
{
    struct ToriRS_CmdHeader header;
    _Alignas(8) uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    assert(t);
    if( Touch_GetInputBus(t, bus) == bus )
        return;
    if( t->began_ms == 0 && !loading )
        t->began_ms = now_ms;
    while( t->raw_input && CmdBus_Pop(t->raw_input, &header, payload) )
        if( t->script_file ? !is_pointer_or_key(header.type)
                           : !convert_mouse_to_touch(t, bus, header.type, payload, now_ms) )
            (void)CmdBus_Push(bus, header.type, payload, header.length);
    while( t->has_next && t->began_ms > 0 && t->next.at_ms <= now_ms - t->began_ms )
    {
        int x;
        int y;

        PlatformWindow_MapMouse(t->window, t->next.x, t->next.y, &x, &y);
        ToriRS_TouchEvent(&t->touch_state, bus, t->next.phase, t->next.finger, x, y, now_ms);
        read_next_touch(t);
    }
    ToriRS_TouchTick(&t->touch_state, bus, now_ms);
}
