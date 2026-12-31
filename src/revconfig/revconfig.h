#ifndef REVCONFIG_CACHE_H
#define REVCONFIG_CACHE_H

#include "ledger/work_slice.h"

#include <stddef.h>
#include <stdint.h>

#define REVCONFIG_MENU_OPTION_SLOTS 5
#define REVCONFIG_MENU_OPTION_LEN 32
#define REVCONFIG_CHAT_OP_TEMPLATE_LEN 64
#define REVCONFIG_CHAT_PROMPT_LEN 64
/** Effects one [component:…] may advertise with repeated hotkey= lines. */
#define REVCONFIG_COMPONENT_HOTKEY_MAX 8

/* Local copies of RS button / minimenu constants so this module stays leaf. */
enum RevConfigButtonType
{
    REVCONFIG_BUTTON_TYPE_OK = 1,
    REVCONFIG_BUTTON_TYPE_TARGET = 2,
    REVCONFIG_BUTTON_TYPE_CLOSE = 3,
    REVCONFIG_BUTTON_TYPE_TOGGLE = 4,
    REVCONFIG_BUTTON_TYPE_SELECT = 5,
    REVCONFIG_BUTTON_TYPE_CONTINUE = 6,
};

enum RevConfigMiniMenuAction
{
    REVCONFIG_MINIMENU_CANCEL = 1106,
    REVCONFIG_MINIMENU_WALK = 718,
    REVCONFIG_MINIMENU_IF_BUTTON = 231,
    REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE = 435,
    REVCONFIG_MINIMENU_IF_BUTTON_SELECT = 225,
    REVCONFIG_MINIMENU_RESUME_PAUSEBUTTON = 997,
    REVCONFIG_MINIMENU_CLOSE_MODAL = 737,
    REVCONFIG_MINIMENU_INV_BUTTON1 = 582,
    REVCONFIG_MINIMENU_INV_BUTTON2 = 113,
    REVCONFIG_MINIMENU_INV_BUTTON3 = 555,
    REVCONFIG_MINIMENU_INV_BUTTON4 = 331,
    REVCONFIG_MINIMENU_INV_BUTTON5 = 354,
    REVCONFIG_MINIMENU_FRIENDLIST_ADD = 605,
    REVCONFIG_MINIMENU_IGNORELIST_ADD = 47,
    REVCONFIG_MINIMENU_FRIENDLIST_DEL = 513,
    REVCONFIG_MINIMENU_IGNORELIST_DEL = 884,
    REVCONFIG_MINIMENU_MESSAGE_PRIVATE = 902,
    REVCONFIG_MINIMENU_REPORT_ABUSE = 524,
    REVCONFIG_MINIMENU_OPHELD1 = 694,
    REVCONFIG_MINIMENU_OPHELD2 = 962,
    REVCONFIG_MINIMENU_OPHELD3 = 795,
    REVCONFIG_MINIMENU_OPHELD4 = 681,
    REVCONFIG_MINIMENU_OPHELD5 = 100,
    REVCONFIG_MINIMENU_OPHELD6 = 1328,
    /** "Use <item>" — begin held-item targeting (rev-254 OPHELDT_START). */
    REVCONFIG_MINIMENU_OPHELDT_START = 102,
    REVCONFIG_MINIMENU_OPPLAYER_TRADEREQ = 507,
    REVCONFIG_MINIMENU_OPPLAYER_DUELREQ = 957,
    REVCONFIG_MINIMENU_OPPLAYER1 = 639,
    REVCONFIG_MINIMENU_OPPLAYER2 = 499,
    REVCONFIG_MINIMENU_OPPLAYER3 = 27,
    REVCONFIG_MINIMENU_OPPLAYER4 = 387,
    REVCONFIG_MINIMENU_OPPLAYER5 = 185,
    /* Rev-254 has five player ops; the OSRS reference eight (deob field724
     * 49..51). Ids of this client's, below the +2000 deprioritise bias. */
    REVCONFIG_MINIMENU_OPPLAYER6 = 1715,
    REVCONFIG_MINIMENU_OPPLAYER7 = 1716,
    REVCONFIG_MINIMENU_OPPLAYER8 = 1717,
    /* World entity ops (rev-254 scheme; mirrors v0 minimenu_action.h). */
    REVCONFIG_MINIMENU_OPNPC1 = 242,
    REVCONFIG_MINIMENU_OPNPC2 = 209,
    REVCONFIG_MINIMENU_OPNPC3 = 309,
    REVCONFIG_MINIMENU_OPNPC4 = 852,
    REVCONFIG_MINIMENU_OPNPC5 = 793,
    REVCONFIG_MINIMENU_OPNPC6 = 1714,
    REVCONFIG_MINIMENU_OPLOC1 = 625,
    REVCONFIG_MINIMENU_OPLOC2 = 721,
    REVCONFIG_MINIMENU_OPLOC3 = 743,
    REVCONFIG_MINIMENU_OPLOC4 = 357,
    REVCONFIG_MINIMENU_OPLOC5 = 1071,
    REVCONFIG_MINIMENU_OPLOC6 = 1381,
    REVCONFIG_MINIMENU_OPOBJ1 = 139,
    REVCONFIG_MINIMENU_OPOBJ2 = 778,
    REVCONFIG_MINIMENU_OPOBJ3 = 617,
    REVCONFIG_MINIMENU_OPOBJ4 = 224,
    REVCONFIG_MINIMENU_OPOBJ5 = 662,
    REVCONFIG_MINIMENU_OPOBJ6 = 1152,
    /* "Use <held item> with <target>" (reference USEHELD_ON*). */
    REVCONFIG_MINIMENU_USEHELD_ONLOC = 810,
    REVCONFIG_MINIMENU_USEHELD_ONNPC = 829,
    REVCONFIG_MINIMENU_USEHELD_ONOBJ = 111,
    REVCONFIG_MINIMENU_USEHELD_ONPLAYER = 275,
    REVCONFIG_MINIMENU_USEHELD_ONHELD = 398,
    /* "<spell verb> <target>" — cast a selected spell/prayer on a target
     * (reference TGT_*). TGT_BUTTON arms the target mode from a spell button. */
    REVCONFIG_MINIMENU_TGT_BUTTON = 274,
    REVCONFIG_MINIMENU_TGT_LOC = 899,
    REVCONFIG_MINIMENU_TGT_NPC = 240,
    REVCONFIG_MINIMENU_TGT_OBJ = 370,
    REVCONFIG_MINIMENU_TGT_PLAYER = 131,
    REVCONFIG_MINIMENU_TGT_HELD = 563,

    /*
     * A row the CLIENT invents, in the client's own action band.
     *
     * Every id above is the reference's, and every one of them is a message to
     * a server or a cache script. This one is neither: it opens the plugin
     * window, which is this client's own furniture, and there is nothing at
     * the other end of it to send.
     *
     * The band matters as much as the number. Ids below 1000 carry the
     * reference's +2000 priority bias and get it stripped again at dispatch,
     * so a client-invented id parked among them would arrive somewhere else;
     * UITREE_MINIMENU_ACTION_CLIENT_BASE is the range that is exempt from
     * both. Restated as a literal rather than derived because this header is
     * the leaf that ui/ and game/ both build on -- the static assertion in
     * game/rs_minimenu_build.h is what holds the two in step.
     */
    REVCONFIG_MINIMENU_PLUGIN_PANEL = 500005,
    /**
     * Set one chat filter to one mode. Pick: id = the button's component id,
     * secondary = the filter, tertiary = the mode.
     *
     * A CLIENT id and not a reference one, because the reference has no such
     * row: its privacy buttons only cycle, and the menu that names a mode
     * outright is this client's answer to a frame where the left click belongs
     * to something else -- the modern layouts give it to the chatbox switch.
     */
    REVCONFIG_MINIMENU_CHAT_FILTER = 500007,
};

// Dat1 sprite cache section example:
// table=configs
// archive=media
// container=jagfile
// index=index.dat
// filename=invback.dat
// format=pix8
// atlas_index=0
//
// Dat2 sprite cache section example:
// table=sprites
// archive_id=297
// atlas_index=0

