#include "overlays/overlays.h"

#include "game/rs_healthbar.h"
#include "mem/torirs_mem.h"
#include "overlays/overlays_own.h"
#include "toridraw_font.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define WHITE 0xffffffffu
#define BLACK 0xff000000u

enum
{
    ITEMS_AT_FIRST = 128,
    ICON_STEP = 25,
    HALF_ICON = 12,
    /* The reference counts from here, and by these. */
    LIFT_AT_FIRST = -2,
    LIFT_OF_SPEECH = 12,
    LIFT_WITHOUT_BAR = 5
};

void
Overlays_Init(struct Overlays* o)
{
    assert(o);
    memset(o, 0, sizeof(*o));
    o->cap = o->said_cap = ITEMS_AT_FIRST;
    o->items = ToriMem_Alloc(ToriMem_Ui(), (size_t)o->cap * sizeof(*o->items));
    assert(o->items);
    o->said = ToriMem_Alloc(ToriMem_Ui(), (size_t)o->said_cap * sizeof(*o->said));
    assert(o->said);
}

void
Overlays_Free(struct Overlays* o)
{
    if( !o )
        return;
    ToriMem_Free(ToriMem_Ui(), o->items);
    ToriMem_Free(ToriMem_Ui(), o->said);
    memset(o, 0, sizeof(*o));
}

static void
add(
    struct UITreeEntityOverlay** items,
    int* count,
    int* cap,
    struct UITreeEntityOverlay const* item)
{
    if( *count == *cap )
    {
        *cap *= 2;
        *items = ToriMem_Realloc(ToriMem_Ui(), *items, (size_t)*cap * sizeof(**items));
        assert(*items);
    }
    (*items)[(*count)++] = *item;
}

static void
put(
    struct Overlays* o,
    struct UITreeEntityOverlay item)
{
    add(&o->items, &o->count, &o->cap, &item);
}

void
Overlays_PutRect(
    struct Overlays* o,
    int x,
    int y,
    int width,
    uint32_t colour)
{
    put(o,
        (struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_RECT,
                                      .x = x,
                                      .y = y,
                                      .w = width,
                                      .h = RS_HEALTHBAR_FALLBACK_HEIGHT,
                                      .color = colour });
}

void
Overlays_PutSprite(
    struct Overlays* o,
    int x,
    int y,
    struct OverlaySprite const* sprite)
{
    put(o,
        (struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                                      .x = x,
                                      .y = y,
                                      .scene_id = sprite->id,
                                      .atlas_index = sprite->frame });
}

/* `x`: its middle; `y`: what it stands on. */
static struct UITreeEntityOverlay
text_item(
    int x,
    int y,
    struct OverlayFont const* font,
    uint32_t colour,
    char const* text)
{
    struct UITreeEntityOverlay item = {
        .kind = UITREE_ENTITY_OVERLAY_TEXT, .x = x, .y = y, .font_id = font->id, .color = colour
    };

    snprintf(item.text, sizeof(item.text), "%s", text);
    return item;
}

void
Overlays_PutShadowed(
    struct Overlays* o,
    int x,
    int y,
    struct OverlayFont const* font,
    char const* text)
{
    put(o, text_item(x + 1, y + 1, font, BLACK, text));
    put(o, text_item(x, y, font, WHITE, text));
}

/* ---- the health bar ---- */

/* How much of `span` is full now. -1: nothing of it is shown yet. */
static int
filled(
    struct OverlayBar const* bar,
    int span)
{
    int const end = bar->to * span / bar->type->width;
    int const start = bar->from * span / bar->type->width;
    int fill = end;

    if( bar->elapsed < 0 )
    {
        /* The blow is still in the air: what was shown before it stays. */
        if( bar->before < 0 )
            return -1;
        fill = bar->before * span / bar->type->width;
    }
    else if( bar->elapsed < bar->cycles )
        fill = (end - start) * bar->elapsed / bar->cycles + start;
    if( bar->to > 0 && fill < 1 )
        fill = 1; /* who lives is never empty */
    return fill < 0 ? 0 : fill > span ? span : fill;
}

/* Of 255, how clear: it fades at its end, if its type says so. */
static int
faded(struct OverlayBar const* bar)
{
    struct RS_HealthbarType const* const type = bar->type;
    int solid;

    if( bar->elapsed < bar->cycles || type->fade_threshold < 0 ||
        type->persist_cycles <= type->fade_threshold )
        return 0;
    solid = ((bar->cycles + type->persist_cycles - bar->elapsed) << 8) /
            (type->persist_cycles - type->fade_threshold);
    return solid >= 0 && solid < 255 ? 255 - solid : 0;
}

