#ifndef V4_TITLE_H
#define V4_TITLE_H

/*
 * The screens before the game: the front menu, the login form with its name and password, what a
 * login's answer says. In a world with an account server there are two more: Play Now for one saved
 * account, and the choice of another.
 *
 * It has all that belongs to them: what is typed and what is said, the names of the accounts, its
 * components with their pictures, and what the mouse is on. It looks nothing up, loads nothing and
 * logs nobody in: for that it asks, and GameCore answers. Pictures are plain numbers here.
 *
 *     while( Title_NextRequest(t, &request) )
 *         do what it asks, and answer with the function that stands beside its kind
 *
 * After Title_Open a Task answers those for which something has to be loaded. Once the title has
 * its components, in every frame:
 *
 *     Title_HandleInput(t, input, now_ms);     then answer what the player asks for
 *     Title_BuildDrawList(t, ...);                 the picture
 *
 * All zero: closed. It is closed when a login is done, and opened again after a logout.
 *
 * Later: the fire.
 */
#include "game/rs_title.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_interact.h"

#include <stdbool.h>
#include <stdint.h>

struct Title;
struct UITree;

/* ---- what it asks for ----
 *
 * One with an answer stays until it is answered; one without is given once. */

enum TitleRequestKind
{
    /* These have no answer. The first three may come at any time. */
    TITLE_FREE_SPRITE,
    TITLE_REPEAT_KEYBOARD, /* a button was pressed: a phone shows its keyboard again, if a field has
                              the keys */
    TITLE_CANCEL_LOGIN,    /* Escape: a login that is on its way is given up */
    TITLE_TOGGLE_MUSIC,    /* the button in the corner: Title_SetMusicOn */
    /* One of these a frame: the player wants it. While a login is on its way it is nothing. */
    TITLE_LOG_IN,          /* user, password */
    TITLE_LINK_ACCOUNT,    /* the same, and it is to be linked to the site's login */
    TITLE_LOG_IN_UNLINKED, /* and it is not: both answer the page RS_TITLE_LINK_PROMPT */
    TITLE_PLAY_ACCOUNT,    /* account */
    TITLE_SIGN_OUT,        /* all saved accounts are to be forgotten */
    /* From here on something may have to be loaded first. */
    TITLE_FIND_COMPONENTS, /* Title_SetComponents */
    TITLE_FIND_ACCOUNTS,   /* Title_SetAccounts */
};

struct TitleRequest
{
    enum TitleRequestKind kind;
    int sprite;
    int account;      /* of Title_SetAccounts's names */
    char const* user; /* of the form. Good until Title_SetFields and the next input */
    char const* password;
};

/* The next thing GameCore has to do for the title screen. False: nothing. */
bool
Title_NextRequest(
    struct Title* t,
    struct TitleRequest* request);

enum
{
    TITLE_ACCOUNTS_MAX = 4
};
/* The components that it shows, moves or writes. */
enum TitleNode
{
    TITLE_NODE_MENU_PAGE,
    TITLE_NODE_FORM_PAGE,
    TITLE_NODE_INFO_PAGE,
    TITLE_NODE_ACCOUNTS_PAGE,
    TITLE_NODE_CHARACTERS_PAGE,
    TITLE_NODE_LINK_PAGE,
    TITLE_NODE_PROGRESS_PAGE,
    TITLE_NODE_FORM_BUTTONS,
    TITLE_NODE_CHOSEN_NAME,
    TITLE_NODE_ACCOUNTS_ICON,
    TITLE_NODE_ACCOUNT,                                                /* of each its plate, */
    TITLE_NODE_ACCOUNT_NAME = TITLE_NODE_ACCOUNT + TITLE_ACCOUNTS_MAX, /* and its name */
    TITLE_NODE_FIELD = TITLE_NODE_ACCOUNT_NAME + TITLE_ACCOUNTS_MAX,   /* by enum RS_TitleField */
    TITLE_NODE_COUNT = TITLE_NODE_FIELD + RS_TITLE_FIELD_COUNT
};

/* What the revision has it look like. The tree and the array of sprites are the title's from now
 * on; of each sprite it says when it is to be freed. */
struct TitleComponents
{
    struct UITree* tree;
    int32_t nodes[TITLE_NODE_COUNT]; /* in the tree. -1: the revision has none */
    int* sprites;                    /* ToriMem_Ui. NULL: none */
    int sprite_count;
};
void
Title_SetComponents(
    struct Title* t,
    struct TitleComponents const* components);
/* The accounts that need no password. If there is one, the title begins with their page.
 * `chosen`: the one that Play Now uses; -1: unchanged. */
void
Title_SetAccounts(
    struct Title* t,
    char const* const* names,
    int count,
    int chosen);

/* Whether the music button shows that music is on. */
void
Title_SetMusicOn(
    struct Title* t,
    bool on);
