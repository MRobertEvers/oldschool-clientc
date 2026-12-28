#include "mem/torirs_mem.h"
#include "main/main_internal.h"

/*
 * TORIRS_SIM_HOTKEY: one press of a chord at a main-loop frame.
 *
 *   TORIRS_SIM_HOTKEY="<frame>,<chord>[,hold=<frames>][;<frame>,<chord>...]"
 *   chord = [ctrl+][shift+][alt+]<name>
 *
 * <name> is LibToriRS_KeyCodeName's spelling ("z", "f1", "lbracket",
 * "pageup", "escape" ...; "enter", "page_up", "page_down" too), any case; the
 * modifiers may come in any order. The key goes down at <frame> and up
 * <hold> frames later (default 2): IsKeyDown sees the press on its frame
 * only, IsKeyHeld from that frame until the release. The chord's modifiers are
 * held over the same span. Each entry is independent, so presses may overlap
 * (a modifier two entries hold stays down until the last lets go) and need
 * not be in frame order.
 *
 * Both key spaces are written, as a real press writes them: the
 * platform-neutral arrays (enum LibToriRS_KeyCode, which the editor's hotkeys,
 * the manifest's [debug:hotkeys] and the camera read) and, for every key the
 * cache's keymap maps, the OSRS arrays (revconfig hotkeys, CS2 KEYPRESSED).
 *
 * A malformed entry stops the run: a typo that pressed nothing would make a
 * photograph prove the wrong thing.
 */
enum
{
    SIM_HOTKEY_MOD_CTRL = 1u << 0,
    SIM_HOTKEY_MOD_SHIFT = 1u << 1,
    SIM_HOTKEY_MOD_ALT = 1u << 2,
};

struct SimHotkey
{
    long frame;
    long hold;
    enum LibToriRS_KeyCode key;
    /** OSRS code for key, or -1 when the cache's keymap has none. */
    int osrs;
    unsigned mods;
    /** 0 waiting, 1 down, 2 released. */
    int state;
    long pressed_at;
    char chord[48];
};

static struct
{
    unsigned bit;
    enum LibToriRS_KeyCode key;
    int vk;
} const sim_hotkey_mods[] = {
    { SIM_HOTKEY_MOD_CTRL, TORIRSK_CTRL, TORIRS_VK_CTRL },
    { SIM_HOTKEY_MOD_SHIFT, TORIRSK_SHIFT, TORIRS_VK_SHIFT },
    { SIM_HOTKEY_MOD_ALT, TORIRSK_ALT, TORIRS_VK_ALT },
};

static void
sim_hotkey_die(
    char const* entry,
    char const* why)
{
    TORIRS_ERR("sim_hotkey: bad entry '%s': %s\n", entry, why);
    TORIRS_ERR(
        "sim_hotkey: grammar is <frame>,[ctrl+][shift+][alt+]<key>[,hold=<frames>][;...]\n");
    exit(2);
}

/* One "<frame>,<chord>[,hold=<n>]" entry (no ';'), into *out. */
static void
sim_hotkey_parse_entry(
    char const* entry,
    struct SimHotkey* out)
{
    char* end = NULL;
    char const* chord;
    size_t chord_len = 0;
    char token[32];

    assert(entry);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->hold = 2;
    out->osrs = -1;

    out->frame = strtol(entry, &end, 0);
    if( end == entry || *end != ',' || out->frame < 0 )
        sim_hotkey_die(entry, "expected a frame number and a comma");
    chord = end + 1;
    while( chord[chord_len] && chord[chord_len] != ',' )
        chord_len++;
    if( chord_len == 0 || chord_len >= sizeof(out->chord) )
        sim_hotkey_die(entry, "missing or overlong chord");
    memcpy(out->chord, chord, chord_len);
    out->chord[chord_len] = '\0';

    if( chord[chord_len] == ',' )
    {
        char const* opt = chord + chord_len + 1;
        if( strncmp(opt, "hold=", 5) != 0 )
            sim_hotkey_die(entry, "the only option is hold=<frames>");
        out->hold = strtol(opt + 5, &end, 0);
        if( end == opt + 5 || *end != '\0' || out->hold < 1 )
            sim_hotkey_die(entry, "hold must be a whole number of frames, at least 1");
    }

