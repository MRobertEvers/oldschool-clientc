#ifndef SRC_UI_TORIRS_CHROME_LINK_H
#define SRC_UI_TORIRS_CHROME_LINK_H

/*
 * C's end of the chrome protocol (torirs_chrome_protocol.h).
 *
 * It keeps the protocol's promises so that neither the chrome nor an executor
 * has to: nothing is sent when nothing moved, a picture goes only to a surface
 * that is open and at the size it was painted for, a message about an id
 * nobody wants is dropped, every press ends (a release or a CANCEL), every ask
 * ends, and after a RESTART everything is said again.
 *
 * Used from the client's thread. It starts no thread and never waits.
 */

#include "ui/torirs_chrome_picture.h"
#include "ui/torirs_chrome_protocol.h"

#define TORIRS_CHROME_LINK_ASK_MAX 8
/** Events the link makes itself: a cancel, and one end per ask. */
#define TORIRS_CHROME_LINK_OWN_MAX (TORIRS_CHROME_LINK_ASK_MAX + 2)

struct ToriRSChromeLinkSurface
{
    struct ToriRSChromeSurfaceWant want;
    int open;
    /** Closed by the person or refused: never sent again. */
    int dead;
    int w;
    int h;
    /** What was last painted there; `painted` 0 asks for a picture. */
    int painted;
    int painted_count;
    uint64_t painted_hash;
};

struct ToriRSChromeLinkOwn
{
    int message;
    int kind;
    uint32_t id;
};

struct ToriRSChromeLink
{
    struct ToriRSChromeExecutor executor;
    int live;
    int facts_known;
    struct ToriRSChromeFacts facts;
    struct ToriRSChromeLinkSurface surfaces[TORIRS_CHROME_SURFACE_MAX];
    int surface_count;
    /** The list has moved since it was last sent. */
    int surfaces_dirty;
    uint32_t next_surface;
    /** The surface a press began on, 0 for none. */
    uint32_t pressed;
    uint32_t asks[TORIRS_CHROME_LINK_ASK_MAX];
    uint32_t next_ask;
    int edit_sent;
    struct ToriRSChromeEdit edit;
    struct ToriRSChromeLinkOwn own[TORIRS_CHROME_LINK_OWN_MAX];
    int own_count;
    /** The event that caused them, given out after them. */
    struct ToriRSChromeReport held;
    int held_full;
    /** Messages sent, for tests and for counting what a still frame costs. */
    uint32_t sent;
};

void
ToriRSChromeLink_Open(struct ToriRSChromeLink* link, struct ToriRSChromeExecutor const* executor);

/** Ends the executor. Accepts a link never opened. */
void
ToriRSChromeLink_Close(struct ToriRSChromeLink* link);

/** The platform as last told, or NULL before the first word from it. */
struct ToriRSChromeFacts const*
ToriRSChromeLink_Facts(struct ToriRSChromeLink const* link);

/** An id for a surface that has never existed. */
uint32_t
ToriRSChromeLink_NewSurface(struct ToriRSChromeLink* link);

/**
 * Every surface wanted from now on. Ones left out are closed. One whose id has
 * died is skipped, so a caller may be a frame behind.
 */
void
ToriRSChromeLink_SetSurfaces(
    struct ToriRSChromeLink* link, struct ToriRSChromeSurfaceWant const* wants, int count);

/** @return 1 and the size when the surface is on the screen. */
int
ToriRSChromeLink_SurfaceSize(
    struct ToriRSChromeLink const* link, uint32_t surface, int* out_w, int* out_h);

/** Is the surface open and without a picture of its present size? */
int
ToriRSChromeLink_NeedsPicture(struct ToriRSChromeLink const* link, uint32_t surface);

/** @return 1 when it was sent: the surface is open and the picture differs
 *  from the one it shows. */
int
ToriRSChromeLink_SetPicture(
    struct ToriRSChromeLink* link, uint32_t surface, struct ToriRSChromePaint const* paint);

/** Send it before the first picture that names it, and again after RESTART. */
void
ToriRSChromeLink_SetImage(struct ToriRSChromeLink* link, struct ToriRSChromeImage const* image);

/** The active field; `surface` 0 for none. */
void
ToriRSChromeLink_SetEdit(struct ToriRSChromeLink* link, struct ToriRSChromeEdit const* edit);

/** @return the ask's id, or 0 when too many are open. */
uint32_t
ToriRSChromeLink_Ask(struct ToriRSChromeLink* link, int kind, char const* text);

/** The next event worth acting on. @return 0 when there is none. */
int
ToriRSChromeLink_Next(struct ToriRSChromeLink* link, struct ToriRSChromeReport* out);

#endif
