#include "settingspickers/settings_pickers.h"

#include "input/torirs_input.h"
#include "mem/torirs_mem.h"
#include "ui/settings_pickers.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree_debug_overlay.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <string.h>

enum
{
    /* A window has at most four things in it. */
    MAX_WIDGETS = 32,
    MAX_PRIMS = 1024,
    /* One frame's: a drag over the colours gives one, "Done" another. */
    MAX_CHOICES = 8,
};

/* What is there while a window is open. */
struct PickerWindows
{
    struct ToriRSChrome ui;
    struct UISettingsPickers v3;
    struct ToriRSChromePrim* prims; /* `ui`'s, with the pictures in them */
    int prim_count;
};

struct SettingsPickers
{
    struct PickerWindows* windows;              /* NULL: none is open */
    int sprites[TORIRS_CHROME_SKIN_SLOT_COUNT]; /* 0: not set */
    struct
    {
        int varp;
        int value;
    } choices[MAX_CHOICES];
    int choice_count;
};

static void*
allocate_block(
    size_t bytes,
    void* user)
{
    (void)user;
    return ToriMem_Alloc(ToriMem_Ui(), bytes);
}

static void
free_block(
    void* block,
    void* user)
{
    (void)user;
    ToriMem_Free(ToriMem_Ui(), block);
}

struct SettingsPickers*
SettingsPickers_New(void)
{
    struct SettingsPickers* const p = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*p));

    assert(p);
    return p;
}

static void
close_windows(struct SettingsPickers* p)
{
    if( !p->windows )
        return;
    ToriRSChrome_Free(&p->windows->ui);
    ToriMem_Free(ToriMem_Ui(), p->windows->prims);
    ToriMem_Free(ToriMem_Ui(), p->windows);
    p->windows = NULL;
}

void
SettingsPickers_Free(struct SettingsPickers* p)
{
    if( !p )
        return;
    close_windows(p);
    ToriMem_Free(ToriMem_Ui(), p);
}

/* As v3 makes the windows of its canvas (app_debug_overlay_init), at the interface's own size. */
static struct PickerWindows*
open_windows(struct SettingsPickers* p)
{
    struct PickerWindows* const windows = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*windows));
    struct ToriRSChromeSkin_Sprite const* const body =
        ToriRSChromeSkin_ForSlot(TORIRS_CHROME_SKIN_PANEL_BODY);

    assert(windows);
    assert(!p->windows);
    ToriRSChrome_SetStorage(&windows->ui, allocate_block, free_block, NULL);
    ToriRSChrome_Init(&windows->ui);
    ToriRSChrome_SetCapacity(&windows->ui, MAX_WIDGETS, MAX_PRIMS);
    for( int i = 0; i < TORIRS_CHROME_SKIN_SLOT_COUNT && i < ToriRSChromeSkin_Count(); i++ )
        ToriRSChrome_SetSkinAvailable(&windows->ui, i, 1);
    if( body )
    {
        windows->ui.skin_tile_w = body->w;
        windows->ui.skin_tile_h = body->h;
    }
    UISettingsPickers_Init(&windows->v3, &windows->ui);
    windows->prims = ToriMem_Calloc(ToriMem_Ui(), MAX_PRIMS, sizeof(*windows->prims));
    assert(windows->prims);
    return p->windows = windows;
}

/* ---- what is drawn ---- */

static void
assign_sprites(struct SettingsPickers* p)
{
    struct PickerWindows* const windows = p->windows;

    for( int i = 0; i < windows->prim_count; i++ )
        if( windows->prims[i].kind == TORIRS_CHROME_PRIM_SPRITE )
            windows->prims[i].sprite_scene_id = p->sprites[windows->prims[i].sprite_slot];
}

