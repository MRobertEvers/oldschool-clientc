#include "ui/torirs_chrome_link.h"

#include <assert.h>
#include <string.h>

static struct ToriRSChromeLinkSurface*
link_find(struct ToriRSChromeLink* link, uint32_t id)
{
    for( int i = 0; i < link->surface_count; i++ )
        if( link->surfaces[i].want.id == id )
            return &link->surfaces[i];
    return NULL;
}

static uint64_t
link_hash(int32_t const* words, int count)
{
    uint64_t hash = 14695981039346656037ull;

    for( int i = 0; i < count; i++ )
        hash = (hash ^ (uint32_t)words[i]) * 1099511628211ull;
    return hash;
}

static void
link_own(struct ToriRSChromeLink* link, int message, int kind, uint32_t id)
{
    assert(link->own_count < TORIRS_CHROME_LINK_OWN_MAX);
    link->own[link->own_count].message = message;
    link->own[link->own_count].kind = kind;
    link->own[link->own_count].id = id;
    link->own_count++;
}

/** The surface under a press is gone: the press ends here. */
static void
link_press_lost(struct ToriRSChromeLink* link)
{
    if( !link->pressed )
        return;
    link_own(link, TORIRS_CHROME_REPORT_INPUT, TORIRS_CHROME_INPUT_CANCEL, link->pressed);
    link->pressed = 0;
}

static void
link_send_surfaces(struct ToriRSChromeLink* link)
{
    struct ToriRSChromeSurfaceWant wants[TORIRS_CHROME_SURFACE_MAX];
    int count = 0;

    /* Nothing is opened before the platform has said what it is. */
    if( !link->surfaces_dirty || !link->facts_known )
        return;
    for( int i = 0; i < link->surface_count; i++ )
        if( !link->surfaces[i].dead )
            wants[count++] = link->surfaces[i].want;
    link->surfaces_dirty = 0;
    link->sent++;
    link->executor.surfaces(link->executor.user, wants, count);
}

void
ToriRSChromeLink_Open(struct ToriRSChromeLink* link, struct ToriRSChromeExecutor const* executor)
{
    assert(link);
    assert(executor);
    assert(executor->surfaces);
    assert(executor->picture);
    assert(executor->image);
    assert(executor->edit);
    assert(executor->ask);
    assert(executor->take);
    assert(executor->close);
    memset(link, 0, sizeof(*link));
    link->executor = *executor;
    link->live = 1;
}

void
ToriRSChromeLink_Close(struct ToriRSChromeLink* link)
{
    if( !link || !link->live )
        return;
    link->executor.close(link->executor.user);
    memset(link, 0, sizeof(*link));
}

struct ToriRSChromeFacts const*
ToriRSChromeLink_Facts(struct ToriRSChromeLink const* link)
{
    assert(link);
    return link->facts_known ? &link->facts : NULL;
}

uint32_t
ToriRSChromeLink_NewSurface(struct ToriRSChromeLink* link)
{
    assert(link);
    return ++link->next_surface;
}

void
ToriRSChromeLink_SetSurfaces(
    struct ToriRSChromeLink* link, struct ToriRSChromeSurfaceWant const* wants, int count)
{
    struct ToriRSChromeLinkSurface next[TORIRS_CHROME_SURFACE_MAX];
    int moved;

    assert(link);
    assert(link->live);
    assert(count >= 0);
    assert(count <= TORIRS_CHROME_SURFACE_MAX);
    if( count > 0 )
        assert(wants);
    moved = count != link->surface_count;
    memset(next, 0, sizeof(next));
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSChromeLinkSurface const* had = link_find(link, wants[i].id);

        assert(wants[i].id > 0);
        assert(wants[i].id <= link->next_surface);
        assert(wants[i].role >= 0);
        assert(wants[i].role < TORIRS_CHROME_ROLE_COUNT);
        for( int j = 0; j < i; j++ )
            assert(wants[j].id != wants[i].id);
        if( had )
            next[i] = *had;
        if( memcmp(&next[i].want, &wants[i], sizeof(wants[i])) != 0 )
            moved = 1;
        next[i].want = wants[i];
    }
    if( !moved )
    {
        /* The same surfaces, perhaps named in another order. */
        link_send_surfaces(link);
        return;
    }
    memcpy(link->surfaces, next, sizeof(next));
    link->surface_count = count;
    link->surfaces_dirty = 1;
    if( link->pressed && !link_find(link, link->pressed) )
        link_press_lost(link);
    link_send_surfaces(link);
}