    /* Split the chord on '+': every token but the last is a modifier. */
    for( char const* t = out->chord;; )
    {
        char const* plus = strchr(t, '+');
        size_t len = plus ? (size_t)(plus - t) : strlen(t);
        enum LibToriRS_KeyCode code;
        if( len == 0 || len >= sizeof(token) )
            sim_hotkey_die(entry, "empty or overlong key name in the chord");
        memcpy(token, t, len);
        token[len] = '\0';
        code = LibToriRS_KeyCodeFromName(token);
        if( code == TORIRSK_UNKNOWN )
            sim_hotkey_die(entry, "unknown key name (see LibToriRS_KeyCodeName)");
        if( !plus )
        {
            out->key = code;
            break;
        }
        {
            unsigned bit = 0;
            for( size_t m = 0; m < sizeof(sim_hotkey_mods) / sizeof(sim_hotkey_mods[0]); m++ )
                if( sim_hotkey_mods[m].key == code )
                    bit = sim_hotkey_mods[m].bit;
            if( !bit )
                sim_hotkey_die(entry, "only ctrl, shift and alt may precede '+'");
            out->mods |= bit;
        }
        t = plus + 1;
    }

    /* The OSRS side through the cache keymap's own name lookup; -1 for the
     * keys it leaves unmapped (brackets, slash, grave, insert ...). */
    out->osrs = LibToriRS_OsrsKeyFromName(LibToriRS_KeyCodeName(out->key));
}

/* TORIRS_SIM_HOTKEY's and TORIRS_SIM_GESTURE's entries, read once and kept to
 * the exit (MainSim_InputFree). NULL: the variable is not set. */
static struct SimHotkey* hk_entries;
static struct ToriRS_SimGesture* sg_entries;

void
MainSim_InputFree(void)
{
    ToriMem_Free(ToriMem_Process(), hk_entries);
    ToriMem_Free(ToriMem_Process(), sg_entries);
    hk_entries = NULL;
    sg_entries = NULL;
}

/* The whole variable, into an array of PROCESS's. */
static struct SimHotkey*
MainSim_HotkeyParse(
    char const* text,
    int* out_count)
{
    int capacity = 1;
    int count = 0;
    struct SimHotkey* entries;
    char entry[128];

    assert(text);
    assert(out_count);
    for( char const* c = text; *c; c++ )
        if( *c == ';' )
            capacity++;
    entries = ToriMem_Calloc(ToriMem_Process(), (size_t)capacity, sizeof(*entries));
    assert(entries);

    for( char const* t = text; *t; )
    {
        char const* semi = strchr(t, ';');
        size_t len = semi ? (size_t)(semi - t) : strlen(t);
        if( len >= sizeof(entry) )
            sim_hotkey_die(t, "entry too long");
        memcpy(entry, t, len);
        entry[len] = '\0';
        if( len > 0 )
            sim_hotkey_parse_entry(entry, &entries[count++]);
        if( !semi )
            break;
        t = semi + 1;
    }
    *out_count = count;
    return entries;
}

/* The modifier names of a mask, "ctrl+shift" style, for the log line. */
static void
sim_hotkey_mods_text(
    unsigned mods,
    char* out,
    size_t out_size)
{
    size_t used = 0;
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    for( size_t m = 0; m < sizeof(sim_hotkey_mods) / sizeof(sim_hotkey_mods[0]); m++ )
        if( mods & sim_hotkey_mods[m].bit )
            used += (size_t)snprintf(
                out + used,
                used < out_size ? out_size - used : 0,
                "%s%s",
                used ? "+" : "",
                LibToriRS_KeyCodeName(sim_hotkey_mods[m].key));
    if( used >= out_size )
        out[out_size - 1] = '\0';
    if( used == 0 )
        snprintf(out, out_size, "none");
}

/* One frame of TORIRS_SIM_HOTKEY: releases due, then the modifier set the
 * live presses want, then the presses due. */