enum RevConfigFieldKind
{
    RCFIELD_NONE,
    RCFIELD_ITEMTYPE,
    RCFIELD_ITEMNAME,
    RCFIELD_ITEMDONE,
    RCFIELD_CACHE_TABLE,
    RCFIELD_CACHE_ARCHIVE,
    RCFIELD_CACHE_ARCHIVE_ID,
    RCFIELD_CACHE_CONTAINER,
    RCFIELD_CACHE_INDEX_FILENAME,
    RCFIELD_CACHE_DATA_FILENAME,
    RCFIELD_CACHE_FORMAT,
    RCFIELD_CACHE_ATLAS_INDEX,
    RCFIELD_CACHE_ATLAS_COUNT,
    RCFIELD_CACHE_TRANSFORM,
    RCFIELD_CACHE_CROP_X,
    RCFIELD_CACHE_CROP_Y,
    RCFIELD_CACHE_CROP_WIDTH,
    RCFIELD_CACHE_CROP_HEIGHT,
    RCFIELD_CACHE_FONT_NAME,
    RCFIELD_CACHE_FONT_ID,
    RCFIELD_CACHE_DEFAULTS_SLOT,
    RCFIELD_CACHE_GROUP,
    RCFIELD_CACHEREF_ID,
    RCFIELD_UICOMPONENT_TYPE,
    RCFIELD_UICOMPONENT_SPRITE,
    RCFIELD_UICOMPONENT_WIDTH,
    RCFIELD_UICOMPONENT_HEIGHT,
    RCFIELD_UICOMPONENT_ANCHOR_X,
    RCFIELD_UICOMPONENT_ANCHOR_Y,
    RCFIELD_UICOMPONENT_TABNO,
    RCFIELD_UICOMPONENT_SPRITE_ACTIVE,
    RCFIELD_UICOMPONENT_SPRITE_HOVER,
    RCFIELD_UICOMPONENT_SPRITE_ACTIVE_HOVER,
    RCFIELD_UICOMPONENT_COMPONENTNO,
    RCFIELD_UICOMPONENT_INV,
    RCFIELD_UICOMPONENT_PAINT_LEVELS,
    RCFIELD_UICOMPONENT_HOTKEY,
    RCFIELD_HOTKEY_COMPONENT,
    RCFIELD_HOTKEY_EFFECT,
    RCFIELD_UICOMPONENT_COLOR,
    RCFIELD_UICOMPONENT_FILLED,
    RCFIELD_UICOMPONENT_TILED,
    RCFIELD_UICOMPONENT_MMB_ROTATE,
    RCFIELD_UICOMPONENT_WHEEL_ZOOM,
    RCFIELD_UICOMPONENT_FONT,
    /* type=inkwell: which artwork, and which colour each outcome uses.
     * @see ui/torirs_chrome_inkwell.h. */
    RCFIELD_UICOMPONENT_INK_STYLE,
    RCFIELD_UICOMPONENT_INK_WALK_COLOR,
    RCFIELD_UICOMPONENT_INK_INTERACT_COLOR,
    RCFIELD_UICOMPONENT_CENTER,
    RCFIELD_UICOMPONENT_VALIGN,
    RCFIELD_UICOMPONENT_OVER_COLOR,
    RCFIELD_UICOMPONENT_SHADOWED,
    RCFIELD_UICOMPONENT_TEXT,
    RCFIELD_UICOMPONENT_TITLE_FIELD,
    RCFIELD_UICOMPONENT_TITLE_PREFIX,
    RCFIELD_UICOMPONENT_TITLE_CARET,
    RCFIELD_UICOMPONENT_TITLE_CARET_BLINK,
    RCFIELD_UICOMPONENT_TITLE_MASK,
    RCFIELD_UICOMPONENT_TITLE_MAXLEN,
    RCFIELD_UICOMPONENT_TITLE_CHARSET,
    RCFIELD_UICOMPONENT_TITLE_ACTION,
    RCFIELD_UICOMPONENT_TITLE_MESSAGE_INDEX,
    RCFIELD_UICOMPONENT_TITLE_PX_PER_PERCENT,
    RCFIELD_UICOMPONENT_TITLE_SONG,
    RCFIELD_UICOMPONENT_FLAME_BIAS,
    RCFIELD_UICOMPONENT_FLAME_SWAY,
    RCFIELD_UICOMPONENT_FLAME_RUN,
    RCFIELD_UICOMPONENT_FLAME_ROW,
    RCFIELD_UICOMPONENT_FLAME_BLUR,
    RCFIELD_UICOMPONENT_TEXT_BASELINE,
    RCFIELD_STRING_TEXT,
    RCFIELD_PRELOAD_KIND,
    RCFIELD_PRELOAD_ARCHIVE,
    RCFIELD_PRELOAD_ID,
    RCFIELD_PRELOAD_PERCENT,
    RCFIELD_PRELOAD_SAY,
    RCFIELD_PRELOAD_WEIGHT,
    RCFIELD_PRELOAD_RENDER,
    RCFIELD_PRELOAD_ORDER,
    RCFIELD_PRELOAD_GROUPS,
    RCFIELD_PRELOAD_FILL_SAY,
    RCFIELD_LOGIN_REPLY_SCREEN,
    RCFIELD_LOGIN_REPLY_LINE1,
    RCFIELD_LOGIN_REPLY_LINE2,
    RCFIELD_LOGIN_REPLY_LINE3,
    RCFIELD_UICOMPONENT_OPTION,
    RCFIELD_UICOMPONENT_OPTION_ACTION,
    RCFIELD_UICOMPONENT_OP0,
    RCFIELD_UICOMPONENT_OP1,
    RCFIELD_UICOMPONENT_OP2,
    RCFIELD_UICOMPONENT_OP3,
    RCFIELD_UICOMPONENT_OP4,
    RCFIELD_UICOMPONENT_OP0_ACTION,
    RCFIELD_UICOMPONENT_OP1_ACTION,
    RCFIELD_UICOMPONENT_OP2_ACTION,
    RCFIELD_UICOMPONENT_OP3_ACTION,
    RCFIELD_UICOMPONENT_OP4_ACTION,
    RCFIELD_UICOMPONENT_BUTTON_TYPE,
    RCFIELD_UICOMPONENT_CLIENT_CODE,
    RCFIELD_UICOMPONENT_CHAT_OP_REPORT_ABUSE,
    RCFIELD_UICOMPONENT_CHAT_OP_REPORT_ABUSE_ACTION,
    RCFIELD_UICOMPONENT_CHAT_OP_ADD_IGNORE,
    RCFIELD_UICOMPONENT_CHAT_OP_ADD_IGNORE_ACTION,
    RCFIELD_UICOMPONENT_CHAT_OP_ADD_FRIEND,
    RCFIELD_UICOMPONENT_CHAT_OP_ADD_FRIEND_ACTION,
    RCFIELD_UICOMPONENT_CHAT_OP_ACCEPT_TRADE,
    RCFIELD_UICOMPONENT_CHAT_OP_ACCEPT_TRADE_ACTION,
    RCFIELD_UICOMPONENT_CHAT_OP_ACCEPT_DUEL,
    RCFIELD_UICOMPONENT_CHAT_OP_ACCEPT_DUEL_ACTION,
    RCFIELD_UICOMPONENT_CHAT_PROMPT,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_FILTER,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_LABEL,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_LABEL_Y,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE_Y,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE0,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE1,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE2,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE3,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE0_COLOR,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE1_COLOR,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE2_COLOR,
    RCFIELD_UICOMPONENT_CHAT_BUTTON_MODE3_COLOR,
    RCFIELD_UICOMPONENT_SELECTED,
    RCFIELD_UICOMPONENT_SLOT,
    RCFIELD_INV_ITEM,
    RCFIELD_UILAYOUT_COMPONENT,
    RCFIELD_UILAYOUT_X,
    RCFIELD_UILAYOUT_Y,
    RCFIELD_UILAYOUT_WIDTH,
    RCFIELD_UILAYOUT_HEIGHT,
    RCFIELD_UILAYOUT_ANCHOR_X,
    RCFIELD_UILAYOUT_ANCHOR_Y,
    RCFIELD_UILAYOUT_TOP,
    RCFIELD_UILAYOUT_LEFT,
    RCFIELD_UILAYOUT_BOTTOM,
    RCFIELD_UILAYOUT_RIGHT,
    RCFIELD_UILAYOUT_DIRTY,
    RCFIELD_UILAYOUT_XALIGN,
    RCFIELD_UILAYOUT_SAFE_AREA,
    RCFIELD_UILAYOUT_SAFE_AREA_MARGIN,
    RCFIELD_UILAYOUT_PARENT,
    RCFIELD_UILAYOUT_NAME,
    RCFIELD_UILAYOUT_GROUP,
    RCFIELD_FEATURES_ERA,
    RCFIELD_FEATURES_GROUND_CLICK_NEAREST,
    RCFIELD_FEATURES_GROUND_CLICK_UNBOUNDED,
    RCFIELD_FEATURES_GROUND_CLICK_OFFMAP,
    RCFIELD_FEATURES_MOVER,
    RCFIELD_FEATURES_PAINTER_DRAW_DISTANCE,
    RCFIELD_FEATURES_IDLE_LOGOUT_CYCLES,
    RCFIELD_FEATURES_CLIENTTYPE,
    RCFIELD_FEATURES_ON_MOBILE,
    RCFIELD_FEATURES_INV_COMPONENT_MIRROR,
    RCFIELD_FEATURES_REBUILD_KEYS_SKIP_TUTORIAL_SQUARES,
    RCFIELD_FEATURES_MOUSEOVER_TEXT,
    RCFIELD_FEATURES_WIDE_IDS,
    RCFIELD_FEATURES_ACTOR_SPOTANIMS,
    RCFIELD_CAMERA_REST,
    RCFIELD_CAMERA_ZOOM_CLOSEST,
    RCFIELD_CAMERA_ZOOM_FURTHEST,
    RCFIELD_CAMERA_WHEEL_STEP,
    RCFIELD_CAMERA_DISTANCE_SCALE,
    RCFIELD_CAMERA_VIEWPORT_ZOOM,
    RCFIELD_CAMERA_PITCH_DISTANCE,
    RCFIELD_CAMERA_PITCH_FLATTEST,
    RCFIELD_CAMERA_PITCH_STEEPEST,
    RCFIELD_CAMERA_CONTROLS,
    RCFIELD_FRAME_CAP_FPS,
    RCFIELD_FRAME_CAP_SOURCE,
    RCFIELD_FRAME_CANVAS_W,
    RCFIELD_FRAME_CANVAS_H,
    RCFIELD_FRAME_WORK_SLICE_FPS,
    RCFIELD_FRAME_WORK_SLICE_LOADING_BAR,
    RCFIELD_FRAME_WORK_SLICE_FREE_PERCENT,
    RCFIELD_FRAME_WORK_SLICE_NEAR_MS,
    RCFIELD_MEMORY_HEAP_MB,
    RCFIELD_MEMORY_HEAP_MB_WEBGL1,
    RCFIELD_MEMORY_HEAP_MB_MIN,
    RCFIELD_MEMORY_WORKER_HEAP_MB,
    RCFIELD_MEMORY_ARCHIVE_RESIDENT_MB,
    RCFIELD_MEMORY_WORLD_AHEAD_MB,
    RCFIELD_MEMORY_CHROME_WIDGETS,
    RCFIELD_MEMORY_CHROME_PRIMS,
    RCFIELD_MEMORY_CACHE_MODELS,
    RCFIELD_MEMORY_CACHE_SPRITES,
    RCFIELD_MEMORY_CACHE_MAP_SQUARES,
    RCFIELD_MEMORY_CACHE_LOCS,
    RCFIELD_MEMORY_CACHE_SKELETAL_MB,
    RCFIELD_MEMORY_CACHE_NPC_BODIES_KB,
    RCFIELD_MEMORY_LOWMEM,
    RCFIELD_MEMORY_DEBUG,
    RCFIELD_MEMORY_DEBUG_WIDGETS,
    RCFIELD_MEMORY_DEBUG_PRIMS,
    RCFIELD_MEMORY_MODEL_SCRATCH,
    RCFIELD_MEMORY_WORKING_MAP,
    /* [lowmem] -- @see struct RevConfigLowmemItem. */
    RCFIELD_LOWMEM_TEXTURE_SIZE,
    RCFIELD_LOWMEM_TEXTURE_ANIM,
    RCFIELD_LOWMEM_GROUND_UNTEXTURED,
    RCFIELD_LOWMEM_GROUND_COLOUR,
    RCFIELD_LOWMEM_GROUND_COLOUR_TABLE,
    RCFIELD_LOWMEM_GROUND_LIGHT_DIVISOR,
    RCFIELD_LOWMEM_GROUND_DECOR_KEEP,
    RCFIELD_LOWMEM_FLOOR_HIGH_DETAIL,
    RCFIELD_LOWMEM_LOC_HIGH_DETAIL,
    RCFIELD_LOWMEM_LOC_LOW_DETAIL_MODELS,
    RCFIELD_LOWMEM_BUILD_LEVEL,
    RCFIELD_LOWMEM_FULL_BUILD_SQUARES,
    RCFIELD_LOWMEM_LOC_CHANGE_OTHER_LEVEL,
    RCFIELD_LOWMEM_UNLOAD_MODELS,
    RCFIELD_LOWMEM_UNLOAD_MODELS_KEEP_USE,
    RCFIELD_LOWMEM_CROWD_PLAYERS,
    RCFIELD_LOWMEM_CROWD_IDLE_ANIM,
    RCFIELD_LOWMEM_SOUND,
    RCFIELD_LOWMEM_MUSIC,
    RCFIELD_LOWMEM_STEREO,
    RCFIELD_LOWMEM_LOGIN_FLAG,
    /* [music] -- @see struct RevConfigMusicItem. */
    RCFIELD_MUSIC_SOUNDFONT,
    RCFIELD_MUSIC_SOUNDFONT_FILE,
    RCFIELD_MUSIC_TITLE_SONG,
    RCFIELD_MUSIC_SONG_WAITS_FOR_JINGLE,
    RCFIELD_MUSIC_SONGS_REPEAT,
    RCFIELD_ROLE_MATCH,
    /* [role:…] derive=<fact>[(<argument>)] -- rides UITreeRoleTable.fallback
     * instead of a match= chain. @see revconfig_parse_role_derive. */
    RCFIELD_ROLE_DERIVE,
    RCFIELD_UICOMPONENT_ROLE,
    RCFIELD_TABS_ENTRY,
    RCFIELD_TABS_COLUMNS,
    RCFIELD_TABS_DETACHED,
    RCFIELD_UILAYOUT_NULL,
};

struct RevConfigField
{
    uint8_t kind;
    char value[64];
};

struct RevConfigBuffer
{
    struct RevConfigField* fields;
    uint32_t field_count;
    uint32_t field_capacity;
};

enum RevConfigItemKind
{
    RCITEM_NONE,
    RCITEM_CACHE_SPRITE,
    RCITEM_CACHE_FONT,
    RCITEM_UICOMPONENT,
    RCITEM_UILAYOUT,
    RCITEM_INV,
    RCITEM_HOTKEY,
    RCITEM_CACHE_REF,
    RCITEM_FEATURES,
    RCITEM_CAMERA,
    RCITEM_FRAME,
    RCITEM_ROLE,
    RCITEM_STRING,
    RCITEM_LOGIN_REPLY,
    RCITEM_PRELOAD,
    RCITEM_TABS,
    RCITEM_MEMORY,
    RCITEM_LOWMEM,
    RCITEM_MUSIC,
};

/**
 * One `[string:<name>] text=` -- a line of UI prose, named here rather than
 * spelled in C.
 *
 * The client legitimately knows WHEN to say something ("we are connecting
 * now"); what it says, and in which revision's wording, is the profile's.
 */
/**
 * One `[preload:<name>]` -- a single step of the loading screen.
 *
 * WHAT a revision fetches before it can show a title screen is the
 * revision's business, and the two eras disagree about all of it. The 2004
 * client pulls nine jag archives over HTTP in a fixed order and unpacks
 * them one at a time; OldSchool 239 opens eight cache indices at once and
 * watches them complete, weighting each one's contribution to the
 * percentage (sound effects alone are 53% of its bar). Neither list is
 * derivable from the other, and neither belongs in C.
 *
 * `kind` says which machinery loads it, because that IS the client's part:
 * it knows how to pull a jagfile and how to open an index, and the profile
 * says which ones and in what order.
 *
 * `percent`/`say` are what the bar shows while the step runs -- `say` names
 * a [string:] entry, so the words stay the revision's too. `weight` is the
 * deob's model, where the bar is a weighted sum of several concurrent
 * loads rather than a position in a queue; a profile that states no weights
 * gets the 2004 model, where each step simply owns its percent.
 *
 * `render` is the opt-in: a step that sets it publishes a frame before it
 * runs, which is the only way a long fetch shows its own progress. A step
 * that does not sets nothing on screen and costs nothing.
 */
struct RevConfigPreloadItem
{
    char name[64];
    /** INI: kind= -- jagfile | index | ondemand | unpack */
    char kind[24];
    /** INI: archive= -- the jagfile stem or the cache index/table name. */
    char archive[64];
    /** INI: id= -- the numeric index/table, where the era addresses by
     *  number rather than by name. -1 when unstated. */
    int id;
    /** INI: percent= -- the bar position while this step runs. */
    int percent;
    /** INI: say= -- a [string:] name, drawn under the bar. */
    char say[64];
    /** INI: weight= -- share of the bar this step owns, deob-style. */
    int weight;
    /** INI: groups=all -- for an index step, fetch every group of the archive
     *  too, not only its reference table. The deob's boot does this for the
     *  archives a running client cannot afford to fetch one group at a time. */
    int groups_all;
    /** INI: fill_say= -- the [string:] drawn while `groups=all` fetches, as
     *  "<words> - N%" ("Loading sprites - 37%"); the index phase keeps say=. */
    char fill_say[64];
    /** INI: render= -- publish a frame before running this step. */
    int render;
    /** INI: order= -- ascending; ties keep file order. */
    int order;
};

struct RevConfigStringItem
{
    char name[64];
    char text[256];
};