int
ToriRSChromeLink_SurfaceSize(
    struct ToriRSChromeLink const* link, uint32_t surface, int* out_w, int* out_h)
{
    struct ToriRSChromeLinkSurface const* s;

    assert(link);
    assert(out_w);
    assert(out_h);
    s = link_find((struct ToriRSChromeLink*)link, surface);
    if( !s || !s->open )
        return 0;
    *out_w = s->w;
    *out_h = s->h;
    return 1;
}

int
ToriRSChromeLink_NeedsPicture(struct ToriRSChromeLink const* link, uint32_t surface)
{
    struct ToriRSChromeLinkSurface const* s;

    assert(link);
    s = link_find((struct ToriRSChromeLink*)link, surface);
    return s && s->open && !s->painted;
}

int
ToriRSChromeLink_SetPicture(
    struct ToriRSChromeLink* link, uint32_t surface, struct ToriRSChromePaint const* paint)
{
    struct ToriRSChromeLinkSurface* s;
    struct ToriRSChromePicture picture;
    uint64_t hash;

    assert(link);
    assert(paint);
    s = link_find(link, surface);
    if( !s || !s->open )
        return 0;
    hash = link_hash(paint->words, paint->count);
    if( s->painted && s->painted_count == paint->count && s->painted_hash == hash )
        return 0;
    s->painted = 1;
    s->painted_count = paint->count;
    s->painted_hash = hash;
    picture.surface = surface;
    picture.w = s->w;
    picture.h = s->h;
    picture.words = paint->words;
    picture.count = paint->count;
    link->sent++;
    link->executor.picture(link->executor.user, &picture);
    return 1;
}

void
ToriRSChromeLink_SetImage(struct ToriRSChromeLink* link, struct ToriRSChromeImage const* image)
{
    assert(link);
    assert(link->live);
    assert(image);
    assert(image->id != 0);
    assert(image->w > 0);
    assert(image->h > 0);
    assert(image->argb);
    link->sent++;
    link->executor.image(link->executor.user, image);
}

void
ToriRSChromeLink_SetEdit(struct ToriRSChromeLink* link, struct ToriRSChromeEdit const* edit)
{
    assert(link);
    assert(link->live);
    assert(edit);
    if( link->edit_sent && memcmp(&link->edit, edit, sizeof(*edit)) == 0 )
        return;
    /* No field, and none was ever said: nothing to take back. */
    if( !link->edit_sent && edit->surface == 0 )
        return;
    link->edit = *edit;
    link->edit_sent = 1;
    link->sent++;
    link->executor.edit(link->executor.user, edit);
}

uint32_t
ToriRSChromeLink_Ask(struct ToriRSChromeLink* link, int kind, char const* text)
{
    struct ToriRSChromeAsk ask;

    assert(link);
    assert(link->live);
    assert(text);
    assert(strlen(text) < sizeof(ask.text));
    for( int i = 0; i < TORIRS_CHROME_LINK_ASK_MAX; i++ )
    {
        if( link->asks[i] )
            continue;
        memset(&ask, 0, sizeof(ask));
        ask.id = ++link->next_ask;
        ask.kind = kind;
        strcpy(ask.text, text);
        link->asks[i] = ask.id;
        link->sent++;
        link->executor.ask(link->executor.user, &ask);
        return ask.id;
    }
    return 0;
}

static void
link_restart(struct ToriRSChromeLink* link)
{
    link_press_lost(link);
    for( int i = 0; i < TORIRS_CHROME_LINK_ASK_MAX; i++ )
    {
        if( !link->asks[i] )
            continue;
        link_own(
            link, TORIRS_CHROME_REPORT_ANSWER, TORIRS_CHROME_ANSWER_CANCELLED, link->asks[i]);
        link->asks[i] = 0;
    }
    for( int i = 0; i < link->surface_count; i++ )
    {
        link->surfaces[i].open = 0;
        link->surfaces[i].painted = 0;
    }
    link->surfaces_dirty = 1;
    link_send_surfaces(link);
    if( link->edit_sent && link->edit.surface )
    {
        link->sent++;
        link->executor.edit(link->executor.user, &link->edit);
    }
}

