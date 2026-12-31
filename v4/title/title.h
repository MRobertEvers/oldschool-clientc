#ifndef V4_TITLE_H
#define V4_TITLE_H

/*
 * The screens before the game: the front menu, the login form with its name and password, what a
 * login's answer says. v3's form (game/rs_title.h) in a tree of its own, made of what the revision
 * says ([layout:title]). It is let go when a login is done, and made anew after a logout.
 *
 * It asks for nothing and logs nobody in: Title_HandleInput says what the player wants.
 *
 * In a world with an account server it has two more pages: Play Now for one saved account, and the
 * choice of another (Title_SetAccounts).
 *
 * Later: the fire.
 */
#include "game/rs_title.h"
#include "ui/uitree_interact.h"

#include <stdbool.h>
#include <stdint.h>

struct CacheProvider;
struct Title;
struct ToriRS_Task;
struct UITreeEmitBuffer;
struct UITreeHost;
struct UITreeHostRequest;

/* The revision's RevConfig files, NULL or empty for none. Strings outlive it. */
struct TitleFiles
{
    char const* ui;
    char const* cache;
    char const* in_manifest;
};
/* All that is given outlives it. */
struct Title*
Title_New(
    struct CacheProvider* provider,
    char const* enter_credentials, /* what it says of a form that is still empty; NULL: nothing */
    struct TitleFiles const* files);
void
Title_Free(struct Title* t); /* NULL is fine */

/* Its pictures into the provider; then the caller puts each into Scene, and says its id; then the
 * tree is made. */
struct ToriRS_Task*
CreateTask_TitleArt(struct Title* t);
int
Title_SpriteCount(struct Title const* t);
/* The provider's id of the `at`-th, and which picture of it. NULL: it is not the title's own. */
char const*
Title_Sprite(
    struct Title const* t,
    int at,
    int* id,
    int* frame);
void
Title_SetSprite(
    struct Title* t,
    int at,
    int scene_id);
void
Title_Build(struct Title* t);
bool
Title_IsBuilt(struct Title const* t); /* it is built */

/* NULL: an empty line. `screen` -1: as it is. */
void
Title_Say(
    struct Title* t,
    int screen,
    char const* line1,
    char const* line2,
    char const* line3);
/* The accounts that need no password. If there is one, the title begins with their page, and Cancel
 * goes back to it. `chosen`: whom Play Now is for; -1: no change. */
#define TITLE_ACCOUNTS_MAX 4
void
Title_SetAccounts(
    struct Title* t,
    char const* const* names,
    int count,
    int chosen);
/* The form's. `user` NULL: no change. `password` NULL: empty. */
void
Title_SetFields(
    struct Title* t,
    char const* user,
    char const* password);

struct TitleRequest
{
    enum
    {
        TITLE_REQUEST_NONE,
        TITLE_REQUEST_LOGIN,          /* the form was sent */
        TITLE_REQUEST_LINK_ACCOUNT,   /* and it is to be linked to the site's login */
        TITLE_REQUEST_LOGIN_UNLINKED, /* and it is not: both answer RS_TITLE_LINK_PROMPT */
        TITLE_REQUEST_PLAY_ACCOUNT,   /* `card` */
        TITLE_REQUEST_SIGN_OUT        /* all saved accounts are to be forgotten */
    } is;
    char const* user;
    char const* password;
    int card;
};
/* A frame's keys and clicks. Returns what the player asked for with them. */
struct TitleRequest
Title_HandleInput(
    struct Title* t,
    struct UITreeHost const* host,
    struct LibToriRS_Input* input,
    uint64_t now_ms);
/* A field has the keys: a phone shows its keyboard. */
bool
Title_HasFocusedField(struct Title const* t);
/* The first and the last row of that field on the canvas, as it was drawn. False: none has them. */
bool
Title_Field(
    struct Title const* t,
    int* top,
    int* bottom);

/* v3's walk over its tree asks this. False: it is not the title's to say. */
bool
Title_AnswerTree(
    struct Title* t,
    struct UITreeHostRequest* request,
    int* answer);
/* What is drawn, for a canvas of this size. `connecting`: a login is on its way. `made`: it is
 * another list than the last time. */
struct UITreeEmitBuffer*
Title_ListDrawn(
    struct Title* t,
    struct UITreeHost* host,
    int width,
    int height,
    bool connecting,
    bool* made);

#endif
