#ifndef V4_OVERLAYS_H
#define V4_OVERLAYS_H

/*
 * What is drawn over the world: health bars, damage, names and icons of an actor, each above the
 * last, the hint arrow, and what is said, over all of them. As v3 has them
 * (app/app_overlay_entities.c), in its order.
 *
 * It is made anew for each picture; only where the hint arrow points lasts. It reads no World:
 * GameCore says of each actor what there is to show, and where on the canvas that is.
 *
 *     Overlays_Begin(o, &look);
 *     Overlays_AddActor(o, &actor) ...    the npcs, then the players
 *     Overlays_AddArrow(...)
 *     Overlays_End(o);                 o->items, o->count: the entry of the interface's list behind
 *                                      the world
 */
#include "game/rs_hint_arrow.h"
#include "ui/uitree_entity_overlay.h"

#include <stdbool.h>
#include <stdint.h>

struct RS_HealthbarType;
struct ToriDraw_Font;
struct ToriDraw_Sprite;

/* How the words over a head of 2004 are shown. */
enum OverlayEffect
{
    OVERLAY_STILL,
    OVERLAY_WAVES,
    OVERLAY_WAVES_BOTH_WAYS,
    OVERLAY_SHAKES,
    OVERLAY_SCROLLS,
    OVERLAY_SLIDES
};

enum
{
    OLD_SPEECHES = 50 /* one more is not shown */
};

struct OldSpeech
{
    int x; /* its middle, and what it stands on */
    int y;
    int half_width; /* the room that others leave it */
    int height;
    uint32_t colour;
    enum OverlayEffect effect;
    int gone; /* cycles since it was said */
    char text[UITREE_ENTITY_OVERLAY_TEXT_LEN];
};

struct Overlays
{
    struct RS_HintArrow hint;
    struct UITreeEntityOverlay* items; /* never NULL after Overlays_Init */
    int count;
    int cap;
    struct UITreeEntityOverlay* said; /* it comes behind them at the end */
    int said_count;
    int said_cap;
    struct OldSpeech speeches[OLD_SPEECHES];
    int speech_count;
    struct OverlaysLook const* look; /* from Begin to End */
};

/* A font: Scene's id for it, and itself; NULL while it is not here. */
struct OverlayFont
{
    int id;
    struct ToriDraw_Font* font;
};

/* The same for all actors of a picture. */
struct OverlaysLook
{
    int view_x; /* the world's rectangle */
    int view_y;
    int view_width;
    int view_height;
    int cycle;                /* the world's: words that move */
    bool plain_speech;        /* the player's setting in 2004: all of it yellow and still */
    struct OverlayFont small; /* damage */
    struct OverlayFont names;
    struct OverlayFont bold; /* what is said */
};

/* A picture: Scene's id for it, its frame, and that itself; NULL while it is not here. */
struct OverlaySprite
{
    int id;
    int frame;
    struct ToriDraw_Sprite const* art;
};

struct OverlayPoint
{
    bool is; /* it is before the camera */
    int x;
    int y;
};

/* A health bar, in the parts that its type is wide. */
struct OverlayBar
{
    struct RS_HealthbarType const* type; /* NULL: none is shown */
    struct OverlaySprite front;
    struct OverlaySprite back;
    int elapsed; /* cycles since the blow that it shows; less than 0: it is still in the air */
    int before;  /* so much was full before that; -1: it was not shown */
    int from;    /* in `cycles` cycles it goes from here */
    int to;
    int cycles;
};

enum
{
    OVERLAY_HITS = 4,
    OVERLAY_ICONS = 32
};

struct OverlayActor
{
    struct OverlayPoint over; /* a little above the head */
    struct OverlayPoint head;
    struct OverlayPoint middle;
    struct OverlayBar bar;
    int health; /* and in 2004: so much of `health_most`. That 0: no bar is shown */
    int health_most;
    struct
    {
        bool is;
        struct OverlaySprite sprite; /* id 0: the number alone */
        int text_down;
        int damage;
    } hits[OVERLAY_HITS];
    char const* said; /* NULL: nothing */
    uint32_t said_colour;
    enum OverlayEffect said_effect; /* 2004 */
    int said_left;                  /* cycles that it is still shown */
    bool player;
    bool hidden;      /* staff: only his bar and what he says */
    char const* name; /* NULL: it is not shown */
    struct OverlaySprite
        icons[OVERLAY_ICONS]; /* a player's: from below; an npc's: by its places. id 0: none */
    int icon_count;
};

void
Overlays_Init(struct Overlays* o);
void
Overlays_Free(struct Overlays* o); /* its parts */

void
Overlays_Begin(
    struct Overlays* o,
    struct OverlaysLook const* look);
/* How high what stands over him goes: an arrow that points at him hangs above that. */
int
Overlays_AddActor(
    struct Overlays* o,
    struct OverlayActor const* a);
/* The same, by the client of 2004 (old_actor.c). */
int
Overlays_AddOldActor(
    struct Overlays* o,
    struct OverlayActor const* a);
/* `lift`: over the point. */
void
Overlays_AddArrow(
    struct Overlays* o,
    struct OverlayPoint const* at,
    struct OverlaySprite const* arrow,
    int lift);
void
Overlays_End(struct Overlays* o);
/* After it: what others draw there, over all of it. */
void
Overlays_Add(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item);
/* One more, over all. */
void
Overlays_AddOnTop(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item);

#endif