static void
MainSim_HotkeyStep(
    struct ToriRS_CmdBus* bus,
    struct SimHotkey* entries,
    int count,
    unsigned* mods_held,
    long frame)
{
    unsigned want = 0;

    assert(bus);
    assert(mods_held);
    if( count == 0 )
        return;
    assert(entries);

    for( int i = 0; i < count; i++ )
    {
        struct SimHotkey* e = &entries[i];
        if( e->state == 1 && frame >= e->pressed_at + e->hold )
        {
            CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, (uint8_t)e->key);
            if( e->osrs >= 0 )
                CmdBus_PushOsrsKey(bus, (int16_t)e->osrs, 0, 0);
            e->state = 2;
        }
    }

    for( int i = 0; i < count; i++ )
    {
        struct SimHotkey const* e = &entries[i];
        if( e->state == 1 || (e->state == 0 && frame >= e->frame) )
            want |= e->mods;
    }
    for( size_t m = 0; m < sizeof(sim_hotkey_mods) / sizeof(sim_hotkey_mods[0]); m++ )
    {
        unsigned bit = sim_hotkey_mods[m].bit;
        int osrs = LibToriRS_OsrsKeyFromVk(sim_hotkey_mods[m].vk);
        if( (want & bit) && !(*mods_held & bit) )
        {
            CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)sim_hotkey_mods[m].key);
            if( osrs >= 0 )
                CmdBus_PushOsrsKey(bus, (int16_t)osrs, 1, 1);
        }
        else if( !(want & bit) && (*mods_held & bit) )
        {
            CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, (uint8_t)sim_hotkey_mods[m].key);
            if( osrs >= 0 )
                CmdBus_PushOsrsKey(bus, (int16_t)osrs, 0, 0);
        }
    }
    *mods_held = want;

    for( int i = 0; i < count; i++ )
    {
        struct SimHotkey* e = &entries[i];
        char mods_text[32];
        if( e->state != 0 || frame < e->frame )
            continue;
        CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)e->key);
        if( e->osrs >= 0 )
            CmdBus_PushOsrsKey(bus, (int16_t)e->osrs, 1, 1);
        e->state = 1;
        e->pressed_at = frame;
        sim_hotkey_mods_text(e->mods, mods_text, sizeof(mods_text));
        /* TORIRS_REPORT, not TORIRS_LOG: the receipt for a lever someone set,
         * and OPT builds (every photograph) compile TORIRS_LOG away. */
        TORIRS_REPORT(
            "sim_hotkey: '%s' -> key=%s mods=%s osrs_key=%d at frame %ld, release at %ld\n",
            e->chord,
            LibToriRS_KeyCodeName(e->key),
            mods_text,
            e->osrs,
            frame,
            frame + e->hold);
    }
}

/* TORIRS_SIM_DRAG="frame,x0,y0,x1,y1[,repeats[,button[,steps]]]":
 * press at (x0,y0), move to (x1,y1) over `steps` frames (default
 * 20), release, and repeat
 * `repeats` times (default 1). The only way to exercise a drag
 * headlessly — SIM_CLICK_AT presses and releases in the same
 * place, which no drag handler reacts to — and the repeat is
 * what keeps a pan going long enough to show what a client does
 * when the view never settles. `button` is the LibToriRS_MouseButton
 * code (1 left, 2 middle, 3 right) and defaults to left; middle is
 * what drives the viewport's camera rotate. A small `steps` is a
 * click whose hand is already moving on when the button comes up
 * -- inside an inventory cell's dead time, so a click, not a drag. */
