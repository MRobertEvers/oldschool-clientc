#ifndef V4_GAME_PLAYER_NAMES_2004_H
#define V4_GAME_PLAYER_NAMES_2004_H

/*
 * Who is named, in a client of 2004: the lists of friends and of those who are not heard, the rows
 * of the menu that name a player, and the report of one. The client itself does all of it; a newer
 * one has scripts for it. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct UIMinimenu;
struct UIMinimenuOption;

/* Menu options about who said the line, or wrote the private message, at this point. */
void
GameCore_AddSpeakerOptions(
    struct GameCore* core,
    int x,
    int y,
    struct UIMinimenu* menu);
/* A menu option that names a player. False: it is another. */
bool
GameCore_RunNameOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row);
/* `name`: "" if the player types it. */
void
GameCore_OpenReport(
    struct GameCore* core,
    char const* name);

/* Sends the name with the broken rule (0, 1, ...) and closes the screen. */
void
GameCore_SendReport(
    struct GameCore* core,
    int rule);
/* The screen of it is open. */
bool
GameCore_IsReportOpen(struct GameCore const* core);
/* The player has entered a name for a list. `name_for`: enum RS_ChatSocialInput. */
void
GameCore_HandleNamePrompt(
    struct GameCore* core,
    int name_for,
    char const* text);

#endif
