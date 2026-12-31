#ifndef V4_TITLE_H
#define V4_TITLE_H

/*
 * The screens before the game: the front menu, the login form with its name and password, what a
 * login's answer says. v3's form (game/rs_title.h) in a tree of its own, made of what the revision
 * says ([layout:title]). It is let go when a login is done, and made anew after a logout.
 *
 * It asks for nothing and logs nobody in: Title_Input says that the player wants to.
 *
 * Later: an account from a token instead of a password (v3: rs_title_accounts.h), and the fire.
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
/* A frame's keys and clicks. True: the player wants to log in, with these. */
bool
Title_Input(
    struct Title* t,
    struct UITreeHost const* host,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    char const** user,
    char const** password);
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
