#ifndef V4_GAME_OLD_NAMES_H
#define V4_GAME_OLD_NAMES_H

/*
 * Who is named, in a client of 2004: the lists of friends and of those who are not heard, the rows
 * of the menu that name a player, and the report of one. The client itself does all of it; a newer
 * one has scripts for it. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct UIMinimenu;
struct UIMinimenuOption;

/* Of who said the line of the chat box there, or wrote the private message. */
void
GameCore_AddChatRows(
    struct GameCore* core,
    int x,
    int y,
    struct UIMinimenu* menu);
/* A row that names a player: of a line of the chat, or of the lists of friends. False: it is
 * another. */
bool
GameCore_RunNameRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row);
/* `name`: "" to type it. */
void
GameCore_OpenReport(
    struct GameCore* core,
    char const* name);

/* The name in it goes to the server, with the rule that was broken: 0, 1, ... It closes. */
void
GameCore_SendReport(
    struct GameCore* core,
    int rule);
/* The screen of it is open. */
bool
GameCore_IsReporting(struct GameCore const* core);
/* `name_for`: enum RS_ChatSocialInput. */
void
GameCore_ChangeNames(
    struct GameCore* core,
    int name_for,
    char const* text);

#endif
