#ifndef V4_GAME_OVERLAYS_CHANGES_H
#define V4_GAME_OVERLAYS_CHANGES_H

/* What is over the actors, and what scripts hang there (overlays/overlays.h). As for the round map,
 * its entry in the interface's list is filled at Paint. Included by game/ alone. */
struct GameCore;
struct UITreeEmitBuffer;
struct UITreeHostRequest;

/* The node under which scripts hang theirs, in a new tree. */
void
GameCore_OpenOverlays(struct GameCore* core);
/* The layers of scripts go where their npc or tile is on the canvas. Before the list of a
 * picture. */
void
GameCore_PlaceScriptLayers(struct GameCore* core);
/* What v3's tree asks for its entry. */
int
GameCore_AnswerTreeOverlays(
    struct GameCore* core,
    struct UITreeHostRequest* request);
/* A new list. */
void
GameCore_BindOverlaysEntry(
    struct GameCore* core,
    struct UITreeEmitBuffer* list);
/* For the picture. */
void
GameCore_PaintOverlays(struct GameCore* core);

#endif
