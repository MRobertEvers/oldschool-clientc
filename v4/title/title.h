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
 *     Title_ListDrawn(t, ...);                 the picture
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
    TITLE_TOGGLE_MUSIC,    /* the button in the corner: Title_SetMusic */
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

/* False: nothing is missing. */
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
/* The accounts that need no password; also whenever they are others. If there is one, the title
 * begins with their page, and Cancel goes back to it. `chosen`: whom Play Now is for; -1: no
 * change. */
void
Title_SetAccounts(
    struct Title* t,
    char const* const* names,
    int count,
    int chosen);

/* Its button shows whether the song is heard. */
void
Title_SetMusic(
    struct Title* t,
    bool on);
/* The song that the button names. -1: none, or it was never drawn. */
int
Title_Song(struct Title const* t);

/* ---- its fires ---- */

/* NULL: the revision has none there, or it was not drawn yet. */
struct TitleFire const*
Title_FirePlace(
    struct Title const* t,
    int side);
/* Its picture from now on; returns the one before, the caller's again. 0: none. */
int
Title_SwapFire(
    struct Title* t,
    int side,
    int sprite);

/* ---- it comes and goes ---- */

/* `enter_credentials`: what it says of a form that is still empty; NULL: nothing. It outlives the
 * title. */
void
Title_Open(
    struct Title* t,
    char const* enter_credentials);
/* It forgets all, the password first, and asks for its sprites to be freed. */
void
Title_Close(struct Title* t);
bool
Title_IsOpen(struct Title const* t);
bool
Title_IsShown(struct Title const* t); /* and its components are there */

/* ---- what it says ---- */

/* NULL: an empty line. `screen` -1: as it is. */
void
Title_Say(
    struct Title* t,
    int screen,
    char const* line1,
    char const* line2,
    char const* line3);
/* The form's. `user` NULL: no change. `password` NULL: empty. */
void
Title_SetFields(
    struct Title* t,
    char const* user,
    char const* password);

/* ---- a frame ---- */

/* Its keys and clicks. */
void
Title_HandleInput(
    struct Title* t,
    struct LibToriRS_Input* input,
    uint64_t now_ms);
/* What is drawn, for a canvas of this size: v3's list, in which a font is the cache's number.
 * `connecting`: a login is on its way. `made`: it is another list than the last time. */
struct UITreeEmitBuffer*
Title_ListDrawn(
    struct Title* t,
    int width,
    int height,
    bool connecting,
    bool* made);
/* A keyboard covers another part of the canvas, or all is lifted higher over it. */
void
Title_LayOutAnew(struct Title* t);
/* A field has the keys: a phone shows its keyboard. */
bool
Title_HasFocusedField(struct Title const* t);
/* The first and the last row of that field, as if nothing was lifted over a keyboard. False: none
 * has the keys. */
bool
Title_FindFocusedRows(
    struct Title const* t,
    int* top,
    int* bottom);

/* ---- its data ---- */

enum
{
    TITLE_FIRES = 2 /* left and right */
};

/* A fire of the revision's: its place in its strip, in v3's words (engine/title_flames.h). */
struct TitleFire
{
    bool placed; /* it was drawn: so all of this is known */
    int bias;
    int sway;
    int run;
    int row;
    int blur;
    int sprite; /* 0: none yet */
};

struct Title
{
    bool open;
    char const* enter_credentials;
    struct RS_Title form; /* v3's: the page, the fields, the three lines */
    struct TitleComponents components;
    struct UIInteraction* pointer; /* on them */
    struct TitleFire fires[TITLE_FIRES];
    char account_names[TITLE_ACCOUNTS_MAX][64];
    int account_count;
    bool accounts_known;
    int song_plus1; /* 0: none is known */
    bool music_on;

    /* ---- asked for ---- */
    bool keyboard_wanted;
    bool cancel_wanted;
    bool music_pressed;
    bool sign_out_pressed;
    bool player_asks;
    struct TitleRequest asked; /* what for */

    /* ---- the last picture ---- */
    bool changed; /* it is not what is to be seen any more */
    int width;    /* of its canvas */
    int height;
    bool connecting;
    int blinks; /* steps of 20 ms from one caret to the next. 0: there is none in the list */
    bool caret;
    uint64_t now_ms;
    char line[RS_TITLE_FIELD_COUNT][RS_TITLE_FIELD_LEN + 64]; /* a field as it is drawn */
    struct UITreeEmitBuffer list;
};

#endif