/**
 * One `[login_reply:<code>]` -- what a login rejection means, in words.
 *
 * The CODE is protocol and belongs to net/; the SENTENCES are presentation and
 * differ per revision, which is exactly the split revconfig exists for: the
 * old lane answers codes 3..21 in two lines, the modern one -3..74 in three.
 *
 * `screen` carries the behavioural half -- some codes land on a dedicated
 * screen rather than the generic error page -- so a revision can say that
 * without new C.
 *
 * The section name is the code, or `default` for anything unlisted, or
 * `connect_failed` for a socket that never reached a server.
 */
#define REVCONFIG_LOGIN_REPLY_DEFAULT_NAME "default"
#define REVCONFIG_LOGIN_REPLY_CONNECT_FAILED_NAME "connect_failed"

/* Out of the protocol's byte range so they cannot collide with a real code.
 * Kept in step with TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED by net/net.h. */
#define REVCONFIG_LOGIN_REPLY_CODE_DEFAULT (-1000)
#define REVCONFIG_LOGIN_REPLY_CODE_CONNECT_FAILED (-100)

struct RevConfigLoginReplyItem
{
    /** The reply byte, or one of the sentinels below. */
    int code;
    /** RS_TitleScreen to land on; -1 leaves the screen alone. */
    int screen;
    char line[3][256];
};

/** Section types that build an RCITEM_CACHE_REF, i.e. a bare name -> cache id. */
#define REVCONFIG_CACHEREF_KINDS "script", "iface", "varbit", "varp", "seq", "setting", "enum", "model", "category"

/*
 * One `[<kind>:<name>] id=<n>` binding — a cache id the CLIENT has to know by
 * number, given a name here instead of a literal in C.
 *
 * The client legitimately knows what a thing is FOR: that the settings panel
 * has an apply script, that the XP counter lives on some interface, that an
 * unrigged preview model needs the human ready animation. What it must not
 * know is WHICH id that is, because the answer moves every revision and a
 * literal in C is a silent wrong answer on every other cache.
 *
 * An undeclared name resolves to -1, and -1 means "this revision does not have
 * that thing" — not "use the built-in default". There is no built-in default;
 * a caller that gets -1 turns the feature off. That is why the rev-254 profile
 * can omit the tile-highlight scripts (which did not exist yet) without
 * pretending rev-239's ids apply to it.
 */
struct RevConfigCacheRefItem
{
    /* [<kind>:<name>] — the section type, one of REVCONFIG_CACHEREF_KINDS. */
    char kind[16];

    /* [<kind>:<name>] — the symbolic name C looks up. Unique within a kind. */
    char name[64];

    /* INI: id= — the cache id. -1 when the section opens, so a section that
     * declares no id= is indistinguishable from an absent one. */
    int id;
};

/** How one `match=` line in a [role:…] names the node it is looking for. */
enum RevConfigRoleMatchKind
{
    /* No form stated -- an empty matcher slot. */
    REVCONFIG_ROLE_MATCH_NONE,

    /* slot(<region>[, <member>]) — hand off to the frame-slot resolver, which
     * already answers the placeable regions on both a revconfig frame and a
     * cache one. The member is the role's OWN numbering (a chat button's
     * filter, a sidebar mount's tabno), never a position in a list. */
    REVCONFIG_ROLE_MATCH_SLOT,

    /* id(<expr>) — a uid, stated outright. Flat on dat1, `if(group, child)`
     * on dat2; the expression parser spells both. */
    REVCONFIG_ROLE_MATCH_ID,

    /* iface(<name>[, <child>]) — the [iface:<name>] group's `child`
     * (0 = the group root). A group this world has not mounted simply does
     * not match, which is what lets one chain carry a rung per toplevel. */
    REVCONFIG_ROLE_MATCH_IFACE,

    /* clientcode(<expr>) — the cache's own semantic tag. */
    REVCONFIG_ROLE_MATCH_CLIENTCODE,

    /* cc(<anchor>, <sub_id>) — a CS2-created child of `anchor`, by the sub id
     * the script named it with. The ONLY stable way to address a dynamic
     * node: its component_id is a rotating handle that a delete-all and
     * rebuild hands straight back out again. */
    REVCONFIG_ROLE_MATCH_CC,
};

/** How many alternates a single `any(v1,…)` may name inside one numeric
 *  argument (D10: rung-level alternation is already repeated match= lines;
 *  this is only for the one argument a `|` cannot express, e.g. two uids). */
#define REVCONFIG_ROLE_MAX_ANY_VALUES 4

/*
 * One component named inside a matcher: the whole of an `id()`/`iface()` line,
 * or the anchor half of a `cc()` one.
 */
struct RevConfigRoleRef
{
    /* REVCONFIG_ROLE_MATCH_ID, _IFACE, or _NONE for "no reference stated". */
    enum RevConfigRoleMatchKind kind;

    /* _IFACE: the [iface:<name>] section id, verbatim -- this module is a leaf
     * and does not resolve it. Empty for _ID. */
    char name[48];

    /* _ID: the uid. _IFACE: the child within the group, 0 when unstated. */
    int value;

    /* Further alternates from an `any(v1,…)` in this argument's position
     * (id()'s expression, or iface()'s child): `value` holds the first,
     * these hold up to REVCONFIG_ROLE_MAX_ANY_VALUES - 1 more. 0 for a plain
     * number -- the common case, and what every reader that predates
     * any(...) still sees. */
    int any_value[REVCONFIG_ROLE_MAX_ANY_VALUES - 1];
    int any_count;
};

/*
 * One rung of a role's matcher chain.
 *
 * Rungs are tried in declaration order and the first that resolves against the
 * LIVE tree wins, so a profile states its alternates -- one per toplevel, or a
 * cache tag with a hardcoded uid behind it -- rather than having to know which
 * one this world booted.
 */
struct RevConfigRoleMatcher
{
    /* Which form the line used. */
    enum RevConfigRoleMatchKind kind;

    /* _SLOT: the region name and the member, verbatim ("chat_buttons",
     * "report"). An empty member means the region itself. */
    char slot[32];
    char member[24];

    /* _CLIENTCODE: the code. _CC: the dynamic sub id. -1 otherwise. */
    int value;
    /* Further any(v1,…) alternates for `value`. @see RevConfigRoleRef::any_value. */
    int any_value[REVCONFIG_ROLE_MAX_ANY_VALUES - 1];
    int any_count;

    /* _CC only: an optional third argument, `cc(<anchor>, <sub_id>, <type>)`
     * -- a node-type filter name ("text", "model", "graphic", "inv",
     * "inv_text", "layer", "rect", "line", "obj", "arc"; @see
     * UITree_RoleCcTypeFromName). Empty for none, which is the two-argument
     * form every existing cc() line uses. Guards against a reused dynamic
     * sub id landing on the wrong kind of node after a CC_DELETEALL rebuild
     * built something else there under the same sub id. */
    char cc_type[24];

    /* _ID and _IFACE: the node itself. _CC: its parent. _NONE otherwise. */
    struct RevConfigRoleRef ref;
};

/** How many rungs one chain may carry. */
#define REVCONFIG_ROLE_MAX_MATCHERS 8

/*
 * One `[role:<name>]` section — a semantic name for an interface element,
 * bound to whatever this revision happens to have put it in.
 *
 * The same argument as [iface:…] one level further down. There, the client
 * knows the settings panel HAS an apply script and the profile knows its id.
 * Here, the client knows a world has a report button and a logout screen, and
 * the profile knows which node that is -- a chat-button member on a 2004
 * frame, a component of some toplevel on an OldSchool one, and on a CS2 lane
 * possibly a node no cache record describes at all because a script built it.
 *
 * A role no profile declares does not resolve, and that is an ANSWER: the
 * plugin asking offers no verb rather than pressing something at random.
 */
struct RevConfigRoleItem
{
    /* [role:<name>] — the symbolic name a plugin asks for. */
    char name[64];

    /* INI: match= — the chain, in declaration order. */
    struct RevConfigRoleMatcher matchers[REVCONFIG_ROLE_MAX_MATCHERS];
    int matcher_count;

    /* INI: derive=<fact>[(<argument>)] — rides UITreeRoleTable.fallback
     * instead of the chain above; empty for an ordinary role.
     * `derive_argument` is -1 when no (<expr>) was stated. */
    char derive_fact[32];
    int derive_argument;
};

/*
 * Cache sprite binding from a [sprite:name] revconfig INI section (*_cache.ini).
 * Loaded by the UI builder (task_uibuilder_assets_load.c) under its name.
 * Referenced from UI components via RevConfigUIComponentItem.sprite.
 *
 * Dat1 decode uses index_filename, data_filename, and format (media jagfile).
 * Dat2 takes archive_id, or `table=sprites archive=<name>`, or the
 * `table=defaults` / `table=binary` loads; see task_uibuilder_assets_load.c.
 */
struct RevConfigCacheItem
{
    /* [sprite:<name>] — unique key; component sprite= and ui_sprite_lookup lookup. */
    char name[64];

    /*
     * INI: table=
     * Cache table name (e.g. configs for Dat1, sprites for Dat2). `defaults` and
     * `binary` select those Dat2 loads (task_uibuilder_assets_load.c).
     */
    char table[64];

    /*
     * INI: archive=
     * Dat1: jagfile archive within configs (typically media), descriptive only.
     * Dat2 (no filename=): the sprite's archive name.
     */
    char archive[64];

    /*
     * INI: group=
     * Which [layout:<group>] builds need this sprite. Empty (the default, and
     * what every pre-existing section has) means every build loads it. A named
     * group means only a build selecting that group does -- the title screen's
     * art must not ride along in the gameframe's atlas, and vice versa.
     * @see UIBuilderManifestSources::layout_group.
     */
    char group[32];

    /*
     * INI: container=
     * Container type (typically jagfile); implies paired index + filename. Descriptive only.
     */
    char container[64];

    /* INI: index= — Dat1: sprite index file inside the jagfile (usually index.dat). */
    char index_filename[64];

    /* INI: filename= — Dat1: pixel data file inside the jagfile (e.g. invback.dat). */
    char data_filename[64];

    /* INI: format= — Dat1: pix8 (indexed) or pix32 (ARGB). Ignored by Dat2 decode. */
    char format[16];

    /*
     * INI: atlas_index=
     * Frame index when atlas_count is 0. Ignored when atlas_count > 0 (decode starts at 0).
     */
    int atlas_index;

    /*
     * INI: atlas_count=
     * When > 0, load this many consecutive frames (0 .. count-1) as a multi-frame scene
     * element (e.g. mapscene, sideicons). When 0, load one frame at atlas_index.
     */
    int atlas_count;

    /* INI: crop_x= / crop_y= / crop_width= / crop_height= — sub-rect after decode; both dims must
     * be > 0. */
    int crop_x;
    int crop_y;
    int crop_width;
    int crop_height;

    /*
     * INI: transform1= … transform4=
     * Post-decode transforms applied in order (up to 4). Supported: flip_h, flip_v.
     */
    char transform[4][64];

    /* Number of entries in transform[]; set when transformN= keys are parsed. */
    int transform_count;

    /*
     * INI: archive_id=  (default -1 when section opens)
     * Dat2 sprites-table archive id; required for Dat2 load. Unused by Dat1 jagfile decode.
     */
    int archive_id;

    /*
     * INI: slot=  (default -1 when section opens)
     *
     * Position in the defaults record, for `table=defaults`. This is how the
     * client itself reaches these sprites: index 17 group 3 stores eleven ids
     * positionally and the engine loads each by id, so a slot is an address and
     * not a label. `table=sprites` with `archive=` is the other path — hash the
     * name, walk index 8 — and stays supported for caches with no defaults
     * table, dat1 among them.
     *
     * The two agree at rev239 (slot 0 and `archive=compass` both resolve to
     * sprite 169) and would part company the moment a revision repointed a
     * slot, because only the record says which sprite is the compass.
     */
    int defaults_slot;
};

/*
 * Cache font binding from a [font:name] revconfig INI section (*_cache.ini).
 *
 * Why cache_font_id exists:
 * RS interface TEXT widgets in the cache do not store font file names or runtime scene
 * IDs. Dat1 components store a single-byte font slot (0–3). Dat2 components store
 * textFont as a fonts-table archive_id. Revconfig loads fonts by symbolic name
 * ([font:b12]); cache_font_id pins the decoded font into ToriDraw_Scene at that
 * fixed slot so UI/render code can use scene.cache_fonts[id]. archive_id bridges
 * dat2 cache textFont values to the loaded font at bake time.
 *
 * Standard OSRS convention (configurable per revision via INI):
 *   0 = p11, 1 = p12, 2 = b12, 3 = q8
 *
 * Dat1: font_name= (e.g. b12) loads from title jagfile via dat1_buildcache_font_decode.
 * Dat2: archive_id= loads from Fonts table via TAPIDat2_FetchFont.
 */
struct RevConfigFontItem
{
    /* [font:<name>] — unique key; ui_font_lookup and component font= reference this. */
    char name[64];

    /*
     * INI: table=
     * Cache table name (e.g. fonts for Dat2). Metadata; Dat1 decode uses title jagfile.
     */
    char table[64];

    /* INI: archive= — Dat1 jagfile archive within configs; metadata only in src2. */
    char archive[64];

