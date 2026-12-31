#ifndef V4_GAME_COMBAT_AREA_2004_H
#define V4_GAME_COMBAT_AREA_2004_H

/*
 * Where players may fight each other, in 225 and 245.2. Their servers do not say it: the client
 * knows the wilderness and the Duel Arena by their tiles (Client.java, updateWorldLocation), and by
 * that it offers "Attack", "Fight" or "Duel-with" in a player's menu and draws the skull with the
 * wilderness level. From 254 on the server sends both (SET_PLAYER_OP and an overlay), and all of
 * this does nothing. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct UIMinimenu;

/* The two signs that stand in the lower right corner of the world: then the sign of a multi-combat
 * area, which is there otherwise, is drawn above them. */
bool
GameCore_HasCombatAreaSign(struct GameCore* core);
void
GameCore_DrawCombatAreaSign(struct GameCore* core);

/* Before a menu is built: writes the rows that another player has here into GameCore.player_ops. */
void
GameCore_SetFixedPlayerOps(struct GameCore* core);
/* After it: "Trade with" stands over "Follow" here; v3's builder puts them the other way round. */
void
GameCore_OrderFixedPlayerRows(
    struct GameCore const* core,
    struct UIMinimenu* menu);

#endif
