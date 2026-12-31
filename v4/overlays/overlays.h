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
 *     Overlays_BeginFrame(o, &look);
 *     Overlays_AddActor(o, &actor) ...    the npcs, then the players
 *     Overlays_AddArrow(...)
 *     Overlays_EndFrame(o);                 o->items, o->count: the entry of the interface's list
 *                                           behind
 *                                      the world
 */
#include "game/rs_hint_arrow.h"
#include "ui/uitree_entity_overlay.h"

#include <stdbool.h>
#include <stdint.h>

struct RS_HealthbarType;
struct ToriDraw_Font;
struct ToriDraw_Sprite;

/* How the words over a head are shown. */
enum OverlayEffect
{
    OVERLAY_EFFECT_NONE,
    OVERLAY_EFFECT_WAVE,
    OVERLAY_EFFECT_WAVE2,
    OVERLAY_EFFECT_SHAKE,
    OVERLAY_EFFECT_SCROLL,
    OVERLAY_EFFECT_SLIDE
};

enum
{
    MAX_SPEECH_LINES = 50,  /* one more is not shown */
    MAX_SPEECH_COLOURS = 8, /* of a line in a pattern of colours */
    MAX_SPEECH_BYTES = 4 * UITREE_ENTITY_OVERLAY_TEXT_LEN + 1
};

/* The colours of the letters of a line, where they are not all the same
 * (game/rs_overhead_speech.h). */
struct SpeechColours
{
    int colour; /* the server's number of it */
    int pattern_length;
    uint8_t pattern[MAX_SPEECH_COLOURS];
};

struct SpeechLine
{
    int x; /* its middle, and what it stands on */
    int y;
    bool avoids_others; /* it goes up until it lies over none of those before it */
    int half_width;     /* the room that others leave it */
    int height;
    uint32_t colour;
    struct SpeechColours letter_colours;
    enum OverlayEffect effect;
    int cycles_shown;            /* cycles since it was said */
    char text[MAX_SPEECH_BYTES]; /* with <lt> for a '<' */
};

struct Overlays
{
    struct RS_HintArrow hint;
    struct UITreeEntityOverlay* items; /* never NULL after Overlays_Init */
    int count;
    int cap;
    struct SpeechLine speech_lines[MAX_SPEECH_LINES]; /* drawn over them at the end */
    int speech_line_count;
    struct OverlaysSettings const* settings; /* from Begin to End */
};

/* A font: Scene's id for it, and itself; NULL while it is not here. */
struct OverlayFont
{
    int id;
    struct ToriDraw_Font* font;
};

/* The same for all actors of a picture. */
struct OverlaysSettings
{
    int view_x; /* the world's rectangle */
    int view_y;
    int view_width;
    int view_height;
    int cycle;                /* the world's: words that move */
    bool plain_speech;        /* the player's setting: all of it yellow and still */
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
    bool is_visible; /* it is before the camera */
    int x;
    int y;
};

/* A health bar, in the parts that its type is wide. */
struct OverlayBar
{
    struct RS_HealthbarType const* type; /* NULL: none is shown */
    struct OverlaySprite front;
    struct OverlaySprite back;
    int cycles_since_hit; /* cycles since the blow that it shows; less than 0: it is still in the
                             air */
    int previous_fill;    /* so much was full before that; -1: it was not shown */
    int start_fill;       /* in `cycles` cycles it goes from here */
    int end_fill;
    int cycles;
};

enum
{
    OVERLAY_HITS = 4,
    OVERLAY_ICONS = 32
};

struct OverlayActor
{
    struct OverlayPoint above_head; /* a little above the head */
    struct OverlayPoint head;
    struct OverlayPoint middle;
    struct OverlayBar bar;
    int health; /* and in 2004: so much of `health_max`. That 0: no bar is shown */
    int health_max;
    struct
    {
        bool is_set;
        struct OverlaySprite sprite; /* id 0: the number alone */
        int text_offset_y;
        int damage;
    } hits[OVERLAY_HITS];
    char const* speech; /* NULL: nothing */
    uint32_t speech_colour;
    struct SpeechColours speech_letter_colours;
    enum OverlayEffect speech_effect;
    int speech_cycles_left; /* cycles that it is still shown */
    bool is_player;
    bool is_hidden_staff; /* staff: only his bar and what he says */
    char const* name;     /* NULL: it is not shown */
    struct OverlaySprite
        icons[OVERLAY_ICONS]; /* a player's: from below; an npc's: by its places. id 0: none */
    int icon_count;
};

void
Overlays_Init(struct Overlays* o);
void
Overlays_Free(struct Overlays* o); /* its parts */

void
Overlays_BeginFrame(
    struct Overlays* o,
    struct OverlaysSettings const* look);
/* Health bar, hits, icons and speech of an actor. Returns the height that they take: an arrow
 * that points at the actor is drawn above. */
int
Overlays_AddActor(
    struct Overlays* o,
    struct OverlayActor const* a);
/* The same, by the client of 2004 (actor_2004.c). */
int
Overlays_AddActor2004(
    struct Overlays* o,
    struct OverlayActor const* a);
/* The hint arrow, `lift` pixels above the point. */
void
Overlays_AddArrow(
    struct Overlays* o,
    struct OverlayPoint const* at,
    struct OverlaySprite const* arrow,
    int lift);
void
Overlays_EndFrame(struct Overlays* o);
/* After Overlays_EndFrame: something that a plugin draws there. */
void
Overlays_AddPluginItem(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item);
/* One more item, over all others. */
void
Overlays_AddOnTop(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item);

#endif