void
MainSim_Drag(struct MainHost* host)
{
    assert(host);
    {
        static long drag_frame = -2;
        static long drag_x0, drag_y0, drag_x1, drag_y1;
        static long drag_repeats = 1;
        static long drag_button = 1;
        static long drag_steps = 20;
        if( drag_frame == -2 )
        {
            char const* spec = getenv("TORIRS_SIM_DRAG");
            drag_frame = -1;
            if( spec && *spec )
            {
                char* end = NULL;
                long values[8];
                int count = 0;
                values[count++] = strtol(spec, &end, 0);
                while( count < 8 && end && *end == ',' )
                    values[count++] = strtol(end + 1, &end, 0);
                if( count >= 5 )
                {
                    drag_frame = values[0];
                    drag_x0 = values[1];
                    drag_y0 = values[2];
                    drag_x1 = values[3];
                    drag_y1 = values[4];
                    drag_repeats = count > 5 && values[5] > 0 ? values[5] : 1;
                    drag_button = count > 6 && values[6] > 0 ? values[6] : 1;
                    drag_steps = count > 7 && values[7] > 0 ? values[7] : 20;
                }
            }
        }
        if( drag_frame >= 0 && host->harness.frame_count >= drag_frame )
        {
            long step = host->harness.frame_count - drag_frame;
            long const steps = drag_steps;
            if( step == 0 )
                CmdBus_PushMouseMove(&host->bus, (int)drag_x0, (int)drag_y0);
            else if( step == 2 )
                CmdBus_PushMouseButton(
                    &host->bus,
                    TORIRS_CMD_INPUT_MOUSE_DOWN,
                    (uint8_t)drag_button,
                    (int)drag_x0,
                    (int)drag_y0);
            else if( step > 2 && step <= 2 + steps )
            {
                long i = step - 2;
                int x = (int)(drag_x0 + (drag_x1 - drag_x0) * i / steps);
                int y = (int)(drag_y0 + (drag_y1 - drag_y0) * i / steps);
                CmdBus_PushMouseMove(&host->bus, x, y);
            }
            else if( step == 3 + steps )
            {
                CmdBus_PushMouseButton(
                    &host->bus,
                    TORIRS_CMD_INPUT_MOUSE_UP,
                    (uint8_t)drag_button,
                    (int)drag_x1,
                    (int)drag_y1);
                TORIRS_LOG(
                    "sim_drag: %ld,%ld -> %ld,%ld button=%ld (%ld left)\n",
                    drag_x0,
                    drag_y0,
                    drag_x1,
                    drag_y1,
                    drag_button,
                    drag_repeats - 1);
                if( --drag_repeats > 0 )
                {
                    /* Alternate direction each repeat: panning one
                     * way clamps at the area edge after a couple of
                     * drags and the view stops moving, which is not
                     * the "never settles" case worth testing. */
                    long swap_x = drag_x0;
                    long swap_y = drag_y0;
                    drag_x0 = drag_x1;
                    drag_y0 = drag_y1;
                    drag_x1 = swap_x;
                    drag_y1 = swap_y;
                    drag_frame = host->harness.frame_count + 2;
                }
                else
                    drag_frame = -1;
            }
        }
    }
}

/* TORIRS_SIM_WHEEL="frame,x,y,notches[,repeats]": park the pointer
 * at (x,y) and turn the wheel `notches` (positive = up / toward the
 * screen, which zooms the viewport in) once per frame for `repeats`
 * frames. Wheel events carry no position of their own, so the move
 * has to land first — same reason SIM_CLICK_AT moves ahead of its
 * press. */
void
MainSim_Wheel(struct MainHost* host)
{
    assert(host);
    {
        static long wheel_frame = -2;
        static long wheel_x, wheel_y, wheel_notches;
        static long wheel_repeats = 1;
        if( wheel_frame == -2 )
        {
            char const* spec = getenv("TORIRS_SIM_WHEEL");
            wheel_frame = -1;
            if( spec && *spec )
            {
                char* end = NULL;
                long values[5];
                int count = 0;
                values[count++] = strtol(spec, &end, 0);
                while( count < 5 && end && *end == ',' )
                    values[count++] = strtol(end + 1, &end, 0);
                if( count >= 4 )
                {
                    wheel_frame = values[0];
                    wheel_x = values[1];
                    wheel_y = values[2];
                    wheel_notches = values[3];
                    wheel_repeats = count > 4 && values[4] > 0 ? values[4] : 1;
                }
            }
        }
        if( wheel_frame >= 0 && host->harness.frame_count >= wheel_frame )
        {
            long step = host->harness.frame_count - wheel_frame;
            if( step == 0 )
                CmdBus_PushMouseMove(&host->bus, (int)wheel_x, (int)wheel_y);
            else if( step <= 2 + wheel_repeats && step > 2 )
            {
                CmdBus_PushMouseWheel(&host->bus, (int16_t)wheel_notches);
                if( step == 2 + wheel_repeats )
                {
                    TORIRS_LOG(
                        "sim_wheel: %ld,%ld notches=%ld x%ld\n",
                        wheel_x,
                        wheel_y,
                        wheel_notches,
                        wheel_repeats);
                    wheel_frame = -1;
                }
            }
        }
    }
}

