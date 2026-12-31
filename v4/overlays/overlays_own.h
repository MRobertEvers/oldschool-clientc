#ifndef V4_OVERLAYS_OWN_H
#define V4_OVERLAYS_OWN_H

/* overlays/ alone: what both sorts of actors are put together from. */
#include "overlays/overlays.h"

#define OVERLAY_GREEN 0xff00ff00u
#define OVERLAY_RED 0xffff0000u
#define OVERLAY_YELLOW 0xffffff00u
#define OVERLAY_BLACK 0xff000000u

/* As high as a bar is. */
void
Overlays_PutRect(
    struct Overlays* o,
    int x,
    int y,
    int width,
    uint32_t colour);
void
Overlays_PutSprite(
    struct Overlays* o,
    int x,
    int y,
    struct OverlaySprite const* sprite);
/* White. `x`: its middle; `y`: what it stands on. */
void
Overlays_PutShadowed(
    struct Overlays* o,
    int x,
    int y,
    struct OverlayFont const* font,
    char const* text);
/* ---- old_speech.c: the same for 2004 ---- */

void
Overlays_SpeakOld(
    struct Overlays* o,
    struct OverlayActor const* a);
/* All of it, once every actor is there. */
void
Overlays_EndOldSpeech(struct Overlays* o);

/* What he says is over all else. */
void
Overlays_Speak(
    struct Overlays* o,
    struct OverlayActor const* a);

#endif
