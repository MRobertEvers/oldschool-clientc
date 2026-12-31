#ifndef V4_GAME_OVERLAYS_CHANGES_H
#define V4_GAME_OVERLAYS_CHANGES_H

/* What is over the actors, and what scripts hang there (overlays/overlays.h). As for the round map,
 * its entry in the interface's list is filled at Paint. Included by game/ alone. */
struct GameCore;
struct UITreeEmitBuffer;
struct UITreeHostRequest;

/* In a new component tree: the box for layers that follow entities. */
void
GameCore_AddWorldLayer(struct GameCore* core);
/* Before the draw list: moves the layers of scripts to their npc or tile. */
void
GameCore_PlaceScriptLayers(struct GameCore* core);
/* What v3's tree asks for its entry. */
int
GameCore_AnswerTreeOverlaysRequest(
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