/* `anew`: v3 has built its list already. False: it is as it was. */
static bool
update_draw_list(
    struct SettingsPickers* p,
    bool anew)
{
    struct PickerWindows* const windows = p->windows;
    struct ToriRSChromePrim const* prims;

    ToriRSChrome_SetSurface(&windows->ui, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    if( !ToriRSChrome_Build(&windows->ui) && !anew )
        return false;
    ToriRSChrome_DamageClear(&windows->ui);
    prims = ToriRSChrome_Prims(&windows->ui, &windows->prim_count);
    assert(windows->prim_count <= MAX_PRIMS);
    memcpy(windows->prims, prims, (size_t)windows->prim_count * sizeof(*prims));
    assign_sprites(p);
    return true;
}

int
SettingsPickers_NextMissingSprite(
    struct SettingsPickers const* p,
    int slot)
{
    int next = -1;

    assert(p);
    for( int i = 0; p->windows && i < p->windows->prim_count; i++ )
    {
        struct ToriRSChromePrim const* const prim = &p->windows->prims[i];

        if( prim->kind == TORIRS_CHROME_PRIM_SPRITE && prim->sprite_slot > slot &&
            !p->sprites[prim->sprite_slot] && (next < 0 || prim->sprite_slot < next) )
            next = prim->sprite_slot;
    }
    return next;
}

void
SettingsPickers_SetSprite(
    struct SettingsPickers* p,
    int slot,
    int picture)
{
    assert(p);
    assert(slot >= 0);
    assert(slot < TORIRS_CHROME_SKIN_SLOT_COUNT);
    assert(picture > 0);
    p->sprites[slot] = picture;
    if( p->windows )
        assign_sprites(p);
}

int
SettingsPickers_GetDrawList(
    struct SettingsPickers const* p,
    struct ToriRSChromePrim const** prims)
{
    assert(p);
    assert(prims);
    *prims = p->windows ? p->windows->prims : NULL;
    return p->windows ? p->windows->prim_count : 0;
}

/* ---- they open ---- */

void
SettingsPickers_OpenColour(
    struct SettingsPickers* p,
    struct UITree const* tree,
    struct RS_CS2SettingsColourRequest const* request)
{
    struct PickerWindows* windows;

    assert(p);
    assert(tree);
    assert(request);
    windows = p->windows ? p->windows : open_windows(p);
    UISettingsPickers_OpenColour(&windows->v3, &windows->ui, tree, request);
    if( SettingsPickers_IsOpen(p) )
        (void)update_draw_list(p, true);
    else
        close_windows(p);
}

void
SettingsPickers_OpenNumber(
    struct SettingsPickers* p,
    struct UITree const* tree,
    struct RS_CS2SettingsNumberRequest const* request)
{
    struct PickerWindows* windows;

    assert(p);
    assert(tree);
    assert(request);
    windows = p->windows ? p->windows : open_windows(p);
    UISettingsPickers_OpenNumber(&windows->v3, &windows->ui, tree, request);
    if( SettingsPickers_IsOpen(p) )
        (void)update_draw_list(p, true);
    else
        close_windows(p);
}

bool
SettingsPickers_IsOpen(struct SettingsPickers const* p)
{
    assert(p);
    return p->windows && (UISettingsPickers_ColourVisible(&p->windows->v3) ||
                          UISettingsPickers_NumberVisible(&p->windows->v3));
}

/* ---- the hands ---- */

static bool
was_pressed_earlier(
    struct LibToriRS_Input const* input,
    enum LibToriRS_MouseButton button)
{
    return (input->mouse_button_held[button] || input->curr.mouse_button_up[button]) &&
           !input->curr.mouse_button_down[button];
}

/* True: it is on a window, or was pressed there and is not let go yet. A drag that began in the
 * game (the camera, an item) stays the game's to its end. */
static bool
handle_pointer(
    struct ToriRSChrome* ui,
    struct LibToriRS_Input const* input)
{
    struct LibToriRS_Input_State const* const now = &input->curr;
    int const x = now->mouse_x;
    int const y = now->mouse_y;
    bool const has_drag = ToriRSChrome_WantsPointer(ui, -1, -1) != 0; /* wherever it is */
    bool taken;

    if( !has_drag &&
        (was_pressed_earlier(input, TORIRSM_LEFT) || was_pressed_earlier(input, TORIRSM_MIDDLE)) )
        return false;
    taken = ToriRSChrome_WantsPointer(ui, x, y) != 0;
    (void)ToriRSChrome_MouseMove(ui, x, y);
    /* Where the button went down: the pointer may have moved on in the same frame. */
    if( now->mouse_button_down[TORIRSM_LEFT] &&
        ToriRSChrome_MouseDown(
            ui, input->press_origin_x[TORIRSM_LEFT], input->press_origin_y[TORIRSM_LEFT]) )
        taken = true;
    if( now->mouse_button_up[TORIRSM_LEFT] && ToriRSChrome_MouseUp(ui, x, y) )
        taken = true;
    return taken;
}

/* By the real client's number for the key, of those that a number is typed with. */
static int
to_edit_key(int key)
{
    switch( key )
    {
    case TORIRS_OSRSKEY_BACKSPACE:
        return TORIRS_CHROME_KEY_BACKSPACE;
    case TORIRS_OSRSKEY_DELETE:
        return TORIRS_CHROME_KEY_DELETE;
    case TORIRS_OSRSKEY_ENTER:
        return TORIRS_CHROME_KEY_ENTER;
    case TORIRS_OSRSKEY_ESCAPE:
        return TORIRS_CHROME_KEY_ESCAPE;
    case 96:
        return TORIRS_CHROME_KEY_LEFT;
    case 97:
        return TORIRS_CHROME_KEY_RIGHT;
    case 102:
        return TORIRS_CHROME_KEY_HOME;
    case 103:
        return TORIRS_CHROME_KEY_END;
    default:
        return TORIRS_CHROME_KEY_NONE;
    }
}

/* True: something is being typed into, so all the keys are its. */
static bool
handle_keys(
    struct ToriRSChrome* ui,
    struct LibToriRS_Input const* input)
{
    bool const typed = ToriRSChrome_InputFocused(ui) >= 0;

    for( int i = 0; typed && i < input->key_event_count; i++ )
    {
        struct LibToriRS_KeyEvent const* const key = &input->key_events[i];
        int const edit = to_edit_key(key->key_typed);

        if( key->key_pressed >= 32 && key->key_pressed < 127 )
            (void)ToriRSChrome_KeyChar(ui, key->key_pressed);
        else if( edit != TORIRS_CHROME_KEY_NONE )
            (void)ToriRSChrome_KeyEdit(ui, edit);
    }
    return typed;
}

/* v3's way to say it. It is kept until it is taken. */
static void
add_choice(
    void* user,
    int varp,
    int value)
{
    struct SettingsPickers* const p = user;

    if( p->choice_count > 0 && p->choices[p->choice_count - 1].varp == varp )
        p->choice_count--; /* Enter, and then "Done": the last word counts */
    assert(p->choice_count < MAX_CHOICES);
    p->choices[p->choice_count].varp = varp;
    p->choices[p->choice_count++].value = value;
}

struct SettingsPickersInput
SettingsPickers_HandleInput(
    struct SettingsPickers* p,
    struct UITree const* tree,
    struct LibToriRS_Input const* input,
    uint64_t now_ms)
{
    struct SettingsPickersInput taken = { 0 };
    struct PickerWindows* const windows = p->windows;

    assert(p);
    assert(tree);
    assert(input);
    if( !windows )
        return taken;
    ToriRSChrome_Tick(&windows->ui, (int64_t)now_ms);
    taken.pointer = handle_pointer(&windows->ui, input);
    taken.keys = handle_keys(&windows->ui, input);
    /* Each has the list built if something was pressed in its window, and says so. */
    taken.changed =
        UISettingsPickers_ColourTick(&windows->v3, &windows->ui, tree, add_choice, p) != 0;
    taken.changed |=
        UISettingsPickers_NumberTick(&windows->v3, &windows->ui, tree, add_choice, p) != 0;
    if( SettingsPickers_IsOpen(p) )
        taken.changed |= update_draw_list(p, taken.changed);
    else
        close_windows(p);
    return taken;
}

bool
SettingsPickers_TakeChoice(
    struct SettingsPickers* p,
    int* varp,
    int* value)
{
    assert(p);
    assert(varp);
    assert(value);
    if( p->choice_count == 0 )
        return false;
    *varp = p->choices[0].varp;
    *value = p->choices[0].value;
    p->choice_count--;
    memmove(&p->choices[0], &p->choices[1], (size_t)p->choice_count * sizeof(p->choices[0]));
    return true;
}
