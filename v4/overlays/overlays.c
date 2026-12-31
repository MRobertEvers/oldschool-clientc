#include "overlays/overlays.h"

#include "game/rs_healthbar.h"
#include "mem/torirs_mem.h"
#include "overlays/overlays_internal.h"
#include "toridraw_font.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define WHITE 0xffffffffu
#define BLACK 0xff000000u

enum
{
    INITIAL_ITEMS = 128,
    ICON_STEP = 25,
    HALF_ICON = 12,
    /* The reference counts from here, and by these. */
    FIRST_LIFT = -2,
    SPEECH_LIFT = 12,
    NO_BAR_LIFT = 5
};

void
Overlays_Init(struct Overlays* o)
{
    assert(o);
    memset(o, 0, sizeof(*o));
    o->cap = o->speech_capacity = INITIAL_ITEMS;
    o->items = ToriMem_Alloc(ToriMem_Ui(), (size_t)o->cap * sizeof(*o->items));
    assert(o->items);
    o->speech = ToriMem_Alloc(ToriMem_Ui(), (size_t)o->speech_capacity * sizeof(*o->speech));
    assert(o->speech);
}

void
Overlays_Free(struct Overlays* o)
{
    if( !o )
        return;
    ToriMem_Free(ToriMem_Ui(), o->items);
    ToriMem_Free(ToriMem_Ui(), o->speech);
    memset(o, 0, sizeof(*o));
}