/** @return 1 when the event is for the caller. */
static int
link_surface_event(struct ToriRSChromeLink* link, struct ToriRSChromeReport const* event)
{
    struct ToriRSChromeLinkSurface* s = link_find(link, event->id);

    if( !s || s->dead )
        return 0;
    switch( event->message )
    {
    case TORIRS_CHROME_REPORT_SURFACE_OPENED:
    case TORIRS_CHROME_REPORT_SURFACE_RESIZED:
        assert(event->w > 0);
        assert(event->h > 0);
        if( s->open && s->w == event->w && s->h == event->h )
            return 0;
        s->open = 1;
        s->w = event->w;
        s->h = event->h;
        s->painted = 0;
        return 1;
    default:
        s->open = 0;
        s->dead = 1;
        if( link->pressed == event->id )
            link_press_lost(link);
        return 1;
    }
}

static int
link_input_event(struct ToriRSChromeLink* link, struct ToriRSChromeReport const* event)
{
    struct ToriRSChromeLinkSurface const* s = link_find(link, event->id);

    if( !s || !s->open )
        return 0;
    /* Only the main button is a press; a secondary one is a click. */
    if( event->button != 0 )
        return 1;
    switch( event->kind )
    {
    case TORIRS_CHROME_INPUT_DOWN:
        /* A press whose release never came. */
        link_press_lost(link);
        link->pressed = event->id;
        return 1;
    case TORIRS_CHROME_INPUT_UP:
    case TORIRS_CHROME_INPUT_CANCEL:
        if( link->pressed != event->id )
            return 0;
        link->pressed = 0;
        return 1;
    default:
        return 1;
    }
}

static int
link_answer_event(struct ToriRSChromeLink* link, struct ToriRSChromeReport const* event)
{
    for( int i = 0; i < TORIRS_CHROME_LINK_ASK_MAX; i++ )
    {
        if( event->id == 0 || link->asks[i] != event->id )
            continue;
        link->asks[i] = 0;
        return 1;
    }
    return 0;
}

static int
link_take_own(struct ToriRSChromeLink* link, struct ToriRSChromeReport* out)
{
    if( link->own_count == 0 )
        return 0;
    memset(out, 0, sizeof(*out));
    out->message = link->own[0].message;
    out->kind = link->own[0].kind;
    out->id = link->own[0].id;
    link->own_count--;
    memmove(link->own, link->own + 1, (size_t)link->own_count * sizeof(link->own[0]));
    return 1;
}

int
ToriRSChromeLink_Next(struct ToriRSChromeLink* link, struct ToriRSChromeReport* out)
{
    assert(link);
    assert(link->live);
    assert(out);
    if( link_take_own(link, out) )
        return 1;
    if( link->held_full )
    {
        *out = link->held;
        link->held_full = 0;
        return 1;
    }
    while( link->executor.take(link->executor.user, out) )
    {
        int wanted = 0;

        switch( out->message )
        {
        case TORIRS_CHROME_REPORT_FACTS:
            assert(out->facts.window_w > 0);
            assert(out->facts.window_h > 0);
            assert(out->facts.dp_milli > 0);
            wanted = !link->facts_known ||
                     memcmp(&link->facts, &out->facts, sizeof(out->facts)) != 0;
            link->facts = out->facts;
            link->facts_known = 1;
            link_send_surfaces(link);
            break;
        case TORIRS_CHROME_REPORT_SURFACE_OPENED:
        case TORIRS_CHROME_REPORT_SURFACE_RESIZED:
        case TORIRS_CHROME_REPORT_SURFACE_CLOSED:
        case TORIRS_CHROME_REPORT_SURFACE_REFUSED:
            wanted = link_surface_event(link, out);
            break;
        case TORIRS_CHROME_REPORT_INPUT:
            wanted = link_input_event(link, out);
            break;
        case TORIRS_CHROME_REPORT_ANSWER:
            wanted = link_answer_event(link, out);
            break;
        case TORIRS_CHROME_REPORT_RESTART:
            link_restart(link);
            wanted = 1;
            break;
        default:
            assert(0 && "an executor sent a message that does not exist");
            break;
        }
        /* What the link says itself comes before what caused it: the press
         * ends, then the surface it was on is gone. */
        if( wanted && link->own_count > 0 )
        {
            link->held = *out;
            link->held_full = 1;
            return link_take_own(link, out);
        }
        if( wanted )
            return 1;
    }
    return 0;
}