/* TORIRS_SIM_PINCH="frame,scale,x,y[;frame,scale,x,y...]": a trackpad
 * pinch of `scale` (2 = fingers twice as far apart) centred on canvas
 * (x,y). The pointer moves there on the frame -- a trackpad's pinch
 * is centred on the pointer -- and the pinch lands three frames later,
 * the same TORIRS_CMD_INPUT_PINCH the platform pushes from
 * NSEventTypeMagnify / SDL_MULTIGESTURE / a browser's ctrl+wheel. */
void
MainSim_Pinch(struct MainHost* host)
{
    assert(host);
    {
        static char const* pinch_cursor = NULL;
        static int pinch_init = 0;
        static long pinch_frame = -1, pinch_x, pinch_y;
        static double pinch_scale = 1.0;
        if( !pinch_init )
        {
            pinch_init = 1;
            pinch_cursor = getenv("TORIRS_SIM_PINCH");
        }
        if( pinch_frame < 0 && pinch_cursor && *pinch_cursor )
        {
            char* end = NULL;
            long const f = strtol(pinch_cursor, &end, 0);
            double scale = 0.0;
            long x = 0;
            long y = 0;
            if( end && *end == ',' )
                scale = strtod(end + 1, &end);
            if( end && *end == ',' )
                x = strtol(end + 1, &end, 0);
            if( end && *end == ',' )
                y = strtol(end + 1, &end, 0);
            pinch_cursor = (end && *end == ';') ? end + 1 : NULL;
            if( scale > 0.0 )
            {
                pinch_frame = f;
                pinch_scale = scale;
                pinch_x = x;
                pinch_y = y;
            }
        }
        if( pinch_frame >= 0 && host->harness.frame_count >= pinch_frame )
        {
            long const step = host->harness.frame_count - pinch_frame;
            if( step == 0 )
                CmdBus_PushMouseMove(&host->bus, (int16_t)pinch_x, (int16_t)pinch_y);
            else if( step >= 3 )
            {
                CmdBus_PushPinch(&host->bus, pinch_scale, (int16_t)pinch_x, (int16_t)pinch_y, 0);
                TORIRS_REPORT(
                    "sim_pinch: frame=%ld scale=%.3f at %ld,%ld\n",
                    (long)host->harness.frame_count,
                    pinch_scale,
                    pinch_x,
                    pinch_y);
                pinch_frame = -1;
            }
        }
    }
}

/* TORIRS_SIM_SCROLL="frame,dx,dy[,trackpad][;...]": the wheel's exact
 * deltas at the pointer, canvas pixels in SDL's sign (+dy scroll up,
 * +dx scroll right), `trackpad` 1 for a two-finger scroll, 0 (the
 * default) for a mouse wheel. Pushed as the platform does: the
 * TORIRS_CMD_INPUT_SCROLL and the integer wheel notches rounded out
 * of it (48 px a notch, the desktop SDL lane's). */
void
MainSim_Scroll(struct MainHost* host)
{
    assert(host);
    {
        static char const* scroll_cursor = NULL;
        static int scroll_init = 0;
        if( !scroll_init )
        {
            scroll_init = 1;
            scroll_cursor = getenv("TORIRS_SIM_SCROLL");
        }
        while( scroll_cursor && *scroll_cursor )
        {
            char* end = NULL;
            long const f = strtol(scroll_cursor, &end, 0);
            double dx = 0.0;
            double dy = 0.0;
            long trackpad = 0;
            if( f > host->harness.frame_count )
                break;
            if( end && *end == ',' )
                dx = strtod(end + 1, &end);
            if( end && *end == ',' )
                dy = strtod(end + 1, &end);
            if( end && *end == ',' )
                trackpad = strtol(end + 1, &end, 0);
            scroll_cursor = (end && *end == ';') ? end + 1 : NULL;
            CmdBus_PushScroll(&host->bus, dx, dy, 48, trackpad != 0, 0);
            if( (int)(dy / 48.0) != 0 )
                CmdBus_PushMouseWheel(&host->bus, (int16_t)(int)(dy / 48.0));
            TORIRS_REPORT(
                "sim_scroll: frame=%ld d=%.1f,%.1f trackpad=%ld\n",
                (long)host->harness.frame_count,
                dx,
                dy,
                trackpad);
        }
    }
}