    /* INI: group= — as RevConfigCacheItem::group; empty means every build. */
    char group[32];

    /*
     * INI: font_name=
     * Dat1 jagfile font stem without .dat (e.g. b12, p11). Defaults to section name.
     */
    char font_name[64];

    /*
     * INI: archive_id=  (default -1 when section opens)
     * Dat2 fonts-table archive id; required for Dat2 load. Also used to resolve dat2
     * interface textFont values at RS subtree bake time.
     */
    int archive_id;

    /*
     * INI: cache_font_id=  (default -1 when section opens)
     * Fixed ToriDraw_Scene slot 0–3 for always-resident cache fonts. RS dat1 TEXT
     * components carry this slot on COMPONENT_TYPE_TEXT; dat2 uses archive_id to
     * resolve to the same slot at bake time.
     */
    int cache_font_id;
};

/*
 * Static UI widget definition from a [component:name] revconfig INI section.
 * Referenced by layout entries via RevConfigUILayoutItem.component (c=).
 *
 * Not every field applies to every type= value; see instance_revconfig_build_layout_node
 * (owner UINodeSpec) and Task_InstanceOnRCUIComponent (RS subtree capture when
 * componentno >= 0).
 */
struct RevConfigUIComponentItem
{
    /* [component:<name>] — unique key; layout c= and rs_subtrees[] lookup by this string. */
    char name[64];

    /*
     * INI: type=
     * Widget kind; mapped to enum UITreeComponentType by type_from_string()
     * (engine/uitree_builder/uitree_builder_bake.c).
     * Builtin: compass, cross, entity_overlay, hovertext, minimenu, minimap,
     * world, sidebar, chat, chat_button, sprite, redstone_tab, tab_icon.
     * RS (static owner or RS-load trigger): rs_layer, rs_graphic, rs_text, rs_rect,
     * rs_model, rs_inv, rs_line.
     */
    char type[32];

    /*
     * INI: sprite=
     * Name of a [sprite:…] cache entry. Resolved through ui_sprite_lookup for
     * compass, minimap, sprite, redstone_tab, tab_icon, rs_graphic.
     */
    char sprite[64];

    /*
     * INI: sprite_active=
     * Alternate sprite for pressed/hover state (redstone_tab, rs_graphic).
     */
    char sprite_active[64];

    /*
     * INI: sprite_hover= / sprite_active_hover=
     * The off and on art while the pointer is over the box (login_toggle).
     */
    char sprite_hover[64];
    char sprite_active_hover[64];

    /*
     * INI: inv=
     * Name of an [inv:…] section. Resolves to uitree inv-pool index for sidebar
     * owners and static rs_inv; also passed into RS subtree bake so RS_COMPONENT_INV
     * children share the same inventory grid.
     */
    char inv[64];

    /*
     * INI: w=
     * Default width when the layout entry omits w=. For type=rs_inv: grid column count
     * (default 4). Also used by instance_revconfig_resolve_panel_roots (Dat1).
     */
    int width;

    /*
     * INI: h=
     * Default height when the layout entry omits h=. For type=rs_inv: grid row count
     * (default 7).
     */
    int height;

    /*
     * INI: anchor_x= / anchor_y= on the component section.
     * Default draw pivot when the layout entry omits anchor_x=/anchor_y= (same
     * precedence model as w=/h=).
     */
    int anchor_x;
    int anchor_y;

    /*
     * INI: tabno=
     * Tab index for sidebar, redstone_tab, and tab_icon owners.
     */
    int tabno;

    /*
     * INI: selected= (true/1)
     * type=sidebar: this tab is the boot-time selection (reference sideTab
     * default 3; kept in the INI so C code never hardcodes a tab number).
     */
    int selected;

    /*
     * INI: slot=main_modal|main_overlay|side_modal|chat|tut
     * Marks this chrome node as a runtime interface mount region (reference
     * mainModalId/sideModalId/chatComId surfaces). Empty = not a slot.
     */
    char slot[24];

    /*
     * INI: role=
     * A semantic name for this node, stamped onto the live component so a
     * plugin can ask for it by what it IS. The direct channel, for the nodes
     * this profile authored itself; a cache-owned or script-built node is
     * named the other way round, by a [role:<name>] matcher chain. Empty =
     * this node carries no role.
     */
    char role[64];

    /*
     * INI: componentno=  (default -1 when section opens)
     * Interfaces-archive component id. When >= 0 and type is RS-backed, triggers
     * Task_RSComponentLoad during revconfig ingest; subtree is baked under the owner
     * in instance_revconfig_build_layout_node. Also copied to UINodeSpec.component_id
     * and sidebar.componentno.
     */
    int componentno;

    /*
     * INI: paint_levels=
     * Comma-separated scene level indices for type=world (e.g. "0,1,2,3").
     * Empty string means all levels (0xF mask).
     */
    char paint_levels[64];

    /*
     * INI: hotkey=  (repeatable, up to REVCONFIG_COMPONENT_HOTKEY_MAX)
     * Names a hard-coded chrome effect this component accepts from a bound key
     * (see enum UITreeHotkeyEffect; "select_tab" is currently the only one).
     * Listing an effect does not bind anything on its own — a [hotkey:<key>]
     * section supplies the key. This list is the allow-list those bindings are
     * checked against, so a component can never be driven by an effect it does
     * not opt into.
     */
    char hotkeys[REVCONFIG_COMPONENT_HOTKEY_MAX][64];
    int hotkey_count;

    /* INI: color= — RGB/text/line colour for rs_text, rs_rect, rs_line. */
    int color;

    /*
     * INI: filled= (true/1 or false/0)
     * type=rs_rect: filled rectangle. type=rs_line: treated as horizontal flag in
     * the layout builder (no dedicated INI key yet).
     */
    int filled;

    /*
     * INI: tiled= (true/1 or false/0)
     * type=rs_graphic: repeat the sprite across the widget's box instead of
     * blitting it once. The interfaces' own wide buttons are authored this way
     * -- two fixed caps and a narrow tile stretched between them -- and a
     * client-owned control drawn with that art needs the same, or it gets one
     * tile and a gap.
     */
    int tiled;

    /* INI: font= — RS font id 0–3 for type=rs_text, or symbolic [font:…] name
     * for hovertext/minimenu. */
    int font;

    /* ---- type=inkwell -------------------------------------------------
     *
     * INI: sprite= (the cache tap pack; OSRS: clickcircle_filled), style=
     * (splash|blot|ripple: generated art, used when no sprite= is bound),
     * walk_color= / interact_color= (yellow|red).
     *
     * The colours are configurable rather than fixed because "yellow walks,
     * red interacts" is a REVISION's convention, not a law -- and a world that
     * wants one colour for every touch, or the two swapped, should be able to
     * say so where it already says everything else about its interface. A
     * profile overrides them with a `[component:<name>@mobile]` section.
     *
     * -1 means unstated, so a profile that names only `style=` keeps the
     * revision's colours.
     */
    int ink_style;
    int ink_walk_color;
    int ink_interact_color;
    /** When font= is non-numeric, resolved via ui_font_lookup. */
    char font_ref[64];
    uint8_t has_font_ref;

    /* INI: center= — horizontally centred text for type=rs_text. */
    int center;

    /*
     * INI: valign= — 0 top, 1 centre, 2 bottom (the interfaces' own `valign`).
     * type=rs_text: where the line sits inside the widget's box.
     *
     * Centring is what a BUTTON caption wants, and it wants it against the
     * whole plate rather than against a line-height box the author positioned
     * by hand: ascent and descent differ per face, so a hand-placed 13px box
     * that looks centred in one font sits low in the next. The cache's own
     * button captions are authored the same way -- full height, `valign=1`.
     */
    int valign;

    /*
     * INI: over_color= — RGB the text/rect takes while the pointer is on it.
     * 0 (the default) means "no hover colour", matching the reference's own
     * test: a component with colourOver 0 keeps its ordinary colour.
     *
     * The cache authors this as a pair of mouseover/mouseleave scripts; a
     * client-owned control has no scripts, so it states the colour directly
     * and the emit does the same swap.
     */
    int over_color;

    /* INI: shadowed= — text shadow for type=rs_text. */
    int shadowed;

    /*
     * INI: baseline=
     * type=rs_text: the layout row's y is the text BASELINE rather than the top
     * of its box. Both references write every text coordinate that way
     * (font.drawString(s, x, y)), so without this a ported row has to carry a
     * box top computed from the font's ascent and the reference's own numbers
     * stop being usable as written.
     */
    int text_baseline;

    /* INI: text= — literal string for static type=rs_text owners (not cache-backed). */
    char text[256];

    /*
     * Title-screen widgets (type=login_input / login_button / login_message /
     * title_progress*). The title screen is not a cache interface -- no
     * revision ships one as widget data -- so it is built from client widgets
     * whose every appearance decision is stated here rather than in C.
     *
     * INI: field=
     * Which of a paired widget this one is: `username`/`password` for a
     * login_input, `left`/`right` for a title_flames brazier. One key rather
     * than two near-identical ones, because it answers the same question.
     */
    char title_field[16];

    /*
     * INI: prefix=
     * Drawn before the value on the same line, because the reference draws the
     * label and the value as ONE string ("Username: bob") and centring or
     * measuring them separately would not reproduce it.
     */
    char title_prefix[32];

    /*
     * INI: caret=
     * What a focused field appends while the caret is visible. The two lanes
     * spell the same idea differently -- "@yel@|" on dat1, "<col=ffff00>|" on
     * dat2 -- because it is the era's own font-markup dialect, so it is a
     * string here and not a colour plus a flag.
     */
    char title_caret[24];

    /*
     * INI: caret_blink=  (default 0 = never blink)
     * Blink period in client cycles; the caret shows for the first half. Both
     * references use 40, and both write it as a bare constant.
     */
    int title_caret_blink;

    /*
     * INI: mask=
     * Character a login_input shows instead of its value. Empty means show the
     * text. Only the first character is used.
     */
    char title_mask[8];

    /* INI: maxlen= — characters the field accepts. @see RS_TitleFieldCfg. */
    int title_maxlen;

    /*
     * INI: charset=
     * Characters the field accepts; empty accepts anything printable. The old
     * lane states the reference's 94-character set, because a glyph the
     * revision's font lacks is one the player cannot see.
     */
    char title_charset[160];

    /*
     * INI: action=
     * What a login_button does: existing_user | new_user | login | cancel |
     * focus_username | focus_password. A name rather than a screen number, so
     * the INI states an intent. @see RS_Title_ActionFromName.
     */
    char title_action[32];

    /* INI: index= — which of the three login message lines a login_message
     * draws (0-2). */
    int title_message_index;

    /* INI: song= — the music track a toggle_music login_toggle plays while
     * the title screen is up (the deob's "scape main"). -1 when unstated:
     * track 0 is a real track. */
    int title_song;

    /*
     * INI: px_per_percent=  (default 0 = fill the declared width at 100)
     * Bar pixels per percent for title_progress. Both references write the fill
     * as `percent * 3` over a 300-wide track, and stating the scale keeps a
     * revision that sizes its bar differently from needing new C.
     */
    int title_px_per_percent;

    /*
     * INI: flame_bias= / flame_sway= / flame_run= / flame_row=
     *
     * Where a brazier's fire sits inside the 128-wide column it burns in.
     * The column itself is blitted over the backdrop it was cut from, so
     * these move the FIRE within it -- which is how both references lean
     * the two flames outward without moving the strip of wall behind them.
     *
     * bias  destination column the run starts at, signed
     * sway  which way the per-row wobble pushes: +1 or -1
     * run   source columns drawn (the 2004 right brazier is 103 of 128)
     * row   destination row the fire starts on
     *
     * Client-TS: left bias -22 sway -1 run 128 row 9; right bias 24
     * sway +1 run 103 row 9. The deob leans both by 22 and starts a row
     * higher, which is why these are the profile's numbers and not C's.
     */
    int flame_bias;
    int flame_sway;
    int flame_run;
    int flame_row;
    /* INI: flame_blur= -- `neighbour4` (Client-TS) or `box` (the deob).
     * The single biggest difference in how the two eras' fire looks; see
     * enum TitleFlameBlur. Unstated is the older one. */
    char flame_blur[16];

    /* INI: option= / op0=..op4= — minimenu row labels for static/builtin owners. */
    char option[REVCONFIG_MENU_OPTION_LEN];
    char ops[REVCONFIG_MENU_OPTION_SLOTS][REVCONFIG_MENU_OPTION_LEN];

    /*
     * INI: option_action= / op0_action=..op4_action=
     * Symbolic MiniMenuAction name or numeric value. 0 = use default mapping at click time.
     */
    int option_action;
    int op_actions[REVCONFIG_MENU_OPTION_SLOTS];

    /* INI: button_type= / client_code= — static behavior when not RS-baked. */
    int button_type;
    int client_code;

    /* INI: chat_op_* — dynamic chat minimenu templates on type=chat (%%s = sender). */
    char chat_op_report_abuse[REVCONFIG_CHAT_OP_TEMPLATE_LEN];
    int chat_op_report_abuse_action;
    char chat_op_add_ignore[REVCONFIG_CHAT_OP_TEMPLATE_LEN];
    int chat_op_add_ignore_action;
    char chat_op_add_friend[REVCONFIG_CHAT_OP_TEMPLATE_LEN];
    int chat_op_add_friend_action;
    char chat_op_accept_trade[REVCONFIG_CHAT_OP_TEMPLATE_LEN];
    int chat_op_accept_trade_action;
    char chat_op_accept_duel[REVCONFIG_CHAT_OP_TEMPLATE_LEN];
    int chat_op_accept_duel_action;

