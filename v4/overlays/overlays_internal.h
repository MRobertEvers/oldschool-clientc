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
/* ---- speech.c ---- */

/* What the actor says, with its effect; drawn by Overlays_DrawSpeechLines. */
void
Overlays_AddSpeech(
    struct Overlays* o,
    struct OverlayActor const* a);
/* The same by the client of 2004: its text has no markup, and lines that would overlap are moved
 * apart. */
void
Overlays_AddSpeech2004(
    struct Overlays* o,
    struct OverlayActor const* a);
/* Once all actors are added: over everything else. */
void
Overlays_DrawSpeechLines(struct Overlays* o);

#endif