/* The song that the title's button names. -1: none, or it was not drawn yet. */
int
Title_GetSong(struct Title const* t);

/* ---- its fires ---- */

/* Where the fire of this side is. NULL: the revision has none, or it was not drawn yet. */
struct TitleFire const*
Title_GetFire(
    struct Title const* t,
    int side);
/* The fire's next image; returns the one before, for the caller to free. 0: none. */
int
Title_SetFireSprite(
    struct Title* t,
    int side,
    int sprite);

/* ---- it comes and goes ---- */

/* `enter_credentials`: the message for an empty form, NULL for none; it has to outlive the
 * title. */
void
Title_Open(
    struct Title* t,
    char const* enter_credentials);
/* Forgets everything, the password first, and asks for its sprites to be freed. */
void
Title_Close(struct Title* t);
bool
Title_IsOpen(struct Title const* t);
bool
Title_IsShown(struct Title const* t); /* and its components are there */

/* ---- what it says ---- */

/* The three lines of the message, and another page of the title (`screen`), or less than 0 to
 * stay. */
void
Title_ShowMessage(
    struct Title* t,
    int screen,
    char const* line1,
    char const* line2,
    char const* line3);
/* `user` NULL: unchanged. `password` NULL: empty. */
void
Title_SetFields(
    struct Title* t,
    char const* user,
    char const* password);

/* ---- a frame ---- */

/* Keys and clicks of this frame. */
void
Title_HandleInput(
    struct Title* t,
    struct LibToriRS_Input* input,
    uint64_t now_ms);
/* The draw list for a canvas of this size; fonts have the cache's numbers. `connecting`: a login
 * is in progress. `made`: it is another list than the last one. */
struct UITreeEmitBuffer*
Title_BuildDrawList(
    struct Title* t,
    int width,
    int height,
    bool connecting,
    bool* made);
/* The keyboard covers another area: the draw list has to be made again. */
void
Title_InvalidateLayout(struct Title* t);
/* A text field has the focus, so a phone shows its keyboard. */
bool
Title_HasFocusedField(struct Title const* t);

/* ---- the form, for a platform that lays fields of its own over it (GameCore_TakeLoginForm)
 * ---- */

/* True, once: since the last call the form was made anew, so what is in its fields, which of them
 * has the focus or where they are may be another. The caret alone is no change. */
bool
Title_TakeFormChange(struct Title* t);
struct TitleFieldLine
{
    int x; /* on the canvas */
    int baseline;
    int width;
    int font; /* the cache's number */
};
/* The line of text of this field, where it is drawn. False: the form is not shown. */
bool
Title_FindFieldLine(
    struct Title const* t,
    enum RS_TitleField field,
    struct TitleFieldLine* line);
/* These three need the form to be shown (Title_HasFocusedField). */
void
Title_SetFieldText(
    struct Title* t,
    enum RS_TitleField field,
    char const* text);
void
Title_FocusField(
    struct Title* t,
    enum RS_TitleField field);
void
Title_SubmitForm(struct Title* t); /* as Enter in the password */

/* First and last canvas row of the focused text field, before anything is moved for the
 * keyboard. False: none has the focus. */
bool
Title_FindFocusedFieldRows(
    struct Title const* t,
    int* top,
    int* bottom);

/* ---- its data ---- */

enum
{
    TITLE_FIRE_COUNT = 2 /* left and right */
};

/* A fire of the revision's: its place in its strip, in v3's words (engine/title_flames.h). */
struct TitleFire
{
    bool is_placed; /* it was drawn: so all of this is known */
    int bias;
    int sway;
    int run;
    int row;
    int blur;
    int sprite; /* 0: none yet */
};

struct Title
{
    bool is_open;
    char const* enter_credentials;
    struct RS_Title form; /* v3's: the page, the fields, the three lines */
    struct TitleComponents components;
    struct UIInteraction* interaction; /* on them */
    struct TitleFire fires[TITLE_FIRE_COUNT];
    char account_names[TITLE_ACCOUNTS_MAX][64];
    int account_count;
    bool accounts_known;
    int song_plus1; /* 0: none is known */
    bool music_on;

    /* ---- asked for ---- */
    bool keyboard_requested;
    bool cancel_requested;
    bool music_pressed;
    bool sign_out_pressed;
    bool has_player_request;
    struct TitleRequest player_request; /* what for */

    /* ---- the last picture ---- */
    bool changed;      /* it is not what is to be seen any more */
    bool form_changed; /* Title_TakeFormChange */
    int width;         /* of its canvas */
    int height;
    bool connecting;
    int caret_blink_steps; /* steps of 20 ms from one caret to the next. 0: there is none in the
                              list */
    bool caret_visible;
    uint64_t now_ms;
    char field_text[RS_TITLE_FIELD_COUNT][RS_TITLE_FIELD_LEN + 64]; /* a field as it is drawn */
    struct UITreeEmitBuffer list;
};

#endif