    /* INI: prompt= — the unfocused input line's invitation on type=chat.
     * The place the wording lives, because the right words are a property of
     * the LANE: "Press Enter to chat..." on a desktop profile, "Tap here to
     * chat..." under a `@mobile` override. Empty means the renderer's own
     * default. */
    char chat_prompt[REVCONFIG_CHAT_PROMPT_LEN];

    /* INI: type=chat_button — privacy bar below chatback (filter, label, mode0..3). */
    int chat_button_filter;
    char chat_button_label[64];
    int chat_button_label_y;
    int chat_button_mode_y;
    char chat_button_mode_label[4][16];
    int chat_button_mode_color[4];
};

/* The area and edge named by a layout's `safe_area=<area>:<edge>`. Mirrors
 * UITREE_SAFE_AREA_SOURCE_* / UITREE_SAFE_AREA_FLAG_* one for one, translated
 * at bake -- revconfig describes an interface, it does not include the widget
 * tree that renders one.
 *
 * `os` is the canvas minus what the PLATFORM put over the window; the
 * game-chrome area (the canvas minus what the CLIENT put there) is the second
 * one coming, and is why the area is named at all rather than left implicit.
 * Only the bottom edge exists, because only the bottom edge is ever covered. */
#define REVCONFIG_SAFE_AREA_SOURCE_NONE 0
#define REVCONFIG_SAFE_AREA_SOURCE_OS 1

#define REVCONFIG_SAFE_AREA_FLAG_BOTTOM 1

/*
 * UI placement from a [layout:group] revconfig INI section (*_ui.ini).
 * One section may contain multiple entries separated by bare '=' lines.
 * Consumed by instance_revconfig_build_tree → UINodeSpec.position on the UITree.
 * Widget behaviour comes from RevConfigUIComponentItem referenced by component (c=).
 */
struct RevConfigUILayoutItem
{
    /*
     * INI: n= / name=
     * Layout-entry id for parent linking (parent/p= references this, not component name).
     */
    char name[64];

    /*
     * INI: [layout:<group>] section header (and re-applied on each '=' separator).
     * Filtered at build time against UIBuilderManifestSources::layout_group and
     * ::layout_group_exclude -- a builder that selects no group takes every
     * layout, which is what every gameframe-only profile relies on.
     */
    char layout_group[32];

    /* INI: c= — required; name of a [component:…] section. */
    char component[64];

    /*
     * INI: p= / parent=
     * Parent layout entry name; empty = UITree root. Resolved via layout_node_index[].
     */
    char parent[64];

    /* INI: x= / y= — absolute offset from parent origin; used when no edge insets are set. */
    int x;
    int y;

    /*
     * INI: w= / h=
     * Size override; when <= 0, falls back to linked component width/height.
     */
    int width;
    int height;

    /*
     * INI: anchor_x= / anchor_y=
     * Draw pivot inside the layout rect (sprite dst anchor); not used for box placement.
     */
    int anchor_x;
    int anchor_y;

    /* Set when either anchor key is parsed; anchors copied to position only if true. */
    uint8_t has_anchor;

    /*
     * INI: top= / left= / bottom= / right=
     * Edge insets for UIPOS_RELATIVE. If any is non-zero, x/y are ignored for placement.
     */
    int top;
    int left;
    int bottom;
    int right;

    /* INI: dirty — presence flag; maps to UINodeSpec.always_dirty (redraw every frame). */
    int dirty;

    /*
     * INI: xalign=center
     * Centre this row horizontally in its parent and take `y` as the distance
     * from the parent's top.
     *
     * The modern title screen is a fixed 765-wide panel centred in whatever
     * window the client has -- the deob computes `titleX = (canvasW - 765)/2`
     * every frame -- and that is a layout RULE, not a coordinate, so it cannot
     * be written as an x. The edge insets cannot express it either: they
     * already centre an axis with no inset, but a row with all-zero insets is
     * indistinguishable from one that simply never set any.
     */
    int xalign_center;

    /*
     * INI: safe_area=<area>:<edge>, e.g. `safe_area=os:bottom`
     * Keep this row clear of one named safe area's edge. `os` is the part of
     * the window the OPERATING SYSTEM is covering -- today a soft keyboard, a
     * band off the bottom while it is up. When the band would overlap the row,
     * the row slides up by exactly the overlap; when it would not, the row
     * does not move at all.
     *
     * The area is named because there is going to be more than one: the client
     * also has a game-chrome area, the canvas minus the frame regions and the
     * edges plugins reserved, and a row dodging the chat box is not asking the
     * same question as a row dodging the keyboard. A bare edge would have to
     * pick one of them silently.
     *
     * This is the login box's rule, and it belongs here for the same reason
     * `xalign=center` does: which panel must stay reachable while someone is
     * typing into it is a fact about THIS revision's interface -- one profile's
     * stone box is another's chat entry -- and the client cannot know it by
     * looking. It used to be a role name (`title_box`) that a hardcoded block
     * in app.c went looking for every frame, which meant a new profile could
     * only get the behaviour by naming its panel what that block expected.
     *
     * A profile that says nothing here keeps its row exactly where it authored
     * it, on a phone as on a desktop.
     *
     * @see REVCONFIG_SAFE_AREA_SOURCE_*.
     */
    int safe_area_source;
    int safe_area_flags;

    /*
     * INI: safe_area_margin=
     * Extra canvas rows to leave between this row's bottom edge and the safe
     * area's, on top of the overlap. Unstated = 0, i.e. flush against the
     * keyboard. Ignored unless safe_area= names an area and an edge.
     */
    int safe_area_margin;
};

#define REVCONFIG_INV_MAX_ITEMS 32

struct RevConfigInvItem
{
    char name[64];
    char items[REVCONFIG_INV_MAX_ITEMS][64];
    int item_count;
};

/*
 * One key binding from a [hotkey:<key>] revconfig INI section.
 *
 * The section name is the key ("f1", "3", "escape" — see
 * LibToriRS_OsrsKeyFromName), and the pair (component, effect) says what the
 * press does. The effect must also appear in that component's hotkey= list, or
 * the binding is dropped when the tree is baked.
 */
struct RevConfigHotkeyItem
{
    /* [hotkey:<name>] — the key this binds. Not unique: two keys may drive the
     * same component + effect, and one key may appear once per component. */
    char name[64];

    /* INI: c= — name of the [component:…] section the effect runs on. */
    char component[64];

    /* INI: e= — hard-coded effect name (enum UITreeHotkeyEffect spelling). */
    char effect[64];
};

/*
 * `[features]` — the per-era CLIENT BEHAVIOUR table, stated by the revision
 * profile instead of by the boot manifest.
 *
 * Every value here is a name or a number as written in the INI, never a
 * resolved enum: this module is a leaf and does not include
 * src/features/features.h, so the spellings ("lostcity", "box10_rect",
 * "frame") are handed on verbatim and resolved by the App, which already owns
 * ToriRS_Features_ByName and its siblings. A typo therefore names itself at
 * the one place that can say what the legal spellings are.
 *
 * Why the revconfig and not the manifest: which pathing model, which mover,
 * which unreachable-click fallback a client runs is a fact about the REVISION,
 * exactly like which id the settings script has — and a revision profile is
 * shared by every world that boots it (rs245_2lc's file serves 254, 289 and
 * 377), so stating it once here is what keeps three manifests from drifting.
 *
 * A manifest `[features:boot]` still wins, and has to: `era=server_routed` is
 * a property of the SERVER, not the cache, so manifest_osrs233xrsps.ini states
 * it over a rev-233 cache whose own profile would say `osrs`.
 *
 * Unstated is a real state, distinct from every value: the sentinels below are
 * what the App tests before touching its copy of the era table.
 */
struct RevConfigFeaturesItem
{
    /* INI: era= — "lostcity" | "osrs" | "server_routed". "" = not stated, i.e.
     * derive the era from the cache identity (ToriRS_Features_ForCache). */
    char era[32];

    /* INI: ground_click_nearest= — "ring3" | "box10_rect" | "none"
     * (enum ToriRS_NearestModel). "" = not stated. */
    char ground_click_nearest[32];

    /* INI: mover= — "cycle" | "frame" (enum ToriRS_MoverModel). "" = not
     * stated. */
    char mover[32];

    /* INI: ground_click_unbounded= / ground_click_offmap= — the two permissive
     * ground-click extensions. 0/1; -1 = not stated. */
    int ground_click_unbounded;
    int ground_click_offmap;

    /* INI: painter_draw_distance= — painter radius in tiles (the official
     * 25..90 band). 0 = not stated. */
    int painter_draw_distance;

    /* INI: idle_logout_cycles= — no input for this many 20 ms cycles and the
     * client logs itself out (Client-TS 4500, OSRS 15000; 1..90000). 0 = not
     * stated. */
    int idle_logout_cycles;

    /* INI: clienttype= — what the CLIENTTYPE clientscript opcode answers
     * (rev-239 values: 1 desktop Java, 2 Android, 3 iOS, 4 enhanced, 5 Mac,
     * 7 mobile, 10 Steam/enhanced; the cache's script 1972 takes
     * `clienttype = 7 | on_mobile` as the mobile layout). -1 = not stated,
     * i.e. the platform's own default. */
    int clienttype;

    /* INI: on_mobile= — what the ON_MOBILE opcode answers, 0/1. -1 = not
     * stated. */
    int on_mobile;

    /* INI: mouseover_text= — "client" | "cache": who draws the top-left
     * mouseover line. "client" is the deob's own line (method6708), drawn by
     * the native hovertext node. "cache" is a cache whose clientscripts draw
     * it themselves for the clienttype this client reports -- rev 239's 4726
     * -> proc 4727 cc_creates it on an enhanced client -- and the native node
     * then draws nothing, or the two lines land on top of each other. "" = not
     * stated, i.e. client. */
    char mouseover_text[16];

    /* INI: inv_component_mirror= -- 0/1, REQUIRED in every client revconfig
     * (RevConfigProfile_RequireFeatures). 1: the revision's interfaces draw
     * an inventory from the container keyed by the COMPONENT's uid, so an
     * UPDATE_INV_FULL/PARTIAL for inv N, component C also fills container C
     * (the launch build's IF1 backpack grid, revision 1). 0: a component reads
     * the inventory its own script names, and nothing is mirrored. -1 = not
     * stated. */
    int inv_component_mirror;

    /* INI: rebuild_keys_skip_tutorial_squares= -- 0/1, REQUIRED in every client
     * revconfig (RevConfigProfile_RequireFeatures). 1: a REBUILD_NORMAL's loc
     * keys pair with the squares the 2013 launch client keeps in its key walk
     * around Tutorial Island (Client.rebuildPacket: with the build centre in
     * square 48|49,48 or 48,148 it leaves out z 49, 149, 147, x 50 and 49,47),
     * not with every square of the scene (revision 1). 0: every square, in
     * the deob's x-major order. -1 = not stated. */
    int rebuild_keys_skip_tutorial_squares;

    /* INI: wide_ids= — the content types whose ids this client reads as 32
     * bits where the revision's own field is narrower: `loc npc obj`, `all`,
     * or `none` (docs/PACK_REVCONFIG.md, "Wide ids on the client"). Carried
     * verbatim; the App parses it (RSCache_WideParse) and refuses a cache
     * whose pack.stamp records another set (src/cache/cache_wide_ids.h). ""
     * = not stated, i.e. none -- every Jagex revision. */
    char wide_ids[64];

    /* INI: actor_spotanims= -- "merged" | "separate" | "separate_with_depth"
     * (enum ToriRS_ActorSpotanims), REQUIRED in every client revconfig
     * (RevConfigProfile_RequireFeatures). Carried verbatim. "" = not stated. */
    char actor_spotanims[32];
};

/*
 * enum for RevConfigCameraItem.wheel -- is the wheel live?
 *
 * The PLAYER's switch, and the only camera value no INI may state. A profile
 * says where the camera rests, how far it may travel and which client's terms
 * it takes; whether a wheel moves it is a fact about THIS client, the same
 * answer on every revision, and the settings page owns it.
 *
 * Keeping it out of the INI is what makes the feature behave the same on every
 * lane. While the old combined `zoom=fixed:` set this too, the one profile
 * that used it -- the 2004 lane, which wanted the projection fidelity -- also
 * silently lost the wheel, and the settings row that appeared to give it back
 * instead turned on the later client's viewport zoom and halved the picture.
 * That key no longer exists; `rest=`, `viewport_zoom=` and the band ends are
 * now separate keys, which is the same fix stated in the file format.
 */