/* TORIRS_SIM_TYPE="frame,c97,c108,k84": push key events at consecutive
 * main-loop frames starting at `frame`. Same grammar as the pre-loop
 * TORIRS_SIM_KEYS (c<character>, k<OSRS key code>), in-loop for the
 * same reason as TORIRS_SIM_HOOK above — a text prompt a *script*
 * opened does not exist until the panel that opens it is mounted. */
void
MainSim_Type(struct MainHost* host)
{
    assert(host);
    {
        static char const* type_cursor = NULL;
        static int type_init = 0;
        static long type_frame = -1;
        if( !type_init )
        {
            type_init = 1;
            type_cursor = getenv("TORIRS_SIM_TYPE");
        }
        /* Start (or restart, at a ';') a burst: read its frame number. */
        if( type_frame < 0 && type_cursor && *type_cursor )
        {
            char* end = NULL;
            type_frame = strtol(type_cursor, &end, 0);
            type_cursor = (end && *end == ',') ? end + 1 : NULL;
            if( !type_cursor )
                type_frame = -1;
        }
        if( type_frame >= 0 && type_cursor && *type_cursor && host->harness.frame_count >= type_frame )
        {
            char kind = *type_cursor++;
            char* end = NULL;
            long val = strtol(type_cursor, &end, 0);

            if( kind == 'c' )
                CmdBus_PushKeyEvent(&host->bus, -1, (int32_t)val, 0);
            else
                CmdBus_PushKeyEvent(&host->bus, (int32_t)val, 0, 0);
            TORIRS_REPORT("sim_type: %c%ld at frame %ld\n", kind, val, host->harness.frame_count);

            if( end && *end == ',' )
            {
                type_cursor = end + 1;
                type_frame = host->harness.frame_count + 1;
            }
            else if( end && *end == ';' )
            {
                type_cursor = end + 1;
                type_frame = -1; /* next burst names its own frame */
            }
            else
            {
                type_cursor = NULL;
                type_frame = -1;
            }
        }
    }
}

/* TORIRS_SIM_HOTKEY: a chord at a main-loop frame -- grammar and
 * semantics on struct SimHotkey above.
 *
 * Separate from the pre-loop TORIRS_SIM_KEYS block because that one
 * runs before the frame loop and behind App_BootWait; a binding is only
 * live once the tree is baked and App_Interact is running. Pushed on
 * the bus before this iteration's drain, so the press lands in this
 * frame's LibToriRS_Input edges, and the state machine keys on
 * frame_count (not loop iterations), so a frame the SIM_READY clock
 * holds still does not press twice. */
void
MainSim_Hotkey(struct MainHost* host)
{
    assert(host);
    {
        static int hk_count = 0;
        static int hk_init = 0;
        static unsigned hk_mods_held = 0;
        if( !hk_init )
        {
            char const* env = getenv("TORIRS_SIM_HOTKEY");
            hk_init = 1;
            if( env && *env )
                hk_entries = MainSim_HotkeyParse(env, &hk_count);
        }
        if( hk_count > 0 )
            MainSim_HotkeyStep(&host->bus, hk_entries, hk_count, &hk_mods_held, host->harness.frame_count);
    }
}

/* TORIRS_SIM_GESTURE="<frame>,<kind>,<x>,<y>,<a>[,<b>][;...]": the
 * gesture frames (TORIRS_CMD_GESTURE_PAN / _PINCH / _TWIST) at
 * main-loop frames, for photographs of the editor's gestures. The
 * grammar, the phases a run of entries makes and the log line are
 * input/torirs_gesture.h's (ToriRS_SimGestureParse / _Step), where
 * a test holds them. Keyed on frame_count like SIM_HOTKEY above,
 * so a held frame does not push twice; a malformed entry stops the
 * run for the reason a bad chord does. */