static void
append_item(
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
add_item(
    struct Overlays* o,
    struct UITreeEntityOverlay item)
{
    append_item(&o->items, &o->count, &o->cap, &item);
}

void
Overlays_AddRect(
    struct Overlays* o,
    int x,
    int y,
    int width,
    uint32_t colour)
{
    add_item(
        o,
        (struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_RECT,
                                      .x = x,
                                      .y = y,
                                      .w = width,
                                      .h = RS_HEALTHBAR_FALLBACK_HEIGHT,
                                      .color = colour });
}

void
Overlays_AddSprite(
    struct Overlays* o,
    int x,
    int y,
    struct OverlaySprite const* sprite)
{
    add_item(
        o,
        (struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                                      .x = x,
                                      .y = y,
                                      .scene_id = sprite->id,
                                      .atlas_index = sprite->frame });
}

/* `x`: its middle; `y`: what it stands on. */
static struct UITreeEntityOverlay
make_text_item(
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
Overlays_AddShadowedText(
    struct Overlays* o,
    int x,
    int y,
    struct OverlayFont const* font,
    char const* text)
{
    add_item(o, make_text_item(x + 1, y + 1, font, BLACK, text));
    add_item(o, make_text_item(x, y, font, WHITE, text));
}

/* ---- the health bar ---- */

/* How much of `span` is full now. -1: nothing of it is shown yet. */
static int
calculate_bar_fill(
    struct OverlayBar const* bar,
    int span)
{
    int const end = bar->end_fill * span / bar->type->width;
    int const start = bar->start_fill * span / bar->type->width;
    int fill = end;

    if( bar->cycles_since_hit < 0 )
    {
        /* The blow is still in the air: what was shown before it stays. */
        if( bar->previous_fill < 0 )
            return -1;
        fill = bar->previous_fill * span / bar->type->width;
    }
    else if( bar->cycles_since_hit < bar->cycles )
        fill = (end - start) * bar->cycles_since_hit / bar->cycles + start;
    if( bar->end_fill > 0 && fill < 1 )
        fill = 1; /* who lives is never empty */
    return fill < 0 ? 0 : fill > span ? span : fill;
}

/* Of 255, how clear: it fades at its end, if its type says so. */
static int
calculate_bar_transparency(struct OverlayBar const* bar)
{
    struct RS_HealthbarType const* const type = bar->type;
    int solid;

    if( bar->cycles_since_hit < bar->cycles || type->fade_threshold < 0 ||
        type->persist_cycles <= type->fade_threshold )
        return 0;
    solid = ((bar->cycles + type->persist_cycles - bar->cycles_since_hit) << 8) /
            (type->persist_cycles - type->fade_threshold);
    return solid >= 0 && solid < 255 ? 255 - solid : 0;
}

/* Returns what it adds to the lift. */
static int
add_health_bar(
    struct Overlays* o,
    struct OverlayActor const* a,
    int lift)
{
    struct RS_HealthbarType const* const type = a->bar.type;
    struct ToriDraw_Sprite const* const front = a->bar.front.art;
    struct ToriDraw_Sprite const* const back = a->bar.back.art;
    int const padding = front && back && type->padding < front->width ? type->padding : 0;
    int const span = front && back ? front->width - padding * 2 : type->width;
    int const fill = calculate_bar_fill(&a->bar, span);
    struct UITreeEntityOverlay item;
    int x = a->above_head.x - (span >> 1);

    assert(type->width > 0);
    if( fill < 0 )
        return 0;
    if( !front || !back )
    {
        int const y = a->above_head.y - (lift + RS_HEALTHBAR_FALLBACK_HEIGHT);

        Overlays_AddRect(o, x, y, fill, OVERLAY_GREEN);
        Overlays_AddRect(o, x + fill, y, span - fill, OVERLAY_RED);
        return RS_HEALTHBAR_FALLBACK_HEIGHT + 2;
    }
    x -= padding;
    item = (struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                                         .x = x,
                                         .y = a->above_head.y - (lift + back->height),
                                         .scene_id = a->bar.back.id,
                                         .trans = calculate_bar_transparency(&a->bar) };
    add_item(o, item);
    /* The full one over it, cut where it ends. */
    item.scene_id = a->bar.front.id;
    item.clip_x = x;
    item.clip_y = item.y;
    item.clip_w = padding + fill + (fill == span ? padding : 0);
    item.clip_h = front->height;
    if( item.clip_w > 0 )
        add_item(o, item);
    return back->height + 2;
}

/* ---- damage ---- */

static void
add_hitsplats(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    static int const right[OVERLAY_HITS] = { 0, 0, -15, 15 };
    static int const up[OVERLAY_HITS] = { 0, 20, 10, 10 };
    struct OverlayFont const* const font = &o->settings->small;

    for( int i = 0; i < OVERLAY_HITS; i++ )
    {
        struct ToriDraw_Sprite const* const art = a->hits[i].sprite.art;
        int const y = a->middle.y - up[i];
        char text[16];
        int text_width;
        int width;
        int left;

        if( !a->hits[i].is_set )
            continue;
        snprintf(text, sizeof(text), "%d", a->hits[i].damage);
        text_width = font->font ? ToriDraw2D_MeasureString(font->font, text) : 0;
        /* The number is in the middle of what is painted, which stands in a wider buffer. */
        width = art ? art->trim_width : text_width;
        left = a->middle.x + right[i] - ((2 + width) >> 1) + 2;
        if( art )
            Overlays_AddSprite(
                o, left - art->crop_x - art->trim_x, y - HALF_ICON, &a->hits[i].sprite);
        if( font->font )
            Overlays_AddShadowedText(
                o,
                left + (width - text_width) / 2 + text_width / 2,
                y + 3 + a->hits[i].text_offset_y,
                font,
                text);
    }
}

/* ---- icons ---- */

/* An npc's: each place is as high as the view's top is far, over the last (the reference). */
static void
add_npc_icons(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int const top = o->settings->view_y;

    for( int i = 0; i < a->icon_count; i++ )
    {
        struct ToriDraw_Sprite const* const art = a->icons[i].art;

        if( art )
            Overlays_AddSprite(
                o,
                a->above_head.x - (art->trim_width >> 1),
                a->above_head.y - top + (top - art->trim_height - 2) * (i + 1) - art->trim_height -
                    4,
                &a->icons[i]);
    }
}

/* ---- all of one ---- */

void
Overlays_AddSpeech(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    struct OverlayFont const* const font = &o->settings->bold;
    struct UITreeEntityOverlay item;

    if( !a->speech || !font->font || !a->head.is_visible )
        return;
    item = make_text_item(a->head.x, a->head.y + 1, font, BLACK, a->speech);
    append_item(&o->speech, &o->speech_item_count, &o->speech_capacity, &item);
    item = make_text_item(a->head.x, a->head.y, font, a->speech_colour, a->speech);
    append_item(&o->speech, &o->speech_item_count, &o->speech_capacity, &item);
}

int
Overlays_AddActor(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int lift = FIRST_LIFT;

    assert(o);
    assert(o->settings);
    assert(a);
    if( a->speech )
        lift += SPEECH_LIFT;
    if( a->bar.type && a->above_head.is_visible )
        lift += add_health_bar(o, a, lift);
    if( lift == FIRST_LIFT )
        lift = NO_BAR_LIFT;
    if( !a->is_hidden_staff && a->middle.is_visible )
        add_hitsplats(o, a);
    Overlays_AddSpeech(o, a);
    if( !a->is_player && a->above_head.is_visible )
        add_npc_icons(o, a);
    if( !a->is_player || a->is_hidden_staff )
        return lift;
    if( a->name )
    {
        lift += 4;
        if( o->settings->names.font && a->name[0] && a->above_head.is_visible )
            Overlays_AddShadowedText(
                o, a->above_head.x, a->above_head.y - lift, &o->settings->names, a->name);
        lift += 18;
    }
    for( int i = 0; i < a->icon_count; i++ )
    {
        lift += ICON_STEP;
        if( a->icons[i].id && a->above_head.is_visible )
            Overlays_AddSprite(
                o, a->above_head.x - HALF_ICON, a->above_head.y - lift, &a->icons[i]);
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
    if( at->is_visible )
        Overlays_AddSprite(o, at->x - HALF_ICON, at->y - lift, arrow);
}

void
Overlays_BeginFrame(
    struct Overlays* o,
    struct OverlaysSettings const* look)
{
    assert(o);
    assert(o->items);
    assert(look);
    o->count = 0;
    o->speech_item_count = 0;
    o->settings = look;
}

void
Overlays_EndFrame(struct Overlays* o)
{
    assert(o);
    Overlays_PlaceSpeech2004(o);
    for( int i = 0; i < o->speech_item_count; i++ )
        append_item(&o->items, &o->count, &o->cap, &o->speech[i]);
    o->settings = NULL;
}

void
Overlays_AddOnTop(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item)
{
    assert(o);
    assert(item);
    add_item(o, *item);
}

void
Overlays_AddPluginItem(
    struct Overlays* o,
    struct UITreeEntityOverlay const* item)
{
    assert(o);
    assert(item);
    add_item(o, *item);
}