enum RevConfigCameraWheel
{
    /** The live zoom is a value the wheel moves, bounded by the band. This
     *  client's own gesture and no revision's behaviour, so it is the default
     *  everywhere. */
    REVCONFIG_CAMERA_WHEEL_LIVE = 0,
    /** The camera is pinned at `rest` and nothing moves it. What a player
     *  picks when they want the revision's resting camera and no wheel at all
     *  -- and on a `viewport_zoom=no` profile, what reproduces Client-TS
     *  exactly (`camFollow(..., pitch * 3 + 600)`).
     *
     *  Reached only from the settings page. Persisted by value, so these two
     *  numbers may not be renumbered. */
    REVCONFIG_CAMERA_WHEEL_PINNED = 1,
};

/** Bits for RevConfigCameraItem.controls, from the `controls=` name list. */
enum
{
    /** `arrow_keys` — the reference's keyHeld[1..4] orbit (Client-TS
     *  updateOrbitCamera). Every revision has this; it is the default. */
    REVCONFIG_CAMERA_CONTROL_ARROW_KEYS = 1 << 0,
    /** `mmb` — middle-button drag rotates the camera. No revision has it;
     *  it is this client's own gesture. */
    REVCONFIG_CAMERA_CONTROL_MMB = 1 << 1,
};

/** `rest=` when no `[camera]` section states one: the reference's own
 *  `pitch * 3 + 600` (Client-TS camFollow). */
#define REVCONFIG_CAMERA_REST_DEFAULT 600

/*
 * The band ends when a section states `rest=` but not the ends themselves, as
 * PERCENTAGES of that rest.
 *
 * A ratio and not a pair of distances, because absolute is what made this
 * feature behave differently on every lane it ran on. [240,2160] is 40%..360%
 * of the 2004 client's 600 and something else entirely of a revision that
 * rests anywhere else, so one setting bought a different amount of travel
 * depending on which world you booted -- and on a revision that rests far from
 * 600 it could put the whole band on one side of the resting view. The ratio
 * is the part that is actually the same, so the ratio is what a DEFAULT uses.
 *
 * A profile that wants exact ends states them; these are only what an unstated
 * end falls back to. 40..360 of 600 IS [240,2160], the band this tree already
 * shipped, so no lane that was already right moves.
 */
#define REVCONFIG_CAMERA_ZOOM_CLOSEST_PCT 40
#define REVCONFIG_CAMERA_ZOOM_FURTHEST_PCT 360

/** `zoom_closest=` / `zoom_furthest=` when nothing states them or a rest to
 *  derive them from. Spelled through the percentages so the two spellings of
 *  this tree's default band cannot drift apart. */
#define REVCONFIG_CAMERA_ZOOM_CLOSEST_DEFAULT \
    (REVCONFIG_CAMERA_REST_DEFAULT * REVCONFIG_CAMERA_ZOOM_CLOSEST_PCT / 100)
#define REVCONFIG_CAMERA_ZOOM_FURTHEST_DEFAULT \
    (REVCONFIG_CAMERA_REST_DEFAULT * REVCONFIG_CAMERA_ZOOM_FURTHEST_PCT / 100)

/** `distance_scale=` when no `[camera]` section states one: the follow
 *  distance is whatever the reference computed, unscaled. */
#define REVCONFIG_CAMERA_DISTANCE_SCALE_DEFAULT 100

/** `viewport_zoom=` when no `[camera]` section states one: this tree's lanes
 *  are later clients and take the term. Only the 2004 profile turns it off. */
#define REVCONFIG_CAMERA_VIEWPORT_ZOOM_DEFAULT 1

/*
 * `pitch_distance=` when no `[camera]` section states one.
 *
 * The reference's own coefficient: the eye is pulled back 3 fine units for
 * every angle unit of pitch (Client-TS camFollow, `pitch * 3 + 600`). It is a
 * length per angle, which is not a physical relation -- it is a linear "the
 * further over the camera tips, the further back it sits" and nothing more.
 */
#define REVCONFIG_CAMERA_PITCH_DISTANCE_DEFAULT 3

/*
 * `pitch_flattest=` / `pitch_steepest=` when no `[camera]` section states them:
 * the reference's 128..383, in the same 2048-per-turn units as the yaw --
 * 22.5 deg and 67.3 deg above the horizontal.
 *
 * Named for the VIEW like the zoom band is: `flattest` is the most level the
 * camera may sit and `steepest` the most overhead. min/max would have been
 * ambiguous in the one place it matters -- the terrain clamp raises pitch, so
 * "the maximum" is the value it drives toward, not the one it respects.
 */
#define REVCONFIG_CAMERA_PITCH_FLATTEST_DEFAULT 128
#define REVCONFIG_CAMERA_PITCH_STEEPEST_DEFAULT 383

/** The terrain clamp keeps its pitch in 256ths so it can ease smoothly (a
 *  whole angle unit per frame is a visible step). The band it eases inside is
 *  the same one above, so it is derived rather than restated -- 32768 and
 *  98048 were those two numbers in disguise. */
#define REVCONFIG_CAMERA_PITCH_CLAMP_SCALE 256

/** `wheel_step=` when no `[camera]` section states one: one notch moves the
 *  live zoom by a tenth of the rest position. */
#define REVCONFIG_CAMERA_WHEEL_STEP_PCT 10
#define REVCONFIG_CAMERA_WHEEL_STEP_DEFAULT \
    (REVCONFIG_CAMERA_REST_DEFAULT * REVCONFIG_CAMERA_WHEEL_STEP_PCT / 100)

/*
 * `[camera]` — the world camera, one key per number.
 *
 * The follow camera is one expression (app_world_camera_follow), and every key
 * in this section is one term of it:
 *
 *     pitch * pitch_distance           <- pitch_distance=, over the range
 *                                         pitch_flattest=..pitch_steepest=
 *   + live zoom                        <- rest=, moved inside the band by the
 *                                         wheel/pinch in wheel_step= notches
 *   x viewport term / 256              <- viewport_zoom=
 *   x distance_scale / 100             <- distance_scale=
 *   = distance from the player to the eye, in fine units (128 per tile)
 *
 * Three of those move the camera closer, and they are not interchangeable --
 * which one is worth anything depends on where the camera is POINTED, because
 * the pitch term is 384 at the flattest angle and 1149 at the steepest:
 *
 *   rest= / the band   an additive constant. Full value level, nearly none
 *                      overhead, where the pitch term is nine tenths of the
 *                      distance.
 *   distance_scale=    scales the total. The same value at every angle.
 *   pitch_distance=    scales the pitch term only. Almost all of its value
 *                      overhead, little of it level -- the lever for "the
 *                      top-down view is too far out".
 *
 * @see docs/archive/2026-09/CAMERA_CONFIG.md.
 *
 * NOTHING HERE IS A COMBINATION. Each key states exactly one number, and a key
 * a section does not spell is left to the profile's default -- never inferred
 * from a neighbour. This replaced `zoom=fixed:<h>` / `zoom=clamped:[a,b]`,
 * which stated the rest, both band ends AND the camera model in one string:
 * a profile could not restate any one of the four without restating the other
 * three, and `zoom_closest=` existed purely to reach past it to a band end.
 * Every one of those four is a key of its own now.
 *
 * Every key replaces what it states outright rather than merging, so a profile
 * that says `controls=arrow_keys` has turned the middle button OFF — it has
 * not merely declined to mention it.
 */
struct RevConfigCameraItem
{
    /*
     * INI: rest= — the additive term when nobody has touched the camera, in
     * fine units. The reference's 600 (Client-TS `pitch * 3 + 600`).
     *
     * Where the camera SITS. Not a bound: the live zoom starts here and the
     * band says how far from here the wheel may take it.
     */
    int rest;
    /*
     * INI: zoom_closest= / zoom_furthest= — the two ends of the band the wheel
     * and the pinch may reach, in the same fine units as `rest`.
     *
     * `closest`/`furthest` and not min/max because the number is a DISTANCE:
     * the smaller end is the closer view, and "min zoom" reads as the opposite
     * of what it does.
     *
     * Unstated, each falls back to its percentage of `rest`
     * (REVCONFIG_CAMERA_ZOOM_CLOSEST_PCT), resolved after the merge so it
     * follows a rest a later source moved. One end may be stated without the
     * other; that is the ordinary case, since only the near end differs by
     * device.
     */
    int zoom_closest;
    int zoom_furthest;
    /*
     * INI: wheel_step= — fine units one wheel notch, or one pinch step, moves
     * the live zoom inside the band.
     */
    int wheel_step;
    /*
     * INI: distance_scale= — a PERCENTAGE of the whole follow distance, the
     * multiplicative half of zoom. 100 leaves the camera exactly where the
     * reference put it; 70 dollies it 30% in at every angle.
     *
     * The band cannot do this job. It moves the additive term only, so its
     * authority shrinks as the camera tips over: level, `pitch * 3` is 384 of
     * the distance and the band owns the rest; overhead it is 1149 and the
     * band is worth a few percent. "Zoom in further" answered with a closer
     * band end is answered only for the angles that were already closest --
     * which is exactly how a phone ends up with an overhead view it cannot
     * pull in.
     *
     * Multiplicative is also what the LATER client means by zoom: the
     * `* viewportZoom / 256` of client.method2068 scales the same total, pitch
     * term included. @see viewport_zoom, which is that term and which the
     * revision owns; this one is the device's, applied after it.
     *
     * Not folded into the band because they answer different questions. The
     * band is the room a gesture has to move in and the player owns it; this
     * is how much camera a screen an arm's length away needs, and it stays put
     * while the pinch runs.
     */
    int distance_scale;
    /*
     * INI: viewport_zoom= — does this revision's follow camera have the LATER
     * client's viewport-derived zoom? Both halves of it move together, because
     * in the reference they are one client era: the `* viewportZoom / 256` on
     * the follow distance (client.method2068) and the viewport-recomputed
     * projection scale (class159.method5357).
     *
     * `no` IS the 2004 camera: the projection is the bare `<< 9` of
     * Model.project and the distance is a flat `pitch * 3 + rest`.
     *
     * Its own key, and never inferred from the band, because the two are read
     * by different people. This is what the revision IS; the band is a live
     * setting the player may change. Reading the player's `wheel` for it is
     * what made turning the wheel on halve the picture: the projection scale
     * dropped 512 -> 256 and the eye took the viewport term, so a 2004 lane
     * jumped to a view no band could bring back.
     */
    int viewport_zoom;
    /*
     * INI: pitch_distance= — fine units of eye distance per angle unit of
     * pitch. The reference's 3.
     *
     * The THIRD zoom lever, and the only one that is angle-selective. The band
     * moves a constant and distance_scale scales everything, but this one is
     * multiplied by the pitch, so lowering it takes the overhead view in hard
     * and leaves the level view nearly where it was: at pitch 383 the term is
     * 1149 and at 128 it is 384, so a 3 -> 2 costs the steepest angle 383 fine
     * units and the flattest only 128.
     *
     * Configurable because it is the term that decides how a camera BEHAVES as
     * it tips, and because a phone and a monitor disagree about it: a hand-held
     * screen wants the overhead view close enough to read, where a desk monitor
     * has the room for the reference's sweep.
     */
    int pitch_distance;
    /*
     * INI: pitch_flattest= / pitch_steepest= — how far the camera may tip, in
     * 2048-per-turn angle units. The reference's 128..383.
     *
     * One statement of the range, read by all four things that used to spell
     * it themselves: the boot value, the middle-button drag, TORIRS_ORBIT_CAM
     * and the arrow-key ease -- plus the terrain clamp, which had it a fifth
     * time as `32768`/`98048` (the same two numbers times
     * REVCONFIG_CAMERA_PITCH_CLAMP_SCALE) and now derives them.
     */
    int pitch_flattest;
    int pitch_steepest;
    /* INI: controls= — REVCONFIG_CAMERA_CONTROL_* bits. */
    int controls;

    /*
     * NOT an INI key: the player's wheel switch, enum RevConfigCameraWheel.
     * It lives here because everything that reads the camera reads it from one
     * struct, but no `[camera]` section may state it and the merge below never
     * touches it. @see enum RevConfigCameraWheel.
     */
    int wheel;

    /* Which keys this section actually carried, so a later source can override
     * one of them without silently restoring the default for the other -- and
     * so the derived band ends know whether they are still derived. */
    uint8_t has_rest;
    uint8_t has_zoom_closest;
    uint8_t has_zoom_furthest;
    uint8_t has_wheel_step;
    uint8_t has_distance_scale;
    uint8_t has_viewport_zoom;
    uint8_t has_pitch_distance;
    uint8_t has_pitch_flattest;
    uint8_t has_pitch_steepest;
    uint8_t has_controls;
};

/** `cap_source=` -- who owns the screen's frame cap on this revision. */
enum RevConfigFrameCapSource
{
    /** The profile's own `cap_fps=` is the cap, and the only one. What every
     *  revision before the All Settings "Limit framerate" row gets. */
    REVCONFIG_FRAME_CAP_REVCONFIG = 0,
    /** The cache's clientscripts own it: CS2 device option 5, the row the
     *  player picks in All Settings, persisted with the other device options.
     *  `cap_fps=` is then the value used while that option is unset. */
    REVCONFIG_FRAME_CAP_CS2,
};

/*
 * `[frame]` -- how the SCREEN is paced. The world ticks at the pacer's period
 * regardless (the 50 Hz every revision shares); this is only how often a frame
 * is drawn, and it goes through the one draw budget the pacer already owns
 * (ToriRS_Pacer_SetCapFps), the same lever its adaptive step-down uses. There
 * is deliberately no second cap path.
 */