/* Returns what it adds to the lift. */
static int
put_bar(
    struct Overlays* o,
    struct OverlayActor const* a,
    int lift)
{
    struct RS_HealthbarType const* const type = a->bar.type;
    struct ToriDraw_Sprite const* const front = a->bar.front.art;
    struct ToriDraw_Sprite const* const back = a->bar.back.art;
    int const padding = front && back && type->padding < front->width ? type->padding : 0;
    int const span = front && back ? front->width - padding * 2 : type->width;
    int const fill = filled(&a->bar, span);
    struct UITreeEntityOverlay item;
    int x = a->over.x - (span >> 1);

    assert(type->width > 0);
    if( fill < 0 )
        return 0;
    if( !front || !back )
    {
        int const y = a->over.y - (lift + RS_HEALTHBAR_FALLBACK_HEIGHT);

        Overlays_PutRect(o, x, y, fill, OVERLAY_GREEN);
        Overlays_PutRect(o, x + fill, y, span - fill, OVERLAY_RED);
        return RS_HEALTHBAR_FALLBACK_HEIGHT + 2;
    }
    x -= padding;
    item = (struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                                         .x = x,
                                         .y = a->over.y - (lift + back->height),
                                         .scene_id = a->bar.back.id,
                                         .trans = faded(&a->bar) };
    put(o, item);
    /* The full one over it, cut where it ends. */
    item.scene_id = a->bar.front.id;
    item.clip_x = x;
    item.clip_y = item.y;
    item.clip_w = padding + fill + (fill == span ? padding : 0);
    item.clip_h = front->height;
    if( item.clip_w > 0 )
        put(o, item);
    return back->height + 2;
}

/* ---- damage ---- */

static void
put_hits(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    static int const right[OVERLAY_HITS] = { 0, 0, -15, 15 };
    static int const up[OVERLAY_HITS] = { 0, 20, 10, 10 };
    struct OverlayFont const* const font = &o->look->small;

    for( int i = 0; i < OVERLAY_HITS; i++ )
    {
        struct ToriDraw_Sprite const* const art = a->hits[i].sprite.art;
        int const y = a->middle.y - up[i];
        char text[16];
        int text_width;
        int width;
        int left;

        if( !a->hits[i].is )
            continue;
        snprintf(text, sizeof(text), "%d", a->hits[i].damage);
        text_width = font->font ? ToriDraw2D_MeasureString(font->font, text) : 0;
        /* The number is in the middle of what is painted, which stands in a wider buffer. */
        width = art ? art->trim_width : text_width;
        left = a->middle.x + right[i] - ((2 + width) >> 1) + 2;
        if( art )
            Overlays_PutSprite(
                o, left - art->crop_x - art->trim_x, y - HALF_ICON, &a->hits[i].sprite);
        if( font->font )
            Overlays_PutShadowed(
                o,
                left + (width - text_width) / 2 + text_width / 2,
                y + 3 + a->hits[i].text_down,
                font,
                text);
    }
}

/* ---- icons ---- */

/* An npc's: each place is as high as the view's top is far, over the last (the reference). */
static void
put_npc_icons(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int const top = o->look->view_y;

    for( int i = 0; i < a->icon_count; i++ )
    {
        struct ToriDraw_Sprite const* const art = a->icons[i].art;

        if( art )
            Overlays_PutSprite(
                o,
                a->over.x - (art->trim_width >> 1),
                a->over.y - top + (top - art->trim_height - 2) * (i + 1) - art->trim_height - 4,
                &a->icons[i]);
    }
}

/* ---- all of one ---- */

void
Overlays_Speak(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    struct OverlayFont const* const font = &o->look->bold;
    struct UITreeEntityOverlay item;

    if( !a->said || !font->font || !a->head.is )
        return;
    item = text_item(a->head.x, a->head.y + 1, font, BLACK, a->said);
    add(&o->said, &o->said_count, &o->said_cap, &item);
    item = text_item(a->head.x, a->head.y, font, a->said_colour, a->said);
    add(&o->said, &o->said_count, &o->said_cap, &item);
}

int
Overlays_AddActor(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int lift = LIFT_AT_FIRST;

    assert(o);
    assert(o->look);
    assert(a);
    if( a->said )
        lift += LIFT_OF_SPEECH;
    if( a->bar.type && a->over.is )
        lift += put_bar(o, a, lift);
    if( lift == LIFT_AT_FIRST )
        lift = LIFT_WITHOUT_BAR;
    if( !a->hidden && a->middle.is )
        put_hits(o, a);
    Overlays_Speak(o, a);
    if( !a->player && a->over.is )
        put_npc_icons(o, a);
    if( !a->player || a->hidden )
        return lift;
    if( a->name )
    {
        lift += 4;
        if( o->look->names.font && a->name[0] && a->over.is )
            Overlays_PutShadowed(o, a->over.x, a->over.y - lift, &o->look->names, a->name);
        lift += 18;
    }
    for( int i = 0; i < a->icon_count; i++ )
    {
        lift += ICON_STEP;
        if( a->icons[i].id && a->over.is )
            Overlays_PutSprite(o, a->over.x - HALF_ICON, a->over.y - lift, &a->icons[i]);
    }
    return lift;
}

void
Overlays_AddArrow(
    struct Overlays* o,
    struct OverlayPoint const* at,
    struct OverlaySprite const* arrow,
    int lift)
{
    assert(o);
    assert(at);
    assert(arrow);
    if( at->is )
        Overlays_PutSprite(o, at->x - HALF_ICON, at->y - lift, arrow);
}

void
Overlays_Begin(
    struct Overlays* o,
    struct OverlaysLook const* look)
{
    assert(o);
    assert(o->items);
    assert(look);
    o->count = 0;
    o->said_count = 0;
    o->look = look;
}

void
Overlays_End(struct Overlays* o)
{
    assert(o);
    Overlays_EndOldSpeech(o);
    for( int i = 0; i < o->said_count; i++ )
        add(&o->items, &o->count, &o->cap, &o->said[i]);
    o->look = NULL;
}

void
Overlays_AddOnTop(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item)
{
    assert(o);
    assert(item);
    put(o, *item);
}

void
Overlays_Add(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item)
{
    assert(o);
    assert(item);
    put(o, *item);
}
