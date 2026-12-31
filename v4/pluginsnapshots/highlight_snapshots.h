#ifndef V4_PLUGINSNAPSHOTS_HIGHLIGHT_SNAPSHOTS_H
#define V4_PLUGINSNAPSHOTS_HIGHLIGHT_SNAPSHOTS_H

/*
 * WHAT SCRIPTS HIGHLIGHT IN THE WORLD (their ops highlight_...): npcs, items, locs, players and
 * tiles, each by its type or as this one. v3 keeps what was asked for (struct RS_HighlightState);
 * here is what of the world that is now, with the colours of its group. v3's plugin nxt_highlight
 * draws it.
 *
 *     HighlightSnapshots_NoteScriptChange, _NoteLocChange, _NoteMapChange
 *                                       when something of it is another
 *     HighlightSnapshots_NeedsPlugin    once in a server tick, while no plugin is loaded
 *     HighlightSnapshots_Update         once for each picture: npcs and players move. A loc does
 *                                       not, and there are thousands: those that are highlighted
 *                                       are remembered until the highlights or a loc change
 */
#include "game/rs_shown_tiles.h"
#include "plugin/torirs_plugin_host.h"

#include <stdbool.h>

struct GameWorld;
struct RS_HighlightState;

struct HighlightList
{
    struct ToriRS_HighlightItem* items;
    int count;
    int capacity;
};

struct HighlightSnapshots
{
    struct HighlightList all; /* as of the last update */
    struct HighlightList locs;
    /* Of the tiles, those that the map has: most of what the player has marked is elsewhere, and in
     * an instance one of them may show more than once. */
    struct RS_ShownTiles tiles;
    int locs_revision; /* of the highlights for which `locs` was made. -1: a loc has changed */
    /* Only while no plugin is loaded: scripts highlight something, if it is there; and whether the
     * locs have to be searched for it once more. */
    bool has_active_group;
    bool needs_loc_search;
};

void
HighlightSnapshots_Init(struct HighlightSnapshots* h);
/* The lists go. */
void
HighlightSnapshots_Clear(struct HighlightSnapshots* h);

void
HighlightSnapshots_NoteScriptChange(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights);
/* A loc of the root map is another one. */
void
HighlightSnapshots_NoteLocChange(struct HighlightSnapshots* h);
/* All of the root map is. */
void
HighlightSnapshots_NoteMapChange(struct HighlightSnapshots* h);

/* Is anything there that is highlighted? The game's own scripts highlight marks of grace at each
 * login: so what needs the plugin that draws it is a highlighted thing in the world. */
bool
HighlightSnapshots_NeedsPlugin(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights,
    struct GameWorld* world);
void
HighlightSnapshots_Update(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights,
    struct GameWorld* world);

#endif
