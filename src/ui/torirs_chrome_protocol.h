#ifndef SRC_UI_TORIRS_CHROME_PROTOCOL_H
#define SRC_UI_TORIRS_CHROME_PROTOCOL_H

/*
 * The chrome protocol: what torirs_chrome says to a platform's executor, and
 * what the executor says back. docs/CHROME_PROTOCOL.md is the design.
 *
 * C owns everything with a state (widgets, layout, scroll, focus, hit tests).
 * An executor opens native surfaces and paints them. It keeps no copy of a
 * widget, because that copy drifting from the model was every bug the native
 * executors had.
 *
 * WHOLE, NEVER A CHANGE. A surface list replaces the last surface list, a
 * picture replaces the last picture of that surface. IDS ARE NEVER REUSED.
 * NOBODY WAITS: no call here returns an answer. ONE UNIT, device pixels.
 *
 * Types only, and flat ones: every message can be copied to another thread,
 * another process or a recording as it is.
 */

#include <stdint.h>

/** Surfaces C may want at one time. */
#define TORIRS_CHROME_SURFACE_MAX 16
#define TORIRS_CHROME_SURFACE_TITLE_MAX 64
/** Bytes of a text an event or an EDIT carries, terminator included. */
#define TORIRS_CHROME_REPORT_TEXT_MAX 2048

/* ---- surfaces ------------------------------------------------------------ */

/** What a surface is FOR. The executor picks the native object. */
enum ToriRSChromeRole
{
    /** The icon column. */
    TORIRS_CHROME_ROLE_RAIL = 0,
    /** The open plugin page: a dock on a desk, a sheet on a phone. */
    TORIRS_CHROME_ROLE_PAGE,
    /** The draggable tab that opens the chrome on a phone. */
    TORIRS_CHROME_ROLE_HANDLE,
    /** A pinned card over the game. */
    TORIRS_CHROME_ROLE_CARD,
    /** A page in a window of its own. */
    TORIRS_CHROME_ROLE_WINDOW,
    /** A page that takes the whole screen; nobody plays behind it. */
    TORIRS_CHROME_ROLE_SCREEN,
    TORIRS_CHROME_ROLE_COUNT
};

/** One surface C wants to exist. */
struct ToriRSChromeSurfaceWant
{
    /** From ToriRSChromeLink_NewSurface. Never 0, never used twice. */
    uint32_t id;
    /** enum ToriRSChromeRole. */
    int32_t role;
    /** In the client's window. For WINDOW x and y are a hint. */
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
    /** Higher is nearer the person. */
    int32_t z;
    /** A window's title, and what a screen reader calls the surface. The
     *  bytes after its end are 0. */
    char title[TORIRS_CHROME_SURFACE_TITLE_MAX];
};

/* ---- pictures ------------------------------------------------------------ */

/*
 * A picture is an array of int32 words. Each command is a header,
 * `op | words_after << 8`, then its words; an executor steps over an op it
 * does not know. Built and checked by torirs_chrome_picture.h.
 */
enum ToriRSChromeOp
{
    /** x y w h: replaces the clip. It does not nest. */
    TORIRS_CHROME_OP_CLIP = 1,
    /** x y w h radius argb */
    TORIRS_CHROME_OP_FILL,
    /** x y w h radius width argb: drawn inside the box. */
    TORIRS_CHROME_OP_STROKE,
    /** x0 y0 x1 y1 width argb */
    TORIRS_CHROME_OP_LINE,
    /** face size x baseline argb, then a word per glyph:
     *  byte | x_offset << 8, the offset from x in pixels. */
    TORIRS_CHROME_OP_TEXT,
    /** x y w h image alpha */
    TORIRS_CHROME_OP_IMAGE,
    TORIRS_CHROME_OP_END
};

#define TORIRS_CHROME_OP_CLIP_WORDS 4
#define TORIRS_CHROME_OP_FILL_WORDS 6
#define TORIRS_CHROME_OP_STROKE_WORDS 7
#define TORIRS_CHROME_OP_LINE_WORDS 6
/** Before the glyphs. */
#define TORIRS_CHROME_OP_TEXT_WORDS 5
#define TORIRS_CHROME_OP_IMAGE_WORDS 6

/** TEXT's face is an enum ToriRSChromeFontSlot; torirs_chrome_faces.h has its
 *  file. Its size is the em in 1/64 of a pixel. */
#define TORIRS_CHROME_TEXT_SIZE_ONE 64

struct ToriRSChromePicture
{
    uint32_t surface;
    /** The size it was painted for. */
    int32_t w;
    int32_t h;
    int32_t const* words;
    int32_t count;
};

/** Pixels a picture names. ARGB, not premultiplied, w * h of them. */
struct ToriRSChromeImage
{
    uint32_t id;
    int32_t w;
    int32_t h;
    uint32_t const* argb;
};

/* ---- facts --------------------------------------------------------------- */

enum ToriRSChromeCutout
{
    TORIRS_CHROME_CUTOUT_NONE = 0,
    TORIRS_CHROME_CUTOUT_LEFT,
    TORIRS_CHROME_CUTOUT_RIGHT,
    TORIRS_CHROME_CUTOUT_TOP,
    /** There is one, and this platform cannot say where. */
    TORIRS_CHROME_CUTOUT_UNKNOWN
};