struct RevConfigFrameItem
{
    /** INI: cap_fps= -- frames drawn per second at most; 0 = the pacer's own
     *  rate. */
    int cap_fps;
    /** INI: cap_source= -- revconfig | cs2. @see enum RevConfigFrameCapSource */
    int cap_source;
    /**
     * INI: canvas_w= / canvas_h= -- the fixed frame's size in canvas pixels:
     * the floor the canvas is held to and what a fixed window snaps to.
     * 765x503 (REVCONFIG_FRAME_CANVAS_*_DEFAULT) is every revision's from 245.2
     * on; the 225 client's applet was 789x532 (client.load(): its frame pieces
     * run to x 789, y 532), and its gameframe is laid out on that.
     */
    int canvas_w;
    int canvas_h;
    /** INI: work_slice_fps=, work_slice_loading_bar=, work_slice_free_percent=,
     *  work_slice_near_ms= -- how long a frame may be while there is work to spread over
     *  frames (ledger/work_slice.h, which has the defaults). */
    struct WorkSliceRule work_slice;
    /** A work_slice key was given what it does not take: the client does not start
     *  (RevConfigProfile_RequireFrame). */
    uint8_t work_slice_refused;
    uint8_t has_work_slice_fps;
    uint8_t has_work_slice_loading_bar;
    uint8_t has_work_slice_free_percent;
    uint8_t has_work_slice_near_ms;
    uint8_t has_cap_fps;
    uint8_t has_cap_source;
    uint8_t has_canvas_w;
    uint8_t has_canvas_h;
};

/* The fixed frame every revision but 225 is laid out on (APP_CANVAS_MIN_W/H). */
#define REVCONFIG_FRAME_CANVAS_W_DEFAULT 765
#define REVCONFIG_FRAME_CANVAS_H_DEFAULT 503

/*
 * `[memory]` -- how much memory this revision's client is given. REQUIRED:
 * every boot's merged profile (ui INI, cache INI, the manifest's inline
 * `[revconfig:memory]`) states every key, and App_Init refuses to start
 * without them (RevConfigProfile_RequireMemory), as the web page refuses to
 * load the module (torirs_host.js heapReserve). A heap has no "absent" state,
 * and a built-in number is a wrong answer on every revision but one: an
 * osrs243 Civitas build peaks near 440 MB of malloc, a 2004 world at a
 * fraction of that.
 *
 * Stated in the CACHE half, because what a world needs follows what its cache
 * holds (its regions, its models, its archives), not its gameframe.
 *
 * All sizes are MB.
 */
struct RevConfigMemoryItem
{
    /** INI: heap_mb= -- the game thread's heap the web page reserves at boot
     *  for the software and WebGL2 renderers (torirs_host.js heapReserve). A
     *  reservation is address space; growth past it stays allowed, and is
     *  what a tablet's Safari cannot survive (it copies the heap). */
    int heap_mb;
    /** INI: heap_mb_webgl1= -- the same for the WebGL1 renderers, which keep
     *  a CPU copy of the world; also what a low-memory device with no known
     *  renderer is given. */
    int heap_mb_webgl1;
    /** INI: heap_mb_min= -- the last size tried when the browser refuses the
     *  ones above, before the module's own link-time heap. */
    int heap_mb_min;
    /** INI: worker_heap_mb= -- the most the worker thread may hold, every
     *  platform (ToriPlatform_WorkerThread_SetHeapLimit). Never above
     *  PLATFORM_WORKER_HEAP_MAX: the browser's worker module is linked with
     *  that maximum. 0 = no worker thread on this revision: every job runs on
     *  the game thread, and the Client Settings toggle is not offered. */
    int worker_heap_mb;
    /** INI: archive_resident_mb= -- the web executor's resident raw
     *  containers, compressed bytes (platform_web_io.js). */
    int archive_resident_mb;
    /** INI: world_ahead_mb= -- what of a world that is coming may be made and not
     *  shown yet, beside the picture and beside the world in use (the world stream,
     *  WorldStreamLimits::ahead_bytes). 0: there is no memory for a second world,
     *  not even in part: the one in use goes before the next is made
     *  (WorldStreamLimits::alone), and its zones come one at a time. For a client
     *  that has to run in 64 MB. */
    int world_ahead_mb;
    /** INI: chrome_widgets= / chrome_prims= -- the in-canvas chrome's two
     *  tables, made when it first declares a widget or builds a prim
     *  (ToriRSChrome_SetCapacity): slots, not MB. A chrome that needs more
     *  overflows as at the build's own cap (TORIRS_CHROME_MAX_*, which bounds
     *  these). */
    int chrome_widgets;
    int chrome_prims;
    /** INI: cache_models= / cache_sprites= / cache_map_squares= -- what the
     *  game thread's cache provider keeps between builds (struct
     *  CacheProviderBudgets *_keep): decoded models, sprites, and map squares
     *  (a square's terrain and locs, ~250 KB). Entry counts: the provider
     *  cannot weigh a record. A LostCity region reads at most 9 squares. */
    int cache_models;
    int cache_sprites;
    int cache_map_squares;
    /** INI: cache_locs= -- the loc types (struct ToriRS_Location) the game
     *  thread's cache provider keeps between builds, most recently used first
     *  (CacheProviderBudgets::location_keep). A loc touched since the previous
     *  build -- the drawn scene's, a clicked one, a world map's -- is kept as
     *  well, whatever this says (CacheProviderBudgets::location_hold_last), so
     *  a staged rebuild never loses the scene it draws beside. 0 keeps only
     *  those: a client with world_ahead_mb=0. */
    int cache_locs;
    /** INI: cache_skeletal_mb= -- the matrices of skeletal (Animaya) sequences the
     *  scene keeps, most recently shown first (ToriDraw_SceneSkeletalTick). What is
     *  shown is kept as well, whatever this says. May be left out: a revision before
     *  such sequences has none (REVCONFIG_CACHE_SKELETAL_MB). */
    int cache_skeletal_mb;
    /** INI: cache_npc_bodies_kb= -- the bodies of npc types kept put together and lit,
     *  most recently spawned first (engine/torirs_model_inst_cache.h), 15 to 30 KB
     *  each. May be left out (REVCONFIG_CACHE_NPC_BODIES_KB). */
    int cache_npc_bodies_kb;
    /** INI: lowmem= -- 0, or 1: the reference client's low-memory mode, the
     *  one switch Client.setLowMem throws (applet param `lowmem=1`, CLI
     *  `lowmem`; the rev-239 deob's client.field831). WHAT it switches on is
     *  the revision's own `[lowmem]` row (struct RevConfigLowmemItem), which
     *  this makes required; App_Init resolves the two into struct
     *  ToriRS_LowMem (engine/torirs_lowmem.h). */
    int lowmem;
    /** INI: debug= -- 0, or 1: whether this client has the developer chrome at
     *  all (the dev overlay: the frame-time and loc-editor panels, the map
     *  editor's panels, the All Settings pickers). 0 makes none of it -- no
     *  overlay, no debug side-apps -- and its buffers below must be 0.
     *  debug_widgets= / debug_prims= are that chrome's two tables, in slots as
     *  chrome_widgets/chrome_prims are the plugin window's: 0 with debug=0,
     *  above 0 with debug=1 (RevConfigProfile_RequireMemory refuses either
     *  mismatch). */
    int debug;
    int debug_widgets;
    int debug_prims;
    /** INI: model_scratch= -- the most vertices one model may have and still
     *  be drawn: 2048, 4096, 8192 or 16384, the scene's per-model scratch tier
     *  (ToriDraw_SceneNew's ScratchBufferSize; its arrays and the face sorter
     *  scale with it). The revision's own limit: the 2004 client projects into
     *  4096-entry arrays (Model.vertexScreenX), OldSchool needs 16384. */
    int model_scratch;
    /** INI: working_map= -- the side, in tiles, of the square of world the
     *  client builds and keeps around the player: the root scene a REBUILD
     *  makes, and with it every per-tile table sized from the scene (terrain,
     *  collision, the painter's and the minimap's tiles). 104 -- thirteen
     *  zones, the player's zone and six on each side (RS_RebuildRegion_
     *  SceneBaseX) -- is the only value accepted: it is what the server's
     *  coordinates are relative to at every revision this client speaks. */
    int working_map;
    uint8_t has_heap_mb;
    uint8_t has_heap_mb_webgl1;
    uint8_t has_heap_mb_min;
    uint8_t has_worker_heap_mb;
    uint8_t has_archive_resident_mb;
    uint8_t has_world_ahead_mb;
    uint8_t has_chrome_widgets;
    uint8_t has_chrome_prims;
    uint8_t has_cache_models;
    uint8_t has_cache_sprites;
    uint8_t has_cache_map_squares;
    uint8_t has_cache_locs;
    uint8_t has_cache_skeletal_mb;
    uint8_t has_cache_npc_bodies_kb;
    uint8_t has_lowmem;
    uint8_t has_debug;
    uint8_t has_debug_widgets;
    uint8_t has_debug_prims;
    uint8_t has_model_scratch;
    uint8_t has_working_map;
};

/*
 * `[lowmem]` -- WHAT `[memory] lowmem=1` switches on in this revision's client.
 *
 * The reference's low-memory mode is one switch, but the rules behind it are
 * the revision's: the 2004 clients (225 client.setLowMemory, 289
 * Client.setLowMem) build only the player's level, draw textured ground
 * gouraud from a hard-coded colour table, freeze the water and lava, and play
 * no sound; the Old School one (rev 239 deob, client.field831 and
 * class112.field1599) builds every level but a "high detail" floor, colours
 * its gouraud ground from the texture's own average, keeps 128-texel
 * textures and its sound, and only opens the PCM player mono. So each rule is
 * a key, and the client does exactly what the row says.
 *
 * REQUIRED when the merged profile says lowmem=1: every key, no defaults
 * (RevConfigProfile_RequireLowmem names the missing ones and aborts). A
 * revision whose [memory] says lowmem=0 may leave the section out; the nine
 * revision profiles in revconfig/ all state it. revconfig/README.md is the
 * table, with each rule's citation in the reference clients.
 *
 * Values (the INI spelling in quotes):
 *   texture_size        64 | 128   textures wider are halved to it
 *   texture_anim        0 | 1      textures still scroll
 *   ground_untextured   0 | 1      a textured floor draws gouraud
 *   ground_colour       "table" | "texture"
 *   ground_colour_table HSL16 list by texture id, or "none"; a field holds
 *                       63 bytes, so the key repeats and each line appends
 *   ground_light_divisor 128 | 160
 *   ground_decor_keep   "all", or a comma list of active, forcedecor,
 *                       blockwalk, hidden_overlay
 *   floor_high_detail   "keep" | "skip" | "skip_unless_bridge"
 *   loc_high_detail     "keep" | "skip"
 *   loc_low_detail_models 0 | 1    a loc's later model table replaces its first
 *   build_level         "all" | "current"
 *   full_build_squares  "none", or a comma list of <x>_<z> map squares
 *   loc_change_other_level "apply" | "ignore"
 *   unload_models       0 | 1
 *   unload_models_keep_use 0..255 (decimal or 0x hex)
 *   crowd_players       0 (off) | more than this many players
 *   crowd_idle_anim     0 | 1      an idle crowd player still animates
 *   sound, music, stereo 0 | 1     each still plays / opens stereo
 *   login_flag          0 | 1      the login block states the mode
 */
#define REVCONFIG_LOWMEM_GROUND_TABLE_MAX 64
#define REVCONFIG_LOWMEM_FULL_BUILD_SQUARES_MAX 8

enum RevConfigLowmemGroundColour
{
    REVCONFIG_LOWMEM_GROUND_COLOUR_TABLE = 1,
    REVCONFIG_LOWMEM_GROUND_COLOUR_TEXTURE = 2,
};

/* ground_decor_keep bits; "all" is every one (the filter is off). */
#define REVCONFIG_LOWMEM_DECOR_ACTIVE 0x1
#define REVCONFIG_LOWMEM_DECOR_FORCEDECOR 0x2
#define REVCONFIG_LOWMEM_DECOR_BLOCKWALK 0x4
#define REVCONFIG_LOWMEM_DECOR_HIDDEN_OVERLAY 0x8
#define REVCONFIG_LOWMEM_DECOR_ALL 0x100

enum RevConfigLowmemFloor
{
    REVCONFIG_LOWMEM_FLOOR_KEEP = 0,
    REVCONFIG_LOWMEM_FLOOR_SKIP = 1,
    REVCONFIG_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE = 2,
};

/**
 * `[music]` -- for a revision whose songs are General MIDI files (the 2004
 * clients), which have no instruments of their own. A profile without the
 * section plays the cache's own music (Old School), or none. Every key is as
 * it was stated: "" / -1 is not at all. With a SoundFont the two rules are
 * required (RevConfigProfile_RequireMusic).
 */