void
MainSim_Gesture(struct MainHost* host)
{
    assert(host);
    {
        static int sg_count = 0;
        static int sg_init = 0;
        static struct ToriRS_SimGestureState sg_state;
        if( !sg_init )
        {
            char const* env = getenv("TORIRS_SIM_GESTURE");
            sg_init = 1;
            ToriRS_SimGestureStateInit(&sg_state);
            if( env && *env )
            {
                char err[192];
                int const cap = ToriRS_SimGestureCapacity(env);
                sg_entries = ToriMem_Calloc(ToriMem_Process(), (size_t)cap, sizeof(*sg_entries));
                assert(sg_entries);
                sg_count = ToriRS_SimGestureParse(env, sg_entries, cap, err, sizeof(err));
                if( sg_count < 0 )
                {
                    TORIRS_ERR("sim_gesture: %s\n", err);
                    TORIRS_ERR(
                        "sim_gesture: grammar is <frame>,<pan|pan<N>|pinch|twist>,<x>,<y>,"
                        "<a>[,<b>][;...] (pan: dx,dy; pinch: ratio; twist: radians; "
                        "touch-<kind> flags a touchscreen)\n");
                    exit(2);
                }
            }
        }
        if( sg_count > 0 )
            ToriRS_SimGestureStep(sg_entries, sg_count, &sg_state, &host->bus, host->harness.frame_count);
    }
}

/*
 * TORIRS_SIM_KEYHOLD="<LibToriRS_KeyCode>[,<code>...]": press these
 * keys once, on the first frame, and never release them.
 *
 * Exists for the click sims below, which have no way to say "with
 * shift down" -- and shift is not a decoration on a right click, it is
 * what makes a whole class of rows appear at all. The cache's own
 * client ops ("Mark tile", "Tag") are shift-gated, and without this
 * there is no headless way to reach one.
 *
 * Held rather than pulsed because `key_held` is sticky until a key-up
 * (LibToriRS_Input_End): one press at the top of the run is the whole
 * mechanism, and nothing here ever wants to let go.
 */
void
MainSim_KeyHold(struct MainHost* host)
{
    assert(host);
    {
        static int keyhold_done = 0;
        static long keyhold_frame = -1;
        /* TORIRS_SIM_KEYHOLD_FRAME=N delays the press to loop iteration N:
         * a key pressed on frame 1 lands on the title screen, and a held
         * arrow there rotates no camera. */
        if( keyhold_frame < 0 )
        {
            char const* at = getenv("TORIRS_SIM_KEYHOLD_FRAME");
            keyhold_frame = at ? strtol(at, NULL, 0) : 1;
            if( keyhold_frame < 1 )
                keyhold_frame = 1;
        }
        if( !keyhold_done && host->harness.frame_count >= keyhold_frame )
        {
            char const* spec = getenv("TORIRS_SIM_KEYHOLD");
            keyhold_done = 1;
            while( spec && *spec )
            {
                char* end = NULL;
                long code = strtol(spec, &end, 0);
                if( end == spec )
                    break;
                CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)code);
                TORIRS_REPORT("sim_keyhold: holding key %ld\n", code);
                spec = (end && *end == ',') ? end + 1 : NULL;
            }
        }
    }
}

/* TORIRS_SIM_CLICK_AT="frame,x,y[,right][;frame,x,y...]":
 * inject a mouse click at the given main-loop frame — the
 * live-server harness (the pre-loop SIM_MOUSE_CLICK path runs
 * before login completes, too early to test the world). The
 * move lands 3 frames before the press so the hover pick set
 * (built during render) covers the click position. */
void
MainSim_ClickAt(struct MainHost* host)
{
    assert(host);
    {
        static char const* sim_at_cursor = NULL;
        static int sim_at_init = 0;
        static long pend_frame = -1, pend_x, pend_y, pend_right;
        if( !sim_at_init )
        {
            sim_at_init = 1;
            sim_at_cursor = getenv("TORIRS_SIM_CLICK_AT");
        }
        if( pend_frame < 0 && sim_at_cursor && *sim_at_cursor )
        {
            char* end = NULL;
            pend_frame = strtol(sim_at_cursor, &end, 0);
            if( end && *end == ',' )
            {
                pend_x = strtol(end + 1, &end, 0);
                pend_y = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                pend_right = 0;
                if( end && *end == ',' )
                    pend_right = strtol(end + 1, &end, 0);
                sim_at_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                sim_at_cursor = NULL;
                pend_frame = -1;
            }
        }
        if( pend_frame >= 0 && host->harness.frame_count >= pend_frame )
        {
            long step = host->harness.frame_count - pend_frame;
            uint8_t btn = pend_right ? 3 : 1;
            if( step == 0 )
            {
                CmdBus_PushMouseMove(&host->bus, (int)pend_x, (int)pend_y);
                TORIRS_REPORT(
                    "sim_click_at: frame=%ld move %ld,%ld right=%ld\n",
                    pend_frame,
                    pend_x,
                    pend_y,
                    pend_right);
            }
            else if( step == 3 )
            {
                CmdBus_PushMouseButton(
                    &host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, btn, (int)pend_x, (int)pend_y);
            }
            else if( step >= 4 )
            {
                CmdBus_PushMouseButton(
                    &host->bus, TORIRS_CMD_INPUT_MOUSE_UP, btn, (int)pend_x, (int)pend_y);
                TORIRS_REPORT("sim_click_at: released %ld,%ld\n", pend_x, pend_y);
                pend_frame = -1;
            }
        }
    }
}

