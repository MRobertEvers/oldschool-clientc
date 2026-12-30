#include "ui/torirs_chrome_items.h"

#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_shell.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct ChromeItem
{
    int id;
    struct ToriRSChromeItemDef def;
    char title[TORIRS_CHROME_RAIL_TITLE_MAX];
    char icon[2];
    int on;
    int hidden;
    int attention;
    uint32_t view_revision;
};

struct ToriRSChromeItems
{
    struct ChromeItem list[TORIRS_CHROME_RAIL_ITEM_MAX];
    int count;
    int last_id;
    uint32_t revision;
    /** One counter for every view, so two never have the same one. */
    uint32_t last_view_revision;
    int shown;
    int building;
};

static int
items_index(
    struct ToriRSChromeItems const* items,
    int item)
{
    assert(items);
    for( int i = 0; i < items->count; i++ )
        if( items->list[i].id == item )
            return i;
    return -1;
}

static struct ChromeItem*
items_get(
    struct ToriRSChromeItems* items,
    int item)
{
    int const at = items_index(items, item);

    assert(at >= 0);
    return &items->list[at];
}

struct ToriRSChromeItems*
ToriRSChromeItems_New(void)
{
    struct ToriRSChromeItems* const items = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*items));

    assert(items);
    items->revision = 1;
    return items;
}

void
ToriRSChromeItems_Free(struct ToriRSChromeItems* items)
{
    if( items )
        ToriMem_Free(ToriMem_Ui(), items);
}

int
ToriRSChromeItems_Add(
    struct ToriRSChromeItems* items,
    struct ToriRSChromeItemDef const* def)
{
    struct ChromeItem* item;

    assert(items);
    assert(!items->building);
    assert(def);
    assert(def->title);
    assert(def->icon);
    assert(def->icon[0]);
    assert(def->kind >= TORIRS_CHROME_ITEM_BUTTON);
    assert(def->kind <= TORIRS_CHROME_ITEM_VIEW);
    if( def->kind == TORIRS_CHROME_ITEM_VIEW )
        assert(def->build);
    else
        assert(def->pressed);
    assert(items->count < TORIRS_CHROME_RAIL_ITEM_MAX);
    item = &items->list[items->count++];
    memset(item, 0, sizeof(*item));
    item->id = ++items->last_id;
    item->def = *def;
    snprintf(item->title, sizeof(item->title), "%s", def->title);
    item->icon[0] = def->icon[0];
    item->view_revision = ++items->last_view_revision;
    items->revision++;
    return item->id;
}

void
ToriRSChromeItems_Remove(
    struct ToriRSChromeItems* items,
    int item)
{
    int const at = items_index(items, item);

    assert(at >= 0);
    assert(!items->building);
    items->count--;
    memmove(
        &items->list[at],
        &items->list[at + 1],
        (size_t)(items->count - at) * sizeof(items->list[0]));
    if( items->shown == item )
        items->shown = 0;
    items->revision++;
}

static void
items_set(
    struct ToriRSChromeItems* items,
    int* field,
    int value)
{
    assert(!items->building);
    value = value != 0;
    if( *field == value )
        return;
    *field = value;
    items->revision++;
}

void
ToriRSChromeItems_SetOn(
    struct ToriRSChromeItems* items,
    int item,
    int on)
{
    struct ChromeItem* const it = items_get(items, item);

    assert(it->def.kind == TORIRS_CHROME_ITEM_TOGGLE);
    items_set(items, &it->on, on);
}

void
ToriRSChromeItems_SetHidden(
    struct ToriRSChromeItems* items,
    int item,
    int hidden)
{
    items_set(items, &items_get(items, item)->hidden, hidden);
}

void
ToriRSChromeItems_SetAttention(
    struct ToriRSChromeItems* items,
    int item,
    int attention)
{
    items_set(items, &items_get(items, item)->attention, attention);
}

void
ToriRSChromeItems_Changed(
    struct ToriRSChromeItems* items,
    int item)
{
    struct ChromeItem* const it = items_get(items, item);

    assert(it->def.kind == TORIRS_CHROME_ITEM_VIEW);
    /* Its page would be built again on every frame. */
    assert(!items->building);
    it->view_revision = ++items->last_view_revision;
}

int
ToriRSChromeItemPage_Control(
    struct ToriRSChromeItemPage* page,
    int control,
    int widget)
{
    assert(page);
    assert(page->track);
    page->track(page->owner, widget, control);
    return widget;
}

uint32_t
ToriRSChromeItems_Revision(struct ToriRSChromeItems const* items)
{
    assert(items);
    return items->revision;
}

void
ToriRSChromeItems_Snapshot(
    struct ToriRSChromeItems const* items,
    struct ToriRSChromeRailSnapshot* snapshot)
{
    assert(items);
    assert(snapshot);
    snapshot->items_revision = items->revision;
    for( int i = 0; i < items->count; i++ )
    {
        struct ChromeItem const* const item = &items->list[i];

        if( !item->hidden )
            ToriRSChromeRailSnapshot_AddItem(
                snapshot,
                item->id,
                item->title,
                item->icon,
                item->def.kind != TORIRS_CHROME_ITEM_VIEW,
                item->on,
                item->attention);
    }
}

int
ToriRSChromeItems_IsView(
    struct ToriRSChromeItems const* items,
    int item)
{
    int const at = items_index(items, item);

    return at >= 0 && items->list[at].def.kind == TORIRS_CHROME_ITEM_VIEW &&
           !items->list[at].hidden;
}

char const*
ToriRSChromeItems_ViewTitle(
    struct ToriRSChromeItems const* items,
    int item)
{
    assert(ToriRSChromeItems_IsView(items, item));
    return items->list[items_index(items, item)].title;
}

uint32_t
ToriRSChromeItems_ViewRevision(
    struct ToriRSChromeItems const* items,
    int item)
{
    assert(ToriRSChromeItems_IsView(items, item));
    return items->list[items_index(items, item)].view_revision;
}

void
ToriRSChromeItems_Press(
    struct ToriRSChromeItems* items,
    int item)
{
    int const at = items_index(items, item);

    if( at < 0 || items->list[at].hidden || !items->list[at].def.pressed )
        return;
    items->list[at].def.pressed(items->list[at].def.user, item);
}

void
ToriRSChromeItems_Build(
    struct ToriRSChromeItems* items,
    int item,
    struct ToriRSChromeItemPage* page)
{
    struct ToriRSChromeItemDef const* const def = &items_get(items, item)->def;

    assert(page);
    assert(def->build);
    items->building = 1;
    def->build(def->user, page);
    items->building = 0;
}

void
ToriRSChromeItems_Event(
    struct ToriRSChromeItems* items,
    struct ToriRSChromeItemEvent const* event)
{
    int at;

    assert(event);
    at = items_index(items, event->item);
    if( at >= 0 && items->list[at].def.event )
        items->list[at].def.event(items->list[at].def.user, event);
}

void
ToriRSChromeItems_Show(
    struct ToriRSChromeItems* items,
    int item)
{
    int before;
    int at;

    assert(items);
    before = items->shown;
    if( before == item )
        return;
    /* First, so that a callback which opens or closes a page is not told twice. */
    items->shown = item;
    at = items_index(items, before);
    if( at >= 0 && items->list[at].def.shown )
        items->list[at].def.shown(items->list[at].def.user, before, 0);
    at = items_index(items, item);
    if( at >= 0 && items->shown == item && items->list[at].def.shown )
        items->list[at].def.shown(items->list[at].def.user, item, 1);
}