/** What the platform is, now. Sent whole whenever any of it changes. */
struct ToriRSChromeFacts
{
    int32_t window_w;
    int32_t window_h;
    /** Device pixels per 1000 dp. */
    int32_t dp_milli;
    int32_t safe_left;
    int32_t safe_top;
    int32_t safe_right;
    int32_t safe_bottom;
    /** enum ToriRSChromeCutout. */
    int32_t cutout;
    /** Pixels of the window's bottom the soft keyboard covers. */
    int32_t keyboard_h;
    int32_t touch;
    int32_t dark;
    /** 1 << enum ToriRSChromeRole, for each role it can open. */
    uint32_t roles;
};

/* ---- asks ---------------------------------------------------------------- */

/** Only what cannot be known beforehand; the rest is a fact. */
enum ToriRSChromeAskKind
{
    TORIRS_CHROME_ASK_CLIPBOARD_READ = 1,
    /** `text`: the wanted extensions, "png,jpg". */
    TORIRS_CHROME_ASK_FILE_PICK,
    /** `text`: the suggested name. */
    TORIRS_CHROME_ASK_FILE_SAVE,
    TORIRS_CHROME_ASK_OPEN_URL
};

enum ToriRSChromeAnswerResult
{
    TORIRS_CHROME_ANSWER_OK = 0,
    TORIRS_CHROME_ANSWER_CANNOT,
    /** The person said no, the executor restarted, or the link closed. */
    TORIRS_CHROME_ANSWER_CANCELLED
};

struct ToriRSChromeAsk
{
    uint32_t id;
    /** enum ToriRSChromeAskKind. */
    int32_t kind;
    char text[TORIRS_CHROME_REPORT_TEXT_MAX];
};

/** The active text field; `surface` 0 when there is none. */
struct ToriRSChromeEdit
{
    uint32_t surface;
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
    int32_t caret;
    int32_t anchor;
    int32_t multiline;
    char text[TORIRS_CHROME_REPORT_TEXT_MAX];
};

/* ---- executor -> C ------------------------------------------------------- */

enum ToriRSChromeReportMessage
{
    TORIRS_CHROME_REPORT_FACTS = 1,
    /** The surface exists, w by h. Its picture is wanted. */
    TORIRS_CHROME_REPORT_SURFACE_OPENED,
    TORIRS_CHROME_REPORT_SURFACE_RESIZED,
    /** The person closed it. The id is dead. */
    TORIRS_CHROME_REPORT_SURFACE_CLOSED,
    /** This platform will not make it. The id is dead. */
    TORIRS_CHROME_REPORT_SURFACE_REFUSED,
    TORIRS_CHROME_REPORT_INPUT,
    TORIRS_CHROME_REPORT_ANSWER,
    /** Every surface, picture and image is lost: say it all again. */
    TORIRS_CHROME_REPORT_RESTART
};

enum ToriRSChromeInputKind
{
    TORIRS_CHROME_INPUT_MOVE = 1,
    TORIRS_CHROME_INPUT_DOWN,
    TORIRS_CHROME_INPUT_UP,
    /** The press will not be released: the system took it. */
    TORIRS_CHROME_INPUT_CANCEL,
    /** The pointer left the surface with no button down. */
    TORIRS_CHROME_INPUT_LEAVE,
    /** `amount`: pixels, down is positive. */
    TORIRS_CHROME_INPUT_SCROLL,
    /** `amount`: enum ToriRSChromeKey. */
    TORIRS_CHROME_INPUT_KEY,
    /** `text` was typed. */
    TORIRS_CHROME_INPUT_TYPED,
    /** `text` is the whole new contents of the EDIT field. */
    TORIRS_CHROME_INPUT_EDITED
};

struct ToriRSChromeReport
{
    /** enum ToriRSChromeReportMessage. */
    int32_t message;
    /** The surface, or an ANSWER's ask. */
    uint32_t id;
    /** INPUT: enum ToriRSChromeInputKind. ANSWER: the result. */
    int32_t kind;
    int32_t x;
    int32_t y;
    /** INPUT: the same point in the client's window, for a surface that moves
     *  under the finger. */
    int32_t window_x;
    int32_t window_y;
    /** SURFACE_*: the size. */
    int32_t w;
    int32_t h;
    /** 0 the main button or the finger, 1 the secondary. */
    int32_t button;
    int32_t amount;
    uint32_t time_ms;
    struct ToriRSChromeFacts facts;
    char text[TORIRS_CHROME_REPORT_TEXT_MAX];
};

/* ---- the executor -------------------------------------------------------- */

/**
 * What a platform implements. None of these may block, and none may call back
 * into the link: what an executor has to say waits for `take`.
 *
 * Everything passed in is the caller's and lives for the call only.
 */
struct ToriRSChromeExecutor
{
    void* user;
    /** Every wanted surface. Open what is missing, close what is extra, move
     *  what moved. */
    void (*surfaces)(void* user, struct ToriRSChromeSurfaceWant const* wants, int count);
    void (*picture)(void* user, struct ToriRSChromePicture const* picture);
    void (*image)(void* user, struct ToriRSChromeImage const* image);
    void (*edit)(void* user, struct ToriRSChromeEdit const* edit);
    void (*ask)(void* user, struct ToriRSChromeAsk const* ask);
    /** The next event. @return 0 when there is none. */
    int (*take)(void* user, struct ToriRSChromeReport* out);
    /** Close everything. The executor is not called again. */
    void (*close)(void* user);
};

#endif