/* TORIRS_SIM_MENU_ROW="frame,prefix": from that frame on, wait for an
 * open right-click menu with a row whose text starts with `prefix`
 * (colour tags included: "Tag @yel@") and left-click its centre with
 * the same move/press/release cadence as TORIRS_SIM_CLICK_AT. This is
 * how a plugin's retained menu row is picked headlessly: the menu's
 * position follows the click that opened it, so no fixed coordinate
 * can be written down in advance. */
void
MainSim_MenuRow(struct MainHost* host)
{
    assert(host);
    {
        static int sim_row_init = 0;
        static long row_frame = -1, row_step = -1;
        static char row_prefix[64];
        static int row_x, row_y;
        if( !sim_row_init )
        {
            char const* spec = getenv("TORIRS_SIM_MENU_ROW");
            char* end = NULL;
            sim_row_init = 1;
            if( spec && *spec )
            {
                row_frame = strtol(spec, &end, 0);
                if( end && *end == ',' )
                    snprintf(row_prefix, sizeof(row_prefix), "%s", end + 1);
                else
                    row_frame = -1;
            }
        }
        if( row_frame >= 0 && host->harness.frame_count >= row_frame )
        {
            if( row_step < 0 )
            {
                char text[128];
                if( App_MinimenuRowCenter(
                        &host->app, row_prefix, &row_x, &row_y, text, sizeof(text)) )
                {
                    row_step = 0;
                    CmdBus_PushMouseMove(&host->bus, row_x, row_y);
                    TORIRS_REPORT(
                        "sim_menu_row: frame=%ld row '%s' move %d,%d\n",
                        host->harness.frame_count,
                        text,
                        row_x,
                        row_y);
                }
            }
            else
            {
                row_step++;
                if( row_step == 3 )
                    CmdBus_PushMouseButton(
                        &host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, 1, row_x, row_y);
                else if( row_step >= 4 )
                {
                    CmdBus_PushMouseButton(
                        &host->bus, TORIRS_CMD_INPUT_MOUSE_UP, 1, row_x, row_y);
                    TORIRS_REPORT("sim_menu_row: released %d,%d\n", row_x, row_y);
                    row_frame = -1;
                }
            }
        }
    }
}

/* TORIRS_SIM_MOVE_AT="frame,x,y[;frame,x,y...]": park the pointer at a
 * main-loop frame WITHOUT pressing anything. The hover-driven native
 * paths (the cache's mouse-over highlight groups, tooltips, hover
 * colours) need the pointer over a subject for many frames; a click
 * would also walk, talk or open a menu and change what is being
 * measured. */
void
MainSim_MoveAt(struct MainHost* host)
{
    assert(host);
    {
        static char const* sim_move_cursor = NULL;
        static int sim_move_init = 0;
        static long move_frame = -1, move_x, move_y;
        if( !sim_move_init )
        {
            sim_move_init = 1;
            sim_move_cursor = getenv("TORIRS_SIM_MOVE_AT");
        }
        if( move_frame < 0 && sim_move_cursor && *sim_move_cursor )
        {
            char* end = NULL;
            move_frame = strtol(sim_move_cursor, &end, 0);
            if( end && *end == ',' )
            {
                move_x = strtol(end + 1, &end, 0);
                move_y = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                sim_move_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                sim_move_cursor = NULL;
                move_frame = -1;
            }
        }
        if( move_frame >= 0 && host->harness.frame_count >= move_frame )
        {
            CmdBus_PushMouseMove(&host->bus, (int)move_x, (int)move_y);
            TORIRS_REPORT(
                "sim_move_at: frame=%ld move %ld,%ld\n", move_frame, move_x, move_y);
            move_frame = -1;
        }
    }
}