struct RevConfigMusicItem
{
    /* INI: soundfont= -- the SoundFont 2 file the songs are played on, as a path
     * at the game server's web port ("/client/SCC1_Florestan.sf2"). */
    char soundfont[64];
    /* INI: soundfont_file= -- one of this machine instead, when it is there. */
    char soundfont_file[64];
    /* INI: title_song= -- what the title plays: a number of the cache's songs, or,
     * for a server that names its songs (225), a name. */
    char title_song[64];
    /* INI: song_waits_for_jingle= -- 0/1: a song that the server names while a
     * jingle plays ends it (225, 245.2), or waits until its time is over (254
     * and later). */
    int song_waits_for_jingle;
    /* INI: songs_repeat= -- 0/1: a song that is over begins again. It follows the
     * music tab's LOOP button: 1 for a build that has none (225, 245.2, 254), 0
     * for one that has (274 and later), where the server sends the song again. */
    int songs_repeat;
};

struct RevConfigLowmemItem
{
    int texture_size;
    int texture_anim;
    int ground_untextured;
    int ground_colour; /* enum RevConfigLowmemGroundColour */
    int ground_colour_table_count;
    uint16_t ground_colour_table[REVCONFIG_LOWMEM_GROUND_TABLE_MAX];
    int ground_light_divisor;
    int ground_decor_keep; /* REVCONFIG_LOWMEM_DECOR_* */
    int floor_high_detail; /* enum RevConfigLowmemFloor */
    int loc_high_detail_skip;
    int loc_low_detail_models;
    int build_current_level;
    int full_build_square_count;
    uint16_t full_build_squares[REVCONFIG_LOWMEM_FULL_BUILD_SQUARES_MAX]; /* (x << 8) | z */
    int loc_change_other_level_ignored;
    int unload_models;
    int unload_models_keep_use;
    int crowd_players;
    int crowd_idle_anim;
    int sound;
    int music;
    int stereo;
    int login_flag;
    uint8_t has_texture_size;
    uint8_t has_texture_anim;
    uint8_t has_ground_untextured;
    uint8_t has_ground_colour;
    uint8_t has_ground_colour_table;
    uint8_t has_ground_light_divisor;
    uint8_t has_ground_decor_keep;
    uint8_t has_floor_high_detail;
    uint8_t has_loc_high_detail;
    uint8_t has_loc_low_detail_models;
    uint8_t has_build_level;
    uint8_t has_full_build_squares;
    uint8_t has_loc_change_other_level;
    uint8_t has_unload_models;
    uint8_t has_unload_models_keep_use;
    uint8_t has_crowd_players;
    uint8_t has_crowd_idle_anim;
    uint8_t has_sound;
    uint8_t has_music;
    uint8_t has_stereo;
    uint8_t has_login_flag;
};

/* A revision has fourteen sidebar tabs at most so far; 32 leaves room without
 * making the item large enough to notice. */
#define REVCONFIG_TABS_MAX 32
#define REVCONFIG_TABS_NAME_LEN 32
/* Columns a root can lay its tabs out in. The mobile toplevel has two, the
 * desktop ones none (a single row); four is headroom, not a prediction. */
#define REVCONFIG_TABS_COLUMNS_MAX 4
/* One column's worth of `columns=`, and the whole of `detached=`. Sized to
 * struct RevConfigField's value, because that is what a line survives. */
#define REVCONFIG_TABS_LIST_LEN 64

struct RevConfigTabEntry
{
    char name[REVCONFIG_TABS_NAME_LEN];
    int number;
};

/*
 * `[tabs]` and `[tabs:<root>]` -- what this revision's sidebar tabs are CALLED
 * and, per gameframe root, how they are arranged.
 *
 * The nameless `[tabs]` is the name -> number map, the one fact the whole
 * sidebar vocabulary rests on: `inventory` is tab 3 on every OldSchool cache
 * and on every 2004 one, and until now that 3 was a literal in whatever C, Lua
 * or role name wanted it (`sidetab_3`, `frame_sidebar_3`). It resolves through
 * RevConfigRefs under kind "tab", so `RevConfigRefs_Get(refs, "tab",
 * "inventory")` is the only spelling a caller needs.
 *
 * `[tabs:<root>]` is that root's ARRANGEMENT, and is a per-toplevel fact the
 * base map has no room for: 164 puts thirteen stones in one strip and hangs
 * logout off the top bar on its own, while 601 stacks its thirteen in two
 * columns and hangs logout off the chat bar. Two keys, because those are the
 * two things that differ:
 *
 *   columns=  the tab names of one column, top to bottom. State one line per
 *             column, left to right; a single line may also carry several
 *             columns separated by `|`. The line form exists because a field
 *             value is REVCONFIG_TABS_LIST_LEN bytes and is TRUNCATED, not
 *             rejected, past it -- 601's two columns do not fit on one line.
 *   detached= the tab names this root places outside every column.
 *
 * A root that states neither is a root whose tabs are one plain run, which is
 * what an absent section already means -- so the desktop toplevels state
 * nothing and 164 states only its detached logout.
 */
struct RevConfigTabsItem
{
    /* `[tabs]` -> -1, the base map. `[tabs:<root>]` -> that root's interface
     * id. -1 and not 0 because 0 is a legal interface id. */
    int root;

    /* `[tabs]` only: the name -> number rows. */
    struct RevConfigTabEntry entries[REVCONFIG_TABS_MAX];
    int entry_count;

    /* `[tabs:<root>]` only. */
    char columns[REVCONFIG_TABS_COLUMNS_MAX][REVCONFIG_TABS_LIST_LEN];
    int column_count;
    char detached[REVCONFIG_TABS_LIST_LEN];
};

struct RevConfigItem
{
    enum RevConfigItemKind kind;
    union
    {
        struct RevConfigCacheItem cache;
        struct RevConfigFontItem font;
        struct RevConfigUIComponentItem uicomponent;
        struct RevConfigUILayoutItem uilayout;
        struct RevConfigInvItem inv;
        struct RevConfigHotkeyItem hotkey;
        struct RevConfigCacheRefItem cacheref;
        struct RevConfigFeaturesItem features;
        struct RevConfigCameraItem camera;
        struct RevConfigFrameItem frame;
        struct RevConfigMemoryItem memory;
        struct RevConfigLowmemItem lowmem;
        struct RevConfigMusicItem music;
        struct RevConfigRoleItem role;
        struct RevConfigStringItem string;
        struct RevConfigLoginReplyItem login_reply;
        struct RevConfigPreloadItem preload;
        struct RevConfigTabsItem tabs;
    } u;
};

struct RevConfigItemBuffer
{
    struct RevConfigItem* items;
    uint32_t item_count;
    uint32_t item_capacity;
};

char const*
revconfig_field_kind_str(enum RevConfigFieldKind kind);

struct RevConfigBuffer*
revconfig_buffer_new(uint32_t hint);

void
revconfig_buffer_free(struct RevConfigBuffer* buffer);

int
revconfig_buffer_push_field(
    struct RevConfigBuffer* buffer,
    enum RevConfigFieldKind kind,
    const char* value);

struct RevConfigItemBuffer*
revconfig_item_buffer_new(uint32_t hint);

void
revconfig_item_buffer_free(struct RevConfigItemBuffer* buffer);

struct RevConfigItem*
revconfig_item_buffer_push(struct RevConfigItemBuffer* buffer);

void
revconfig_items_build(
    const struct RevConfigBuffer* fields,
    struct RevConfigItemBuffer* out);

/**
 * Parse the value of a numeric key.
 *
 * The value is an integer expression, not just a decimal run, so a profile can
 * spell an id, a mask or a colour the way the reference does:
 *
 *   hex          0x1088     1088h     0FFh      #FF0000
 *   binary       0b1010_1010
 *   grouping     0x1000_0000          (underscores between digits)
 *   colours      rgb(255, 0, 0)       rgba(0, 0, 0, 128)
 *   palette      hsl16(0, 7, 64)      -- hue, saturation, lightness
 *   uids         if(1088, 255)        -- (interface << 16) | component
 *   arithmetic   (1088 << 16) | 0xFF
 *
 * Operators and their precedence are C's: | ^ & << >> + - * / % and unary
 * + - ~. `#` is a hex marker like `0x`, of no fixed width. `rgb()` packs RGB,
 * `rgba()` packs ARGB -- the word the client blits. `hsl16()` packs the
 * client's own palette index (hue 0..63, saturation 0..7, lightness 0..127),
 * which is the unit a face colour and a text tint are in and which no rgb()
 * can spell. `if()` takes 0..65535 per half, or -1 for the "no component"
 * 0xFFFF.
 *
 * Arithmetic is 64-bit and the result must land in [INT32_MIN, UINT32_MAX];
 * what comes back is its 32-bit pattern, so rgba(255,255,255,255) arrives as
 * -1 rather than as a value an `int` field could not hold.
 *
 * A value that does not parse is REPORTED on stderr and comes back 0. An empty
 * value is 0 with nothing said: an unstated key is not a malformed one.
 */
int
revconfig_parse_int(char const* str);

/**
 * The same grammar, for a value that has more than a number in it -- a zoom
 * band's `[<min>, <max>]`, say.
 *
 * Parses ONE expression off the front of `str`. Returns 1 and writes the value
 * and, when `out_end` is given, the first character not consumed; the caller
 * decides what may follow. Returns 0 without touching either when the text is
 * not an expression or the value does not fit 32 bits, and says nothing --
 * this is the form to probe with.
 */
int
revconfig_parse_int_expr(char const* str, char const** out_end, int* out_value);

/** Parse symbolic MiniMenuAction name or number (@see revconfig_parse_int). Returns 0 if unknown/empty. */
int
revconfig_parse_minimenu_action(char const* str);

/** Parse button_type= string (ok/toggle/select/close/continue/target) or number. */
int
revconfig_parse_button_type(char const* str);

/**
 * The band this client offers around a rest of `rest`, in fine units.
 *
 * One place, so the fallback a profile gets for an unstated band end and the
 * settings page's presets are the same arithmetic rather than two tables that
 * agree until one is edited.
 * @see REVCONFIG_CAMERA_ZOOM_CLOSEST_PCT for why it is a ratio.
 */
void
revconfig_camera_default_band(int rest, int* out_closest, int* out_furthest);

/**
 * Parse one `[role:…] match=` line into `out`.
 *
 *   slot(<region>[, <member>])   slot(chat_buttons, report)
 *   id(<expr>)                   id(2449)   id(if(553, 0))
 *   iface(<name>[, <child>])     iface(logout)
 *   clientcode(<expr>)           clientcode(205)
 *   cc(<anchor>, <sub_id>)       cc(iface(xpdrop), 4)
 *
 * where `<anchor>` is an `id()` or an `iface()`, and every `<expr>` is the
 * full integer-expression grammar (@see revconfig_parse_int).
 *
 * Returns 1 on success. Returns 0 and leaves `out` untouched otherwise, having
 * REPORTED the line on stderr: a matcher that does not parse must be loud,
 * because the alternative is a role that silently never resolves and a plugin
 * that quietly offers no verb on every world.
 */
int
revconfig_parse_role_matcher(char const* str, struct RevConfigRoleMatcher* out);

/**
 * Parse a `[role:…] derive=` line into a fact name and an optional argument:
 *
 *   <fact>                dialog_continue
 *   <fact>(<expr>)        button_type(6)
 *
 * `out_fact` is written trimmed; `*out_argument` is -1 when no `(<expr>)` was
 * stated. Returns 1 on success. Returns 0 and leaves both untouched otherwise,
 * having REPORTED the line on stderr -- same discipline as
 * revconfig_parse_role_matcher: a derive= line that does not parse must be
 * loud, not a role that silently never resolves.
 */
int
revconfig_parse_role_derive(
    char const* str, char* out_fact, size_t fact_cap, int* out_argument);

/**
 * `path` with `old_suffix` replaced by `new_suffix`, written into `out`
 * (`out_cap` bytes). `path` is never NULL -- a lane with no cache ini at all
 * is the CALLER's condition, both call sites already guard on it (`if(
 * cache_ini ) ...`) because `cache_ini` is legitimately optional there.
 * Returns NULL when `path` is empty, does not end in `old_suffix`, or the
 * result would not fit -- the caller's own missing-file handling (every
 * revconfig ini reader no-ops on a `fopen` that fails) takes it from there.
 *
 * The one place a lane's cache ini and a generated sibling are spelled as the
 * same stem: `client_revconfig_<rev>.ini` <-> `client_revconfig_<rev>_roles.gen.ini`
 * (REVCONFIG_CLIENT_ENTRY_SUFFIX, REVCONFIG_CLIENT_ROLES_SUFFIX)
 * (@see UITreeRoleLoad_LoadSources, RevConfigRefs_LoadSources).
 */
#define REVCONFIG_CLIENT_ENTRY_SUFFIX ".ini"
#define REVCONFIG_CLIENT_ROLES_SUFFIX "_roles.gen.ini"
char const*
revconfig_derive_sibling_path(
    char const* path,
    char const* old_suffix,
    char const* new_suffix,
    char* out,
    size_t out_cap);

/**
 * Parse a `[camera] controls=` comma-separated name list into a
 * REVCONFIG_CAMERA_CONTROL_* bitmask. `-1` when a name is not one of them.
 *
 * The list is the whole truth, not an addition: an empty value is a camera
 * with no player controls at all, which is a legal thing to want.
 */
int
revconfig_parse_camera_controls(char const* str);

#endif
