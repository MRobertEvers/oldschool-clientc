#ifndef V4_OVERLAYS_INTERNAL_H
#define V4_OVERLAYS_INTERNAL_H

/* overlays/ alone: what both sorts of actors are put together from. */
#include "overlays/overlays.h"

#define OVERLAY_GREEN 0xff00ff00u
#define OVERLAY_RED 0xffff0000u
#define OVERLAY_YELLOW 0xffffff00u
#define OVERLAY_BLACK 0xff000000u

/* A rectangle with the height of a health bar. */
void
Overlays_AddRect(
    struct Overlays* o,
    int x,
    int y,
    int width,
    uint32_t colour);
void
Overlays_AddSprite(
    struct Overlays* o,
    int x,
    int y,
    struct OverlaySprite const* sprite);
/* White text with a black shadow. `x`: its centre; `y`: its baseline. */
void
Overlays_AddShadowedText(
    struct Overlays* o,
    int x,
    int y,
    struct OverlayFont const* font,
    char const* text);
/* ---- speech_2004.c: the same for 2004 ---- */

/* What the actor says, with its effect; placed by Overlays_PlaceSpeech2004. */
void
Overlays_AddSpeech2004(
    struct Overlays* o,
    struct OverlayActor const* a);
/* Once all actors are added: moves overlapping lines up and draws them. */
void
Overlays_PlaceSpeech2004(struct Overlays* o);

/* What the actor says; drawn over everything else. */
void
Overlays_AddSpeech(
    struct Overlays* o,
    struct OverlayActor const* a);

#endif
