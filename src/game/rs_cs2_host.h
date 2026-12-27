#ifndef RS_CS2_HOST_H
#define RS_CS2_HOST_H

#include "cs2vm2/cs2vm2_host.h"
#include "game/cs2_text_template.h"
#include "game/rs_clan.h"
#include "game/rs_cs2_task_pool.h"
#include "game/rs_group_store.h"
#include "game/rs_clientop.h"
#include "game/rs_friends_chat.h"
#include "game/rs_entity_overlay.h"
#include "game/rs_highlight.h"
#include "input/torirs_keymap.h"
#include "ui/uitree.h"

#include <stdbool.h>
#include <stdint.h>

struct UITree;
struct UITreeHost;
struct CacheProvider;
struct InvManager;
struct VarPManager;
struct VarCManager;
struct RevConfigRefs;
struct RS_PlayerStats;
struct CS2VM2_Thread;
struct UITreeSceneBridge;
struct RS_WorldMapState;
struct TaskRunner;
struct RS_Social;
struct RS_Chat;
struct LootStore;
struct ToriRS_Component;

/*
 * Outbound social requests a CS2 script made.
 *
 * The friends panel's buttons are pure CS2: "Add Friend" runs the cache's own
 * onop, which opens a name prompt, and Enter runs clientscript 681, which calls
 * friend_add / ignore_del / chat_setfilter / chat_sendprivate. Each of those
 * has to reach the server, and this host has no network pointer — so the
 * request is parked here and the App drains it on the next tick, which is the
 * shape `logout_requested` and `close_modal_requested` already use. Unlike
 * those two these carry arguments, and more than one can arrive in a tick
 * (script 681 sends a CHAT_SETMODE and a private message in a single run), so
 * it is a small queue rather than a flag.
 */
enum RS_CS2SocialSendKind
{
    RS_CS2_SOCIAL_SEND_NONE = 0,
    RS_CS2_SOCIAL_SEND_FRIEND_ADD,
    RS_CS2_SOCIAL_SEND_FRIEND_DEL,
    RS_CS2_SOCIAL_SEND_IGNORE_ADD,
    RS_CS2_SOCIAL_SEND_IGNORE_DEL,
    RS_CS2_SOCIAL_SEND_CHAT_SETMODE,
    RS_CS2_SOCIAL_SEND_MESSAGE_PRIVATE,
    RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC,
    RS_CS2_SOCIAL_SEND_CHEAT,
    /** RESUME_COUNTDIALOG (3104) — not social, and neither is CHEAT above.
     *  What this queue actually is, and has been since CHEAT joined it, is
     *  "outbound packets a CS2 script asked for": the one thing they share is
     *  that the CS2 host has no socket. The number rides in `text` because
     *  that is the form the opcode pops it in. */
    RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG,
    /* The other dialog resumes (3105, 3106, 3114, 3115): `text`, `text`,
     * `long_value` and `values[0]` (the obj). */
    RS_CS2_SOCIAL_SEND_RESUME_NAMEDIALOG,
    RS_CS2_SOCIAL_SEND_RESUME_STRINGDIALOG,
    RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG_LONG,
    RS_CS2_SOCIAL_SEND_RESUME_OBJDIALOG,
    /* opplayer (3107): values[0] the op, values[1] the player's slot. */
    RS_CS2_SOCIAL_SEND_OPPLAYER,
    /* bug_report (3116): `text` the description, `text2` the instructions,
     * values[0] the template. */
    RS_CS2_SOCIAL_SEND_BUG_REPORT,
    /* chat_sendabusereport (5002): `name`, values[0] the wire rule (rule - 1),
     * values[1] the mute flag. */
    RS_CS2_SOCIAL_SEND_ABUSE_REPORT,
    /* Friends chat and clans (36xx / 38xx). `name` the player, values[0] the
     * clan index, values[1] the member slot, values[2] the muted flag or the
     * friends-chat rank. */
    RS_CS2_SOCIAL_SEND_FRIENDCHAT_JOIN,
    RS_CS2_SOCIAL_SEND_FRIENDCHAT_LEAVE,
    RS_CS2_SOCIAL_SEND_FRIENDCHAT_KICK,
    RS_CS2_SOCIAL_SEND_FRIENDCHAT_SETRANK,
    RS_CS2_SOCIAL_SEND_CLAN_KICKUSER,
    RS_CS2_SOCIAL_SEND_CLAN_ADDBANNED,
    RS_CS2_SOCIAL_SEND_CLAN_SETMUTED,
    /* A clan delta was missing its base: values[0] the clan index. */
    RS_CS2_SOCIAL_SEND_CLANCHANNEL_FULL_REQUEST,
    RS_CS2_SOCIAL_SEND_CLANSETTINGS_FULL_REQUEST,
};

#define RS_CS2_HOST_SOCIAL_SEND_MAX 8

#define RS_CS2_HOST_SOCIAL_NAME_LEN 32
/* A bug report's two fields are each accepted up to 500 characters. */
#define RS_CS2_HOST_SOCIAL_TEXT_LEN 501

#define RS_CS2_STOCKMARKET_SLOTS 8

/* One Grand Exchange offer (the client's class345). All zero is the empty
 * offer every slot starts as. */
struct RS_CS2StockmarketOffer
{
    int status; /* signed byte: & 7 the state, & 8 set for a sell offer */
    int obj;
    int price;
    int count;
    int completed_count;
    int completed_gold;
};

/* One trading-post offer (the client's class371). */
struct RS_CS2TradingPostOffer
{
    char name[RS_CS2_HOST_SOCIAL_NAME_LEN];
    char previous_name[RS_CS2_HOST_SOCIAL_NAME_LEN];
    int world;
    int64_t time_ms; /* server clock, g8 */
    int price;       /* the first g4 */
    int count;       /* the second g4 */
};

/*
 * The trading-post offer list UPDATE_TRADINGPOST fills (the client's class354,
 * Statics.field4992) and the 3914-3926 commands sort and read. `present` false
 * is the client's null list. The clock offset outlives the list, as the
 * client's static does.
 */
struct RS_CS2TradingPost
{
    bool present;
    int obj;
    bool sell;
    struct RS_CS2TradingPostOffer* offers;
    int count;
    int cap;
    /* local monotonic ms minus the server's, taken when the list arrived */
    int64_t clock_offset_ms;
};

/* Pending IF_CALLONRESIZE requests. 16 is well past what this cache asks for —
 * the seventeen call sites are all one-per-script and the longest chain a
 * listener starts is two deep — and the queue reports an overflow rather than
 * dropping quietly, because a panel that never ran its own builder is a blank
 * panel with no other symptom. */
#define RS_CS2_HOST_CALL_ON_RESIZE_MAX 16

/* Pending CC_TRIGGEROP requests. Same shape and reasoning as
 * RS_CS2_HOST_CALL_ON_RESIZE_MAX above — one queued pair per call site. */
#define RS_CS2_HOST_TRIGGER_OP_MAX 16

/* Pending IF_SCRIPT_TRIGGER → IF_BUTTON1 sends. One click synthesizes one
 * packet; 16 matches the other deferred queues. */
#define RS_CS2_HOST_TRIGGEROPLOCAL_MAX 16

/*
 * Pending sound requests from scripts.
 *
 * Deeper than the other deferred queues because sound is bulk: a single tab
 * switch can fire several interaction sounds, and one bake of a busy interface
 * more. Dropping a UI click sound is not fatal, but the whole point of the
 * queue is that the common case never reaches the limit.
 */
#define RS_CS2_HOST_SOUND_MAX 64

/** Settings-panel row uses buffered for the App between two frames. A person
 *  cannot click eight rows in one frame; the depth is for a frame that stalls,
 *  not for a burst. */
#define RS_CS2_HOST_SETTINGS_ACTIONS_MAX 8

/** What a settings mirror entry writes (`settings_mirror_kind`). */
#define RS_CS2_SETTINGS_MIRROR_VARBIT 0
#define RS_CS2_SETTINGS_MIRROR_VARP 1

/** Colour rows the panel is expected to hold at once. The rev-239 cache's read
 *  hub (script_4181) switches on 49 setting ids across every category; this is
 *  that with headroom, and a row past it is refused and logged rather than
 *  evicting one that is on screen. */
#define RS_CS2_HOST_SETTINGS_COLOURS_MAX 96

/** Number-input rows the panel is expected to hold at once. Sized the same way
 *  as the colour table above, against the same read hub's switch. */
#define RS_CS2_HOST_SETTINGS_NUMBERS_MAX 64

/** `clientclock` ticks per GAME tick: 600 ms of 20 ms logic ticks. The
 *  conversion between the wire's game-tick durations and the clock every cache
 *  script counts in. */
#define RS_CS2_HOST_CLOCKS_PER_TICK 30

/* Cache script option ids used by interface 116's audio panel, plus the one
 * game option that is not audio: "hide roofs", which GETREMOVEROOFS /
 * SETREMOVEROOFS (3111/3112) name directly and which the world render reads. */
#define RS_CS2_GAMEOPTION_HIDE_ROOFS 1
#define RS_CS2_GAMEOPTION_MUSIC_VOLUME 7
#define RS_CS2_GAMEOPTION_SOUND_VOLUME 8
#define RS_CS2_GAMEOPTION_AREA_VOLUME 9
#define RS_CS2_DEVICEOPTION_MASTER_VOLUME 19
/* "Title music disabled": the title screen's music button, persisted with the
 * rest of the device options (SET/GETTITLESCREENSOUND read it inverted). */
#define RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED 4
/* All Settings > Display: "Interface scaling mode". The cache's enum_4033
 * stores these values directly in device option 15. */
#define RS_CS2_DEVICEOPTION_UI_SCALE_MODE 15

/**
 * The Display panel's "Limit Framerate" row, in frames per second.
 *
 * Written by the cache's own script chain -- the dropdown runs
 * `~torirs_fps_cap_set`, which sets BOTH of these to the chosen rate (15, 20,
 * 30, 60) or to 999 for Unlimited, and `~torirs_fps_cap_index` reads option 5
 * back to draw the current choice. Zero, the untouched default, is also
 * unlimited.
 *
 * Two options because the reference caps the foreground and the background
 * separately. Only the first is honoured here; the second is stored so the
 * scripts read back what they wrote.
 */
#define RS_CS2_DEVICEOPTION_FPS_CAP 5
/** The scene's draw distance in tiles, 25..90 (DEVICEOPTION_GETRANGE). */
#define RS_CS2_DEVICEOPTION_DRAW_DISTANCE 14
#define RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND 26

/**
 * Worker thread OFF: 1 keeps every job off the platform's worker thread
 * (platform/platform_worker_thread.h) -- task conversations, the IO
 * executor's decompression -- and runs it on the game thread; 0 (the
 * default, so an untouched store means "on") lets them go to it. Client-owned
 * and persisted. Applied at the next pump without a restart: a conversation
 * already on the thread starts again inline, as a frame-locked run's does
 * (App_WorkerThreadAllowed). Stored inverted so the default is the zero.
 */
#define RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF 38

/**
 * Telemetry OFF: the Client Settings page's Telemetry toggle, the runtime
 * master of src/telemetry/telemetry.h. 0 (the default, an untouched store)
 * is on. Client-owned and persisted; applied at boot once the preferences are
 * read, unless the environment set the master for this run (TORIRS_TELEMETRY,
 * which the web page sets for ?telemetry=0) -- that wins for the run and is
 * never written back. Stored inverted so the default is the zero.
 */
#define RS_CS2_DEVICEOPTION_TELEMETRY_OFF 39

/**
 * What a phone caps at until the player says otherwise.
 *
 * Seeded into the option above at boot, not applied beside it, so the value
 * the pacer honours and the value the Settings menu reads back are the same
 * number -- and so it persists into preferences.ini like any other choice the
 * player could have made. @see the seed in app_boot.c.
 *
 * Why cap at all on a device that could run faster: BATTERY, which is what
 * the row's own tooltip says ("Reducing this can increase your battery
 * life"). Measured on the XT1060, same scene, frame thread and audio thread
 * together: uncapped 948 CPU-ms per second against 479 capped at 20. Half the
 * CPU for a frame rate a phone is content with.
 *
 * NOT thermal throttling. That was the first explanation and it did not
 * survive being checked: at 40.4 C under load this device still reaches and
 * holds its full 1728 MHz, with scaling_max_freq unreduced on both cores. A
 * cap does not rescue a clock that was never lowered.
 *
 * And it costs something, which is worth stating where the number is set. Per
 * DRAWN frame the client does more work capped than uncapped -- 22.6 ms
 * against 16.2 on the frame thread -- because each frame spans ~2.6 world
 * ticks instead of ~0.85, and because a thread that idles 50 ms between
 * frames starts cold. Only ~0.4 ms of that is the catch-up itself (CS2
 * scripts, Js5ClientTick); the rest is a near-uniform 1.3-1.4x across every
 * function on the thread, UI-tree walks included, whose work cannot depend on
 * elapsed time. Fewer, fatter frames: the total is still half.
 *
 * IT MUST BE A VALUE THE ROW CAN SHOW. The cache's own
 * `[proc,torirs_fps_cap_index]` maps this option back to a dropdown index to
 * draw the current choice, and it buckets by `<=`: 15, 20, 30, 60, else
 * Unlimited (enum_3504, rows "15 fps".."Unlimited"; the setter is
 * `[clientscript,torirs_fps_cap_set]`). A default of 25 would therefore cap
 * the client at 25 while the Settings menu said "30 fps" -- a setting lying
 * about itself. 20 is a row, so the menu and the pacer agree, and the lower
 * budget (50 ms against ~17 ms of work) is the steadier one thermally.
 */
#define RS_CS2_MOBILE_DEFAULT_FPS_CAP 20
#define RS_CS2_UI_SCALE_MODE_NEAREST 0
#define RS_CS2_UI_SCALE_MODE_LINEAR 1
#define RS_CS2_UI_SCALE_MODE_BICUBIC 2
/* "Interface scaling" (All Settings > Display). The row is built by cache
 * script_3850 and applied by script_3967 case 79 -> script_3054, whose whole
 * body is `deviceoption_set(27, max(~script3333, min(400, v)))`; the label
 * comes back through script_9116 case 79 -> `deviceoption_get(27)` rendered as
 * "<n>%". So the id is a PERCENTAGE and its domain is stated by the script,
 * not by us: ~script3333 is 100 on desktop (175 on mobile) and the ceiling is
 * 400.
 *
 * It is not in the rev-239 Java client's device-option table (deob class64
 * lists ids -1/2/3/4/5/6/14/19/22 and throws "Unrecognized device option" for
 * anything else) — the row is gated behind ~script100, which is true only for
 * the enhanced/mobile client types, and this client reports clienttype 10.
 * There is therefore no reference implementation to copy; the semantics below
 * are the ones the scripts state. */
#define RS_CS2_DEVICEOPTION_UI_SCALE 27
#define RS_CS2_UI_SCALE_MIN 100
#define RS_CS2_UI_SCALE_MAX 400

/*
 * Client scaling: how the frame is placed in the window and how many pixels it
 * is rendered at. @see platform/client_scale.h, which states how these combine
 * with interface scaling.
 *
 * CLIENT-owned ids. No cache has a row for any of them -- OldSchool offers
 * interface scaling and its filter and nothing else -- and no cache script
 * touches 30..63, so these cannot collide with a script's write.
 */
/** 0 keep aspect, 1 integer, 2 stretch (enum ClientScaleFit). */
#define RS_CS2_DEVICEOPTION_CLIENT_FIT 30
/** Pixel limit, height half: tallest render buffer in pixels; 0 is no limit.
 *  With 35 it is a resolution the player picks as one value. */
#define RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT 31
/* 32 was the pixel limit's policy, retired: the limit always caps the
 * pixels. Not persisted, so a stored `32=` line is dropped on the next save. */
/** Filter for the finished frame: 0 same as option 15, else option-15 value + 1. */
#define RS_CS2_DEVICEOPTION_OUTPUT_FILTER 33
/** HighDPI: RS_CS2_HIGH_DPI_*. 0 is the lane's own choice, resolved by the
 *  App (App_SetHighDpiAuto), so a stored preference never pins one lane's
 *  default onto every other lane that shares the file. */
#define RS_CS2_DEVICEOPTION_HIGH_DPI 34
/** Pixel limit, width half: widest render buffer in pixels; 0 is no limit. */
#define RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH 35
#define RS_CS2_CLIENT_FIT_MAX 3
#define RS_CS2_MAX_PIXEL_HEIGHT_MIN 360
#define RS_CS2_MAX_PIXEL_HEIGHT_MAX 4320
#define RS_CS2_MAX_PIXEL_WIDTH_MIN 640
#define RS_CS2_MAX_PIXEL_WIDTH_MAX 7680
#define RS_CS2_HIGH_DPI_AUTO 0
/* The rest are enum ClientScaleHighDpi + 1. A stored value past the max (the
 * retired "match display" was 2 of 3) clamps to window points. */
#define RS_CS2_HIGH_DPI_DEVICE_PIXELS 1
#define RS_CS2_HIGH_DPI_WINDOW_POINTS 2
#define RS_CS2_HIGH_DPI_MAX 2
#define RS_CS2_OUTPUT_FILTER_SAME_AS_INTERFACE 0
#define RS_CS2_OUTPUT_FILTER_MAX 3

/**
 * The renderer the player picked: 0 is the launch's own choice (the manifest's
 * or the command line's renderer flag), otherwise enum ToriRS_RendererKind + 1.
 * Client-owned and persisted like 30..35, but a launch that names a renderer
 * flag starts with that renderer anyway (RS_CS2Host_RendererRequest). Read by
 * main.c at a frame boundary,
 * which restarts the renderer when it names one that is not running; what is
 * actually running is RS_CS2Host::renderer_active.
 */
#define RS_CS2_DEVICEOPTION_RENDERER 36
#define RS_CS2_RENDERER_LAUNCH_DEFAULT 0
#define RS_CS2_RENDERER_MAX 23

/**
 * Dual-core: 1 runs the world's per-model stage (pose, cull, projection,
 * pick, face sort) on a second CPU core, 0 (the default) on the frame thread.
 * Client-owned and persisted like 36. Honoured only by the renderers that
 * have the lane -- Android's OpenGL ES 2 and OpenGL ES 3 painters (kinds 3
 * and 11) -- and there at the next frame, without a restart: the lane wraps
 * the running renderer (platform_androidarmv7_renderer_dualcore.h). Every
 * other renderer ignores it, so one preferences file serves every lane.
 * A launch flag (--gles2-dualcore, --gles3-dualcore) turns it on for that
 * launch whatever this says.
 *
 * NOT the Worker thread setting (RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF): that
 * is the platform's worker, which world rebuilds and decompression use; this
 * is the renderer lane's own stage thread. They meet in one place: while a
 * world rebuild runs on the platform worker the lane draws inline
 * (WorldRebuildJob_Threaded), so with the Worker thread off the lane is
 * never held.
 */
#define RS_CS2_DEVICEOPTION_DUAL_CORE 37

/* Setting-struct params the panel itself reads, and this client reads with it.
 * `param_1078` is the row KIND -- 9 is the colour row -- and 1077 / 1086 / 1230
 * are that row's setting id, its title and the swatch it shows before anyone
 * has picked one. */
#define RS_CS2_PARAM_SETTING_ID 1077 /* engine-id param param_1077 */
#define RS_CS2_PARAM_SETTING_KIND 1078 /* engine-id param param_1078 */
#define RS_CS2_PARAM_SETTING_LABEL 1086 /* engine-id param param_1086 */
#define RS_CS2_PARAM_SETTING_COLOUR_DEFAULT 1230 /* engine-id param param_1230 */
/* The number-input row's own two words: the unit it draws after a value above
 * one ("gp"), and what it draws instead of a zero ("Off"). */
#define RS_CS2_PARAM_SETTING_NUMBER_SUFFIX 1112 /* engine-id param param_1112 */
#define RS_CS2_PARAM_SETTING_NUMBER_ZERO 1113 /* engine-id param param_1113 */
#define RS_CS2_SETTING_KIND_COLOUR 9

/**
 * One entry of a tile's ground-item pile.
 *
 * The reference's `ClientObj`, less the fields no script asks for. The two
 * clocks are DEADLINES in `client_clock` units or -1 ("the server never
 * said") -- the ops turn them into the remaining GAME ticks the cache counts
 * in, which is the one conversion this struct exists to keep in one place.
 */
struct RS_CS2GroundObj
{
    int obj_id;
    int count;
    int public_clock;
    int despawn_clock;
    /** OBJ_ADD's ownershipType, what OBJ_OWNER (6863) answers: 0/1 public or
     *  mine, 2 someone else's, 3 a group ironman's. */
    int owner;
    /** OBJ_ADD's neverBecomesPublic: the pile stays private for its whole
     *  life, so `_6862` says no however far the public clock has run. */
    int never_becomes_public;
};

/**
 * A number-input row's field, clicked.
 *
 * The numeric twin of RS_CS2SettingsColourRequest: everything the App needs to
 * put an entry box on screen and write the answer back. `param_1112` and
 * `param_1113` are the row's own suffix and its zero-word ("Off"), which the
 * panel draws beside the number and which an entry box has to echo if the two
 * are not to disagree about what is being typed.
 */
struct RS_CS2SettingsNumberRequest
{
    /** `param_1077`, the id every settings hub switches on. */
    int setting_id;
    /** The varp holding the value, or -1 when the read hub never named one. */
    int varp_id;
    /** What the varp holds now. */
    int value;
    /** The component the op was dispatched on, so the box can open beside the
     *  field instead of in the middle of the screen. -1 when unknown. */
    int component_id;
    /** `param_1086`, the row's own title. */
    char label[64];
    /** `param_1112`, the unit drawn after a value above one ("gp"). */
    char suffix[32];
    /** `param_1113`, what the row draws instead of a zero ("Off"). */
    char zero_label[32];
};

/**
 * A colour row's swatch, clicked.
 *
 * Everything the App needs to put a picker on screen and write the answer
 * back, resolved here because this is the side that can see the cache: the
 * struct behind the row is loaded (the panel read its title out of it to draw
 * the row) and the varp behind it was learned when the row was built.
 */
struct RS_CS2SettingsColourRequest
{
    /** `param_1077`, the id every settings hub switches on. */
    int setting_id;
    /** The varp holding `colour + 1`, or -1 when the read hub never named one
     *  -- which is a row this client cannot write, and is said so out loud
     *  rather than written to varp -1. */
    int varp_id;
    /** Current value as 0xRRGGBB: the varp less one, or `default_colour` when
     *  the varp is 0, which is what "never chosen" is stored as. */
    int colour;
    /** `param_1230`, the swatch the panel draws before anyone picks. */
    int default_colour;
    /** The component the op was dispatched on, so a picker can open beside the
     *  swatch instead of in the middle of the screen. -1 when unknown. */
    int component_id;
    /** `param_1086`, the row's own title ("Tile highlight colour"). */
    char label[64];
};

/* Settings-panel setting ids (struct param_1077), as switched on by the cache's
 * settings hubs script_3962 (read) and script_3967 (apply). Only the ones this
 * client has to recognise by name are listed. */
#define RS_CS2_SETTING_CLIENT_LAYOUT 12
#define RS_CS2_SETTING_UI_SCALE 79
#define RS_CS2_SETTING_UI_SCALE_MODE 169
#define RS_CS2_OPTION_MAX 64

/**
 * The two option tables.
 *
 * There is no third one: CLIENTOPTION_GET/SET (3209/3210) is the *generic*
 * form, and the reference resolves its id against the device table first and
 * the game table second (rev-239 deob, Statics 3209/3210 — `class64` device
 * options, `class67` game options). A private third table would silently
 * swallow a script that sets a volume through the generic op and reads it back
 * through GAMEOPTION_GET. See RS_CS2Host_ClientOptionKind.
 */
enum RS_CS2OptionKind
{
    RS_CS2_OPTION_GAME = 0,
    RS_CS2_OPTION_DEVICE = 1,
    RS_CS2_OPTION_KIND_COUNT = 2
};

/* Backing varps used by interface 116. Its mute icons write these without
 * calling GAMEOPTION_SET / DEVICEOPTION_SET. */
#define RS_CS2_VARP_MUSIC_VOLUME 168 /* engine-id varp varp_option_music */
#define RS_CS2_VARP_SOUND_VOLUME 169 /* engine-id varp varp_option_sounds */
#define RS_CS2_VARP_AREA_VOLUME 872 /* engine-id varp varp_option_areasounds */
#define RS_CS2_VARP_MASTER_VOLUME 3796 /* engine-id varp varp_option_master_volume */
#define RS_CS2_VARP_AREA_OVERRIDE_ENABLED 5588 /* engine-id varp varp_areasounds_override */
#define RS_CS2_VARP_AREA_OVERRIDE_VOLUME 5589 /* engine-id varp varp_option_areasounds_override */

/** Complete audio-settings snapshot, in the interface's 0..100 domain. */
struct RS_CS2AudioSettings
{
    int master;
    int music;
    int sounds;
    int area_sounds;
};

struct RS_CS2SocialSend
{
    int kind; /* enum RS_CS2SocialSendKind */
    /** Target player: the four list ops and MESSAGE_PRIVATE. */
    char name[RS_CS2_HOST_SOCIAL_NAME_LEN];
    /** Message body: MESSAGE_PRIVATE, MESSAGE_PUBLIC and CHEAT. */
    char text[RS_CS2_HOST_SOCIAL_TEXT_LEN];
    /** public / private / trade: CHAT_SETMODE only. */
    int modes[3];
    /** Packed colour/effect the line is spoken in: MESSAGE_PUBLIC only. High
     *  byte colour, low byte effect. */
    int colour_effect;
    /** A second text: BUG_REPORT's instructions. */
    char text2[RS_CS2_HOST_SOCIAL_TEXT_LEN];
    /** Per-kind integer arguments; see enum RS_CS2SocialSendKind. */
    int values[4];
    /** RESUME_COUNTDIALOG_LONG's amount. */
    int64_t long_value;
};

/* The draw-player-names mask (SETDRAWPLAYERNAMES_*, 3120..3124). */
#define RS_CS2_DRAW_NAMES_FRIENDS 1
#define RS_CS2_DRAW_NAMES_CLAN 2
#define RS_CS2_DRAW_NAMES_OTHERS 4
#define RS_CS2_DRAW_NAMES_SELF 8

/* Which components receive key events (SETKEYINPUTMODE_*, 3136..3140). */
enum RS_CS2KeyInputMode
{
    RS_CS2_KEY_INPUT_ALL = 0,
    RS_CS2_KEY_INPUT_NONE = 1,
    RS_CS2_KEY_INPUT_INTERFACE = 2,
    RS_CS2_KEY_INPUT_COMPONENT = 3,
};

#define RS_CS2_SIDEBAR_SLOTS 2
#define RS_CS2_CLIENT_STAT_COUNT 25
#define RS_CS2_CLIENT_STRING_LEN 256

/*
 * Client state the 31xx-33xx clientscript commands set and read that is not an
 * option-table entry (hide-username, title music, brightness and draw distance
 * are: device options 2, 4, 6 and 14). Written by the commands in
 * rs_cs2_client_ops.c; the renderer, input and login code read it. Fields the
 * server or the platform supply are mirrored in by the App.
 */
#define RS_CS2_OBJUNLOCK_WORDS 2048

/*
 * What a minimenu row IS, as the native client classes it (osclient 216,
 * jag::oldscape::minimenu::OpProperty; the masks per op are MinimenuOps'
 * constructor). A row carries several: an npc's "Talk-to" is VISUAL|ENTITY,
 * its Examine VISUAL|ENTITY|EXAMINE, a player's op VISUAL|ENTITY|PLAYER,
 * "Walk here" WALK alone, a client op (clientop_*_set) ENTITY|GLOBAL and the
 * tile's GLOBAL alone. The Minimenu filters settings name the same ten in the
 * same order ("Disable entity options", "Disable walk option", ...).
 */
enum RS_MinimenuProperty
{
    RS_MINIMENU_PROP_VISUAL = 0,
    RS_MINIMENU_PROP_TARGET,
    RS_MINIMENU_PROP_ENTITY,
    RS_MINIMENU_PROP_INTERFACE,
    RS_MINIMENU_PROP_WALK,
    RS_MINIMENU_PROP_GLOBAL,
    RS_MINIMENU_PROP_PLAYER,
    RS_MINIMENU_PROP_USE,
    RS_MINIMENU_PROP_CANCEL,
    RS_MINIMENU_PROP_EXAMINE,
    RS_MINIMENU_PROP_COUNT,
};

/*
 * A property's mode, the one enum the add, block and priority tables share
 * (Minimenu::IsPropertyBlocked / IsPropertyAddable): 0 always, 1 never, 2
 * while Shift is down, 3 while it is not. "Shift" there is the key OR the
 * simulated shift a script switches on (3127), which is how a phone holds it.
 */
enum RS_MinimenuMode
{
    RS_MINIMENU_MODE_ALWAYS = 0,
    RS_MINIMENU_MODE_NEVER = 1,
    RS_MINIMENU_MODE_SHIFT = 2,
    RS_MINIMENU_MODE_NOT_SHIFT = 3,
    RS_MINIMENU_MODE_COUNT,
};

struct RS_CS2ClientState
{
    bool middle_mouse_camera;        /* 3110: the middle button drives the camera */
    bool show_mouseover_text;        /* 3118: the top-left "Walk here" line */
    bool render_self;                /* 3119: draw the local player */
    int draw_player_names;           /* 3120..3124: RS_CS2_DRAW_NAMES_* mask */
    bool show_mouse_cross;           /* 3125: the click feedback, cross or tap */
    /*
     * 3130 setfeedbacksprite(sprite, fade): the pack the click feedback draws
     * (Jagex Minimenu::SetFeedbackSprite). The cache's toplevel_init picks it:
     * `cross` (299) on a desktop toplevel, clickcircle_filled (1625) -- or its
     * yellow-only twin (4351) while the interact highlight is on -- on the
     * phone's. -1 until a script names one; `feedback_scene` is the pack's
     * scene entry once it is resident, -1 before.
     */
    int feedback_sprite;
    int feedback_scene;
    bool feedback_fade;              /* 3130: fade the frames out over the life */
    bool feedback_popup_text;        /* 3131: "<op> <target>" beside an op tap */
    bool show_loading_messages;      /* 3126: the "Loading - please wait." box */
    bool simulated_shift;            /* 3127/3128 */
    /* 7461 / 7462 / 7464: enum RS_MinimenuMode per enum RS_MinimenuProperty.
     * A row is dropped when any property it has is BLOCKED (block mode ALWAYS,
     * or the shift modes), and offered only when one of them is ADDABLE. */
    unsigned char minimenu_add_mode[RS_MINIMENU_PROP_COUNT];
    unsigned char minimenu_block_mode[RS_MINIMENU_PROP_COUNT];
    unsigned char minimenu_priority_mode[RS_MINIMENU_PROP_COUNT];
    int freecam_speed;               /* 3129: free camera step, shift up */
    int freecam_speed_shift;         /* 3129: free camera step, shift held */
    int key_input_mode;              /* 3136..3140: enum RS_CS2KeyInputMode */
    int key_input_target;            /* the interface or component id */
    bool remember_username;          /* 3143/3144 */
    bool forget_saved_username;      /* set when remembering is turned off */
    bool rt7_enabled;                /* 3223/3227 */
    bool rt7_hd;                     /* 3224/3225 */
    bool follower_ops_low_priority;  /* 6512 */
    int sidebar_width[RS_CS2_SIDEBAR_SLOTS]; /* 6231/6232, 0 = released */
    /* 3113: a url waiting for the platform to open; "" when none. */
    char pending_open_url[RS_CS2_HOST_SOCIAL_TEXT_LEN];
    /* Mirrored by the App. */
    int loading_percent;             /* 3153 */
    int preload_progress;            /* 3154, out of 10000 */
    bool preload_progress_done;
    int reboot_timer_cycles;         /* 3317 */
    char reboot_message[RS_CS2_CLIENT_STRING_LEN]; /* 3334 */
    char server_string_3333[RS_CS2_CLIENT_STRING_LEN];
    bool player_moderator;           /* 3323 */
    int world_flags;                 /* 3324 */
    int platform_type;               /* 6527: 5 under a launcher session, else 0 */
    int64_t last_input_ms;           /* 3328/3329, -1 before any input */
    int64_t now_ms;
    /* 3328: the era's idle-logout timeout (features idle_logout_cycles), in
     * ms. The frame loop writes it, and last_input_ms, from the frame
     * clock's idle timer every frame. */
    int64_t idle_timeout_ms;
    int stat_unknown[RS_CS2_CLIENT_STAT_COUNT]; /* 3332 */
};

void
RS_CS2ClientState_Init(struct RS_CS2ClientState* state);

void
RS_CS2ClientState_Free(struct RS_CS2ClientState* state);

/** A CC_TRIGGEROP request: which component's on_op to run, and the op index
 *  to report to it as event_opindex. */
struct RS_CS2TriggerOp
{
    int component_id;
    struct UITreeNodeRef ref;
    int op_index;
};

/**
 * A sound a script asked for, waiting for the App to play it.
 *
 * Queued rather than played inline for the same reason as the other host
 * requests: this is reached from inside a running CS2 script, which has no
 * business touching the audio queue mid-execution -- and a script that yields
 * and rolls back should not have already made a noise.
 */
struct RS_CS2Sound
{
    /** enum RS_CS2SoundKind. */
    int kind;
    int id;
    int secondary_id;
    int loops;
    /** Client cycles, as the scripts carry them; converted where it is played. */
    int delay;
    int fade_out_delay;
    int fade_out_speed;
    int fade_in_delay;
    int fade_in_speed;
};

enum RS_CS2SoundKind
{
    RS_CS2_SOUND_SYNTH = 0,
    RS_CS2_SOUND_SONG,
    RS_CS2_SOUND_JINGLE,
    RS_CS2_SOUND_SONG_WITHSECONDARY,
};

/** Which server-settable field a script wrote (RS_CS2Host.if_written). */
enum RS_CS2IfWrite
{
    RS_CS2_IF_WRITE_HIDE = 0,
    RS_CS2_IF_WRITE_TEXT,
    RS_CS2_IF_WRITE_COLOUR,
};

/** Deferred native IF_SCRIPT_TRIGGER; own strings after the VM returns. */
struct RS_CS2TriggerOpLocal
{
    int component_id;
    struct UITreeNodeRef ref;
    int sub;
    int crc;
    int child;
    char signature[17];
    int values[16];
    char strings[16][256];
};

/*
 * How many components may register a transmit hook at once.
 *
 * 128 was not enough, and the way it failed is the reason these are 512 now.
 * The rev-230 gameframe alone registers **131** distinct var-transmit hooks
 * before any panel is open (measured, not estimated). So the *next* panel to
 * mount got NULL out of `rs_cs2_acquire_var_transmit_hook` and its
 * `if_setonvartransmit` was dropped on the floor: the Tool Leprechaun's store
 * drew perfectly, its counts were right at mount, and then nothing on it ever
 * updated again — the panel showed 0/100 for a rake the player had just
 * deposited, while the sidebar beside it (whose hooks are *inv* transmits, a
 * different table with room left) updated correctly.
 *
 * That is the exact failure class docs/archive/2026-07/REV230_UI_BLANK_PANELS.md §0 is about:
 * the client silently dropped part of a script's data and let the script carry
 * on. Overflow now says so once per table as well (see the acquire functions),
 * because a cap that is reached quietly is a cap that gets diagnosed as a
 * missing packet.
 */
#define RS_CS2_HOST_INV_TRANSMIT_HOOK_MAX 512
#define RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX 512
/*
 * A hook's trigger list has no ceiling.
 *
 * It had one, 32, and the cut was silent. The quest list registers ONE
 * var-transmit hook naming ~270 quest varps (script 1340); the client kept the
 * first 32, mostly free-to-play quests, so starting Gertrude's Cat (varp 180,
 * the 68th) left the list white until something else redrew it (2026-12-02).
 *
 * Every hook's list is the host's interned copy (struct RS_CS2TriggerLists):
 * sorted, without duplicates, kept once however many hooks name it, alive for
 * the host's lifetime. A hook borrows it, so the hook records stay plain data
 * (memset, struct copy, checkpoint copy) and nothing is owned per hook.
 * Matching is a binary search (RS_CS2_TriggersContain).
 */
/** Var ids remembered per tick for transmit-hook matching; past this the tick
 *  degrades to "every hook re-runs" (correct, just not selective). */
#define RS_CS2_HOST_VAR_CHANGED_MAX 64
/** How many changes back a listener can still be told WHICH ids changed: the
 *  reference's ring size. Further behind than this, it is simply due. */
#define RS_CS2_HOST_CHANGE_RING 32
/* Must match CS2VM_HostRequest_IF_SetOnInvTransmit.int_args — the copy below is
 * a sizeof(dest) memcpy, so the two cannot differ. */
#define RS_CS2_HOST_TRANSMIT_INT_ARG_MAX CS2VM_SETON_INT_ARG_MAX

struct RS_CS2InvTransmitHook
{
    int component_id;
    struct UITreeNodeRef ref;
    int script_id;
    int int_args[RS_CS2_HOST_TRANSMIT_INT_ARG_MAX];
    int int_arg_count;
    /** String args by arg position (see CS2VM_HostRequest str_arg_mask docs).
     *  Replayed into the hook script's string locals on dispatch. */
    uint64_t str_arg_mask;
    int str_arg_count;
    char str_args[CS2VM_SETON_STR_ARG_MAX][CS2VM_SETON_STR_ARG_LEN];
    /** The host's interned list (RS_CS2Host::trigger_lists): sorted, no
     *  duplicates, borrowed. NULL with trigger_count 0 = any change. */
    int const* trigger_ids;
    int trigger_count;
    /** inv_change_serial this hook last fired for (0 = never fired). Hooks fire
     *  once when first dispatched visible, then only when the serial advances
     *  (TS parity: node.lastChangedInvCount vs cycles.changedInvCount). */
    uint32_t last_seen_serial;
    /** A matching container changed while this hook was hidden. An unhide pass
     *  resumes only hooks carrying this bit, not every globally stale hook. */
    uint8_t pending_unhide;
};

struct RS_CS2VarTransmitHook
{
    int component_id;
    struct UITreeNodeRef ref;
    int script_id;
    int int_args[RS_CS2_HOST_TRANSMIT_INT_ARG_MAX];
    int int_arg_count;
    /** String args by arg position (see CS2VM_HostRequest str_arg_mask docs). */
    uint64_t str_arg_mask;
    int str_arg_count;
    char str_args[CS2VM_SETON_STR_ARG_MAX][CS2VM_SETON_STR_ARG_LEN];
    /** The host's interned list (RS_CS2Host::trigger_lists): sorted, no
     *  duplicates, borrowed. NULL with trigger_count 0 = any change. */
    int const* trigger_ids;
    int trigger_count;
    /** var_change_serial this hook last fired for (0 = never fired). */
    uint32_t last_seen_serial;
    /** A matching varp changed while this hook was hidden. */
    uint8_t pending_unhide;
};

/*
 * Stat-transmit hooks are the third channel of the same reactive loop as inv
 * and var, and the struct is deliberately the same shape as the other two: a
 * component, a script, its captured args, the stat ids that trigger it, and the
 * serial it last fired for.
 */
struct RS_CS2StatTransmitHook
{
    int component_id;
    struct UITreeNodeRef ref;
    int script_id;
    int int_args[RS_CS2_HOST_TRANSMIT_INT_ARG_MAX];
    int int_arg_count;
    uint64_t str_arg_mask;
    int str_arg_count;
    char str_args[CS2VM_SETON_STR_ARG_MAX][CS2VM_SETON_STR_ARG_LEN];
    /** The host's interned list (RS_CS2Host::trigger_lists): sorted, no
     *  duplicates, borrowed. NULL with trigger_count 0 = any change. */
    int const* trigger_ids;
    int trigger_count;
    /** stat_change_serial this hook last fired for (0 = never fired). */
    uint32_t last_seen_serial;
    /** A matching skill changed while this hook was hidden. */
    uint8_t pending_unhide;
};

/*
 * Every distinct trigger list a transmit hook has named, kept once.
 *
 * A list comes from a script literal or a cache component, so the set is
 * bounded by the content, not by how often a panel is opened: re-registering
 * finds the list it named last time. Each list's ids are their own block and
 * never move or go away before RS_CS2Host_Free, so a hook (or a checkpoint's
 * copy of one) can hold the pointer; only `slots` is reallocated as it grows.
 */
struct RS_CS2TriggerList
{
    uint32_t hash;
    int count;
    /** NULL = an empty slot. */
    int* ids;
};

struct RS_CS2TriggerLists
{
    /** Open addressing, linear probing; slot_cap is 0 or a power of two. */
    struct RS_CS2TriggerList* slots;
    int slot_cap;
    int count;
};

/** Is `id` in a sorted trigger list? The one membership test every transmit
 *  matcher uses; an interned list is sorted, so this is a binary search. */
static inline int
RS_CS2_TriggersContain(
    int const* ids,
    int count,
    int id)
{
    int lo = 0;
    int hi = count - 1;

    while( lo <= hi )
    {
        int const mid = lo + (hi - lo) / 2;

        if( ids[mid] == id )
            return 1;
        if( ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

/*
 * The host's tables that only a CS2 revision's scripts and packets fill.
 *
 * Made by RS_CS2Host_MakeTables, which the App calls only when the revision's
 * UI logic is CS2 (App_UiLogic); a CS1 revision -- every LostCity cache --
 * runs its interfaces through the CS1 VM, raises none of the opcodes and
 * receives none of the packets that write these, and so never holds them
 * (203 KB on 64-bit). `RS_CS2Host::tables` is NULL there, and a path a CS1
 * client also runs tests it at the call site; a CS2-only path asserts it.
 */
struct RS_CS2HostTables
{
    /**
     * What the cache asked this client to highlight.
     *
     * The HIGHLIGHT_* family (7000..7044) is how the settings panel's
     * Activities category actually reaches the client: 125 clientscripts read
     * a varbit and a colour row and describe a group here. See rs_highlight.h.
     *
     * Held on the host and not in the App, for the same reason every other
     * script-written state is: it is written from inside a running script,
     * through the host request path, and the App reads it afterwards.
     */
    struct RS_HighlightState highlight;

    /**
     * The client-owned right-click rows the cache installed, and what the one
     * being dispatched is about.
     *
     * The other half of the highlight story: the groups were being set up all
     * along, and nothing was ever put in them because the scripts that do the
     * putting read their subject out of here. See rs_clientop.h.
     */
    struct RS_ClientOpState clientop;

    /**
     * Interface components the cache hung off things in the world.
     *
     * The other half of the Activities category: what is not a highlight is one
     * of these. The layer each overlay names by `component_id` lives in the
     * UITree under the `entity_overlay` builtin, so `cc_*` reaches it the same
     * way it reaches a panel; the App projects the anchor and moves it each
     * frame. See rs_entity_overlay.h.
     */
    struct RS_OverlayState overlay;

    /** The friends chat (36xx). */
    struct RS_FriendsChat friends_chat;

    /* OBJUNLOCK_UPDATE's bitset by obj id (deob client.java field1008), read
     * by commands 4252 and 4253. Absent reads as nothing unlocked. */
    bool objunlock_present;
    uint64_t objunlock_words[RS_CS2_OBJUNLOCK_WORDS];
};

struct RS_CS2Host
{
    /** Finished script-run, timer and yield-wait task objects, kept for the
     *  next script (game/rs_cs2_task_pool.h). */
    struct RS_CS2TaskPool run_task_pool;
    struct RS_CS2TaskPool timer_task_pool;
    struct RS_CS2TaskPool wait_task_pool;
    /** The late-bound onTimer fires (RS_CS2_DispatchTimer) posted on the
     *  main queue that have not started running: at most one per component,
     *  so a timer pass behind a long-parked head adds nothing for a component
     *  whose last fire is still waiting (game/rs_cs2_dispatch.c). */
    struct Task_CS2TimerFire* timer_fires_pending;
    /** The MAIN queue (borrowed: the App's packet_runner): every client
     *  script, hook, timer fire and transmit handler is posted on it
     *  (game/rs_cs2_dispatch.c), so no caller names a queue. */
    struct TaskRunner* main_queue;
    struct UITree* tree;
    struct CacheProvider* provider;
    struct InvManager* invs;
    struct VarPManager* varps;        /* may be NULL */
    /** Skill levels and xp, for the STAT / STAT_BASE / STAT_VISIBLE_XP opcodes. May be
     *  NULL, in which case those read 0 — which is what the skills tab used to
     *  show unconditionally. */
    struct RS_PlayerStats* stats;
    /** The client's friend / ignore store, backing the FRIEND_* / IGNORE_*
     *  opcodes. May be NULL, in which case friend_count answers 0 and the
     *  panels draw their empty state — which is exactly what they did before
     *  those opcodes had handlers at all. */
    struct RS_Social* social;
    /** The message store the CHAT_GETHISTORY* opcodes read and
     *  RS_CS2Host_ChatAdd writes. May be NULL (a headless harness with no
     *  chatbox), in which case the history opcodes answer empty. */
    struct RS_Chat* chat;
    /** The three chat filter modes, borrowed from RS_UISlots — the same three
     *  ints the IF1 privacy bar cycles. A pointer rather than a copy because
     *  CHAT_SETFILTER and the privacy bar are two writers of one value and the
     *  second copy is the bug this avoids. NULL leaves the getters at 0. */
    int* chat_filter_mode;
    /** This client's world id, backing MAP_WORLD. Mirrors RS_Social.node_id.  */
    int map_world;
    /**
     * The local player's display name, backing CHAT_PLAYERNAME (5015).
     *
     * The one script that made this matter is 223, the chatbox input line:
     * `<icon><chat_playername>: <col=0000ff><typed></col>*`. An empty answer
     * there is not "no name" — the leading colon still draws, so the line reads
     * `: hello*` and looks like a rendering bug rather than a missing opcode.
     * Mirrors `RS_Chat.username`, which the client learns from its own
     * PLAYER_APPEARANCE (the same source the reference's `localPlayer.name`
     * has), so the two cannot disagree.
     */
    char local_player_name[RS_CS2_HOST_SOCIAL_NAME_LEN];
    /** The text ops' expansion of a script's text templates
     * (rs_cs2_expand_text): one buffer, reused op to op. */
    struct CS2TextTemplate_Buf text_template;
    /** The login response's staffModLevel (ToriRS_Network.staff_mod_level),
     * copied in each frame by the app: STAFFMODLEVEL answers it. */
    int staff_mod_level;
    /** The login response's member byte (ToriRS_Network.member), copied in
     *  each frame by the app: a free account's friend and ignore lists are
     *  full at 200 and 100 (RS_Social_FriendListFull). */
    int member;
    struct UITreeSceneBridge* bridge; /* may be NULL until set */

    /*
     * The server's IF_SETEVENTS entry for a component, for the opcodes that
     * must read the *effective* flags rather than the cache's. Returns nonzero
     * and fills `*out_events` when the server declared one; zero when it did
     * not, leaving the caller on the widget's decoded flags.
     *
     * Deob `method12093` is that rule exactly, and it is why this reports
     * presence rather than returning a merged answer: a *zero* override is
     * meaningful (it disarms cache-authored flags) and must not read as absent.
     *
     * A callback for the same reason RS_MinimenuBuildCtx.events_for_component
     * is one — the store lives on the App and this header stays clear of the
     * game layer. NULL = no server events, correct for the classic revisions.
     */
    int (*events_override_for_component)(void* user, int com_id, int* out_events);
    void* events_user;
    /*
     * A script set a component's hide, text or colour: the fields the server's
     * IF_SETHIDE / IF_SETTEXT / IF_SETCOLOUR also set. On the reference the
     * packet and the script write one `IfType.list` field and the later write
     * shows; the App keeps the server's in a store it re-applies on every
     * generation bump, so it has to hear the script's too (UIIfIntStore_Update).
     * `text` is the text for RS_CS2_IF_WRITE_TEXT, NULL otherwise. Optional.
     */
    void (*if_written)(void* user, enum RS_CS2IfWrite what, int com_id, int value, char const* text);
    void* if_written_user;
    /** Synchronous named callback. Stack access is scoped to this invocation;
     * it must neither yield nor recursively execute the VM. Optional. */
    void (*script_callback)(void* user, struct CS2VM2_Thread*, char const* name);
    void* script_callback_user;
    bool script_callback_running;
    /** The GE item search (OC_FIND with the tradeable filter), offered to the
     *  plugins before the cache scan: up to `cap` ids written to `out` and
     *  their count, or -1 to scan as usual (RuneLite's GrandExchangeSearched).
     *  Synchronous: it must neither yield nor run the VM. Optional. */
    int (*item_search)(void* user, char const* query, bool tradeable_only, int* out, int cap);
    void* item_search_user;

    /*
     * The scene, for the two ops that ask about it: LOC_FIND (6803) and
     * TILE_FIND (6951).
     *
     * Callbacks for the same reason the one above is one -- the scene lives on
     * the App and this header stays clear of the world layer. Both NULL is a
     * host with no world, where LOC_FIND finds nothing and TILE_FIND says
     * no; every static-overlay script then declines to draw, which is the
     * truthful answer for a client that has not loaded a map.
     *
     * `loc_at_coord` returns nonzero when a loc of `loc_type` stands on
     * `coord`, filling `*out_layer` (World_LocShapeToLayer), up to
     * `name_cap` bytes of its name, and the tiles it covers from `coord`
     * north-east (1x1 for anything but a centrepiece).
     */
    int (*loc_at_coord)(
        void* user,
        int coord,
        int loc_type,
        int* out_layer,
        char* out_name,
        int name_cap,
        int* out_size_x,
        int* out_size_z);
    int (*coord_in_scene)(void* user, int coord);
    /**
     * OPPLAYER (3107): the slot of the first player in view named `name`,
     * never the local player; -1 when none is.
     */
    int (*player_slot_by_name)(void* user, char const* name);
    /**
     * WEC_NAME (3339): a worldentity config's name, "null" when it has none.
     * The returned string is borrowed until the next call.
     */
    char const* (*worldentity_config_name)(void* user, int config_id);
    /**
     * NPC_FINDUID (6758): nonzero, with `*out` filled as a dispatch context,
     * when the npc `uid` names is in the scene. NULL is a host with no world,
     * where no uid names an npc.
     */
    int (*npc_by_uid)(void* user, int uid, struct RS_ClientOpContext* out);
    /*
     * A widget model or chathead the script set whose assets are not resident:
     * hand it to the app to load and bind LATER, and let the script go on.
     *
     * The reference never waits here -- IfType.getModel resolves on every
     * draw and draws nothing until the model exists -- and neither should a
     * script: a yield here held the frame for the model's round trip, and on
     * a browser cache every dialogue's first chathead paid it. The app keeps
     * the request (App_SetInterfaceModel / App_SetInterfaceNpcHead) and its
     * per-frame poll binds the scene model when it has been composited.
     * Optional: with either NULL the host yields the script as before.
     */
    void (*widget_model_continuation)(void* user, int component_id, int model_id);
    void (*widget_npc_head_continuation)(void* user, int component_id, int npc_id);
    /*
     * A model the host bound itself, because it was resident: the app drops
     * any request it still holds for that component. The stored request is
     * re-bound on every tree generation, so without this a resident set loses
     * to the older lazy one it replaced. Misthalin Mystery's piano: each key's
     * onmouseover sets the lit model (not resident: stored), its onmouseleave
     * the key's own (resident: bound here), and the stored lit model came back
     * on the next UI change, every key stuck yellow (2026-10-23).
     * Optional, like the two above.
     */
    void (*widget_model_direct)(void* user, int component_id);
    /*
     * The same bargain for an obj ICON a script set on a GRAPHIC cell.
     *
     * An icon is a 2D bake of the obj's inventory model, so a cell whose obj
     * is not resident used to yield the script until the objtype, the model
     * and its textures had all been read. One cell is one round trip, and a
     * panel is a column of them: the skill guide's Attack/Weapons tab sets 82
     * of them in one script, which read 70 model groups and rastered 82 icons
     * inside a single frame. Nothing on screen needs the icon to be there for
     * the row to be right -- the level and the text are already set -- and the
     * reference builds the item sprite lazily and draws nothing until it can.
     *
     * The app keeps the request and its per-tick reconcile (a bounded batch,
     * the same machine the inventory's icons use) bakes and binds the icons as
     * they land. Optional: with NULL the host yields the script as before.
     */
    void (*widget_obj_icon_continuation)(
        void* user,
        int component_id,
        int obj_id,
        int count);
    /*
     * The rest of what a script only PUTS ON SCREEN (game/task_cs2_run.c, the
     * yield table's VISUAL rows), by the same bargain: the operation writes
     * what it can onto the widget now and returns, and the app adds one
     * continuation that waits for the asset and binds it
     * (app/app_tasks_scripts.c). Optional, each: with NULL the host yields the
     * script as before (a host with no app: the tests, the tools).
     *
     *   widget_loc_model_continuation: cc_setlocmodel / if_setlocmodel whose loc
     *     config or models are not resident.
     *   widget_obj_model_continuation: cc_setobject on a MODEL widget whose obj model
     *     is not resident (an icon cell is widget_obj_icon_continuation's).
     *   pack_models_continuation: a pack the script's COMPONENT yield baked; its
     *     models (and the npc configs and player kit its widgets name) load
     *     and bind after the bake instead of before it.
     *   widget_visual_cancel: a newer set on this widget's model: drop the
     *     visual work still pending for it (the latest set wins).
     */
    void (*widget_loc_model_continuation)(void* user, int component_id, int loc_id);
    void (*widget_obj_model_continuation)(
        void* user,
        int component_id,
        int obj_id,
        int count,
        int num_mode);
    void (*pack_models_continuation)(void* user, int group_id);
    void (*widget_visual_cancel)(void* user, int component_id);
    /*
     * A world map op ran while the map's composite half (surface, icons,
     * overview) is not resident: ask for it, and let the script go on. The
     * app starts ONE World Map continuation for the tree's world map element
     * (none when one is already pending for it): it waits for the map through
     * the assets table, detached, and applies it to the element if the
     * element is still there (RS_WorldMap_ApplyComposite, a redraw). The op
     * answers what the reference answers while its map is loading
     * (RS_WorldMapState). Optional: with NULL the host yields the script for
     * the whole map, as before (a host with no app: the tests, the tools).
     */
    void (*worldmap_continuation)(void* user);
    /*
     * A font a node names that is not resident yet (cc_settextfont, or a
     * group mounted inline from a script's op): the node keeps the font's id
     * -- a scene font id IS the cache font id -- and draws its text once this
     * continuation has the font and uploads it (Task_FontFillContinuation,
     * app/app_tasks_if_assets.c). NULL on a host without one: the text draws
     * once anything else uploads that font.
     */
    void (*font_fill_continuation)(void* user, int font_id);
    /*
     * The assets table (engine/asset_requests.h) a script's REQUIRED reads
     * wait through: one load in flight per asset, shared with every other
     * waiter, its failures and back-off remembered. NULL (a host with no app)
     * waits on the provider's own load task instead.
     */
    struct Assets* assets;
    /**
     * One player's queued ROUTE, for ACTIVEPLAYER_GETROUTELENGTH and
     * ACTIVEPLAYER_GETROUTECOORD.
     *
     * A route is the tiles the server has put a player on that the client has
     * not walked through yet -- the reference's `ClientPlayer::m_routeLength`
     * and its two `array<int,10>` companions, which this client mirrors as
     * WorldEntityFacet_Pathing. Index 0 is the NEWEST entry, so it is the
     * player's server-side tile and runs AHEAD of the rendered position while
     * they walk; that is the whole point of the current-tile indicator, which
     * marks ACTIVEPLAYER_GETROUTECOORD(0) when there is a route and `coord`
     * when there is not.
     *
     * Returns the route length, or -1 when no player in the world has that
     * uid. `*out_coord` is filled with the packed absolute coord of entry
     * `index` when that index is inside the route, and left alone otherwise.
     * NULL here (a host with no world) is a client where every player has no
     * route, which is what a client with no players truthfully has.
     */
    int (*player_route)(void* user, int player_uid, int index, int* out_coord);
    /**
     * The ground-item pile on one tile, for the ground-items overlay family
     * (`_7120`/`_7121`/`_7122`, and `_6859`'s lookup).
     *
     * `Client::GetObjectsOnTile` in the reference, which answers an empty pile
     * for a coord outside the build area rather than an error -- so does this:
     * the return is the number of entries on the tile, and `*out` is filled
     * only when `index` names one of them.
     *
     * NULL is a host with no world, where every tile is empty. That is the
     * truthful answer for a client on the login screen, and it is what makes
     * the overlay script destroy its overlay instead of drawing a stale one.
     */
    int (*objs_on_coord)(
        void* user,
        int coord,
        int index,
        struct RS_CS2GroundObj* out);
    void* world_user;

    bool has_pending;
    struct CS2VM_HostRequest pending;

    struct VarCManager* varcs; /* client-variable store; may be NULL */
    struct LootStore* loot;   /* client-native loot tracker; may be NULL */

    /**
     * `clientclock`, one per 20 ms logic tick (RS_CS2Host_Tick).
     *
     * The unit matters outside this file: `~buff_bar_time_string` divides its
     * argument by 50 to get seconds, so every duration a cache script formats
     * is counted in these. A GAME tick is RS_CS2_HOST_CLOCKS_PER_TICK of them,
     * which is the conversion the ground-item timers ride on -- the wire says
     * game ticks, this clock counts logic ticks, and the overlay script
     * multiplies the op's answer by 30 to get back here.
     */
    int client_clock;

    /* The local player's packed coord (plane<<28 | x<<14 | z), refreshed by the
     * App each frame. Cache scripts branch on it - the raid HUDs decide which
     * panel to show from where the player is standing - and -1 means "the world
     * has no local player yet", which reads as no tile rather than as tile
     * zero. See CS2VM2_Op_Coord. */
    int local_coord;
    /**
     * The local player's uid, as LOCALPLAYER_GETUID reports it, or -1 before
     * login.
     *
     * This client's player uid IS the server player slot (pid), the same
     * choice RS_ClientOpContext::uid makes for an npc and for the same reason:
     * the value never leaves the client, so the only requirement is that
     * whoever reports it and whoever resolves it agree.
     *
     * Read beside ACTIVEPLAYER_GETUID and never on its own: the
     * pair is how a per-player trigger script asks "is this me", which is what
     * clientscript 5203 opens with.
     */
    int local_pid;
    /**
     * Where the local player is WALKING to, packed the same way, or -1.
     *
     * Opcode 3330, and the destination-tile highlight's whole input:
     * clientscript 5210 guards it as `if (_3330 ! null)` before marking the
     * tile, so -1 has to mean "not walking anywhere" and not tile zero. The
     * map flag is the source, exactly as it is for the plugin api's
     * `dest_x`/`flag_x` -- the route queue trails behind the player and never
     * holds the destination at all.
     */
    int dest_coord;

    /**
     * The tile the pointer is over, packed the same way, or -1.
     *
     * Backs `_6950` when no client op is being dispatched. That op is the
     * "current tile target": during a client op it is the tile the row was
     * built for, and outside one it is the mouseover -- clientscript 5197
     * ("Highlight hovered tile") reads it with no client op in sight.
     */
    int hover_coord;

    /**
     * The three tile-highlight TRIGGER scripts, by cache id.
     *
     * Each is a `[trigger_4x]` with no arguments that clears its highlight
     * group and re-adds one tile, reading the tile from the context the client
     * set before firing it:
     *
     *     5197  [trigger_48]  hovered tile      _7039(5); tile_on(_6950, 5, 0)
     *     5203  [trigger_49]  current tile
     *            _7039(3); tile_on(ACTIVEPLAYER_GETROUTECOORD(0) or coord, 3, 0)
     *     5209  [trigger_47]  destination tile  _7039(4); tile_on(_6950, 4, 0)
     *
     * Nothing in the CACHE calls them -- a trigger script is the client's to
     * fire -- and the reference fires each on one edge: the mouseover ground
     * tile changing (`Client::GlUpdateMouseOverTile`), a player's route being
     * updated (`ReceivePlayerPositions` and `Client::GlMovePlayers`), and the
     * minimap flag moving (`Client::SetPlayerDestination`). It sets the ACTIVE
     * PLAYER and, for the two tile-context ones, the ACTIVE TILE first; see
     * app_logic_tick, which is the half of this that lives on the App.
     *
     * Their `[clientscript]` siblings -- 5198, 5204 and 5210 -- are the
     * settings-panel APPLY forms of the same three rows: they restate the
     * group's colour and style and are called by the cache (5199/5205/5211
     * write the varbit and call one; the login settings pass runs all three).
     * Running one of THOSE on a coord edge is what this client used to do, and
     * an apply script adds a tile without clearing the group first, so every
     * tile the player stood on and every flag they dropped stayed marked.
     *
     * Held here beside `script_settings_client_mode` for the same reason: a
     * cache id this client has to know by number belongs in one place where it
     * can be checked against the cache, not spelled inline at the call site.
     */
    int script_highlight_hover_tile;
    int script_highlight_current_tile;
    int script_highlight_dest_tile;

    /**
     * The onclick triggers -- Jagex ClientTriggerType onclicknpc / onclickloc /
     * onclickobj / onclickplayer, fired by the client beside a world op's
     * packet (app_onclick_trigger). -1 when the profile declares none.
     */
    int script_onclick_npc;
    int script_onclick_loc;
    int script_onclick_obj;
    int script_onclick_player;

    /**
     * The GROUND-ITEMS overlay hook, and the pile entry `_6859` selected.
     *
     * `script_ground_items_overlay` is the cache's per-tile rebuild
     * (`torirs_ground_items_overlay_hook`, 7226): it reads the tile from
     * `_6950` and rebuilds -- or destroys -- the coord-anchored overlay that
     * lists what is lying there. Nothing in the cache calls it, for the same
     * reason nothing calls the three tile refreshers above: the client is what
     * knows a pile changed. See app_ground_items_tick.
     *
     * `active_obj` is the reference's `ScriptRunner::SetActiveObj`. The four
     * no-arg getters (`_6860` despawn, `_6861` visibility, `_6862` is-public,
     * OBJ_OWNER) read the entry the last `_6859` found, so the selection has
     * to outlive that op -- it is one obj and not a queue because the script
     * asks its four questions before selecting the next.
     * `active_obj_valid` is false before any `_6859`, which is what makes
     * those getters answer -1 rather than describing entry zero of nothing.
     */
    int script_ground_items_overlay;
    struct RS_CS2GroundObj active_obj;
    bool active_obj_valid;
    /** The 31xx-33xx client state; see struct RS_CS2ClientState. */
    struct RS_CS2ClientState client;
    /** The clans (38xx, core ops 74 / 76). The friends chat (36xx) is in
     *  `tables`. */
    struct RS_ClanStore clan;
    /** GROUP_FULL / GROUP_VAR, read by the group_* commands. */
    struct RS_GroupStore groups;
    /** The Grand Exchange offer slots (39xx), replaced whole by
     *  UPDATE_STOCKMARKET_SLOT and emptied at login. */
    struct RS_CS2StockmarketOffer stockmarket[RS_CS2_STOCKMARKET_SLOTS];
    struct RS_CS2TradingPost trading_post;
    /** The hiscores store's error flag (HISCORE_GETSTATUS 3), set by a lookup
     *  this client has no transport for, cleared by HISCORE_CLEAR. */
    bool hiscore_error;
    /** HISCORE_SETAPI's source mode: 0 the game-server service, 1 HTTP. */
    int hiscore_source_mode;

    /** The client canvas, and what GETCANVASSIZE / VIEWPORT_GETEFFECTIVESIZE
     *  return. One of three copies of the canvas size — write it through
     *  App_SetCanvasSize, never here, or the layout and the scripts that read it
     *  back disagree (app.h says what that looks like). */
    int viewport_w;
    int viewport_h;
    /** Native7900/7901, default30; zero suppresses unboarded carriers. */
    int world_entity_draw_limit;
    /** Window mode (enum CS2VM_WindowMode), backing GET/SETWINDOWMODE and their
     *  `default` siblings. `window_mode_dirty` is raised by a SET and drained by
     *  the App, which owns the canvas and the SDL window — same shape as
     *  `close_modal_requested`. The default pair is what the client would come
     *  up in next boot; nothing persists it yet. */
    int window_mode;
    int default_window_mode;
    /** True once a clientscript has chosen the default window mode
     *  (SETDEFAULTWINDOWMODE), as opposed to the boot config having stated one.
     *  game/rs_prefs.c saves only the former: the manifest's `--window-mode`
     *  configures a run, and a run's configuration must not quietly become the
     *  player's saved setting. */
    bool default_window_mode_from_script;
    bool window_mode_dirty;
    /** The device lock (app/app_device_lock.c): the server said this device
     *  stays in fixed mode, so a script's request for resizable -- SET- or
     *  SETDEFAULTWINDOWMODE, or the Display dropdown's layout -- is refused
     *  here and `window_mode_refused` raised for the App to say so. */
    bool window_mode_locked_fixed;
    bool window_mode_refused;
    /** Display-panel client layout mode 0/1/2 (Fixed / Classic / Modern).
     *  Stashed when [clientscript,settings_client_mode] (cache script_3998)
     *  calls setwindowmode; drained to WINDOW_STATUS so the server remounts. */
    int client_layout_mode;
    bool client_layout_dirty;
    /** The clientscript whose CS2VM2_ThreadRun is on the stack right now, or
     *  -1 between runs. Read only by the TORIRS_DUMP_SETPOS trace, so a
     *  position write can name the script that made it instead of leaving the
     *  reader to infer it. Written by Task_CS2Run around the VM call. */
    int trace_script_id;
    /** Cache id of settings_client_mode (pack name script_3998). Dialect/cache
     *  surface for observing the dropdown's mode arg on SETWINDOWMODE. */
    int script_settings_client_mode;
    /** Cache id of the All Settings panel's client-side apply hub (script_3967)
     *  and of the varbit its first statement writes (9657, "the setting the
     *  player just changed").
     *
     *  Together they are this client's only view of a selection made in the
     *  All Settings panel: the panel is built entirely by clientscripts, and a
     *  dropdown row's whole apply path is `~script3967(<setting id>, <choice>,
     *  -1)`. Every setting that hub knows is applied inside it — except the
     *  client layout (setting 12), which has no case there in any cache this
     *  client can read, so picking a layout in All Settings changed nothing at
     *  all. See RS_CS2Host_Exec's varbit case. */
    int script_settings_client_apply;
    int varbit_settings_last_changed;
    /**
     * Setting ids the All Settings panel has named since the App last looked.
     *
     * Every one of the four apply hubs (3965 toggle, 3966 slider, 3967
     * dropdown, 3969 button) opens by writing the setting id to
     * `varbit_settings_last_changed`, so that write IS the panel telling the
     * client which row was used -- and it is the ONLY trace a button row
     * leaves, because 3969's switch has no case for either of the two buttons
     * in the Activities category.
     *
     * Queued rather than latched in the varbit, because the varbit cannot say
     * "pressed twice": a second press writes the same value and the change
     * gate in the var layer drops it. A queue also keeps the reader out of the
     * running script, which is the same rule every other host request here
     * follows.
     *
     * `value` is the hub's chosen value where it has one and -1 where it does
     * not. Overflow drops the OLDEST, since a settings action nobody drained
     * for eight rows is a stalled frame and the newest press is the one the
     * user is waiting on.
     */
    /** highlight, clientop and overlay are in `tables`. */

    int settings_action_id[RS_CS2_HOST_SETTINGS_ACTIONS_MAX];
    int settings_action_value[RS_CS2_HOST_SETTINGS_ACTIONS_MAX];
    int settings_action_count;

    /**
     * Settings var writes, waiting to be mirrored to the SERVER.
     *
     * ## Why the server has to be told
     *
     * An All Settings row is applied by the panel's apply hub IN THE CLIENT
     * (settings_clicked_toggle 3965, settings_set_dropdown 3967, ...), and its
     * write lands in the client's copy only: rev-239's POP_VARBIT writes the
     * var array and fires the change event, and sends nothing (deob
     * Statics.method11984). `VarPManager_ApplySync` overwrites that copy from
     * `var_serv` the moment the server speaks about the varp, so an unmirrored
     * write is not merely invisible to the server, it is not durable here
     * either -- and it is gone at the next login. Every row reads a var that
     * is ACCOUNT state: the server holds it, saves it and sends it back in the
     * login burst.
     *
     * ## What Jagex does, and what this client does instead
     *
     * Jagex's client sends the row's CLICK -- IF_BUTTONX
     * settings:settings_clickzone, sub = the row's index in the panel (per tab;
     * over every tab while searching) -- and Jagex's server applies the row
     * again (RSProx index 4632 [118]: sub 505, row 343, answered by VARP for
     * option_loottracker_disabled). This server does not apply rows from the
     * click, so the client sends the write it made: a ToriRS control frame,
     * TORIRS_CONTROL_SETTINGS_VAR (net/torirs_control.h), never a packet the
     * revision does not have and never a cheat. The server lets it through
     * only for a var some All Settings row writes, with a value a row writes
     * (content's settings_player_vars.enum, generated from the cache), for
     * every player (ToriRSServer_SettingsVarWrite). A server that is not ours
     * gets nothing: the frame goes only where the login carried the ToriRS
     * flag (App_ControlOnline).
     *
     * ## What is mirrored, and what is not
     *
     * Only writes made INSIDE an All Settings apply hub. The root script id of
     * the frame that wrote `%varbit9657` is remembered, and a varbit or varp
     * write is mirrored only while that same script is the root -- so the 510
     * clientscripts in this cache that write a varbit for some other reason
     * (a quest stage, a panel's scroll position) say nothing to the server,
     * which is right: those are the server's own state and it already knows.
     *
     * Learned rather than tabulated, the same way `settings_colour_varp` is: the
     * hub announces itself by writing 9657 as its first statement, so nothing
     * here has to carry a list of hub script ids to keep in step with the cache.
     */
    /** RS_CS2_SETTINGS_MIRROR_VARBIT or _VARP, per entry. */
    int settings_mirror_kind[RS_CS2_HOST_SETTINGS_ACTIONS_MAX];
    int settings_mirror_id[RS_CS2_HOST_SETTINGS_ACTIONS_MAX];
    int settings_mirror_value[RS_CS2_HOST_SETTINGS_ACTIONS_MAX];
    int settings_mirror_count;
    /** The apply hub's own script id, learned from the frame that wrote 9657.
     *  -1 before the panel has ever applied anything. */
    int settings_mirror_root_script;

    /**
     * The All Settings panel's COLOUR rows, and the one the player just
     * clicked.
     *
     * A colour row (`param_1078 = 9`, built by clientscript 4182) hangs
     * `settings_colour_input_click` off its swatch, and that script's whole
     * body is `~settings_op_checker` -- a click sound and, on a blocked row,
     * the "you cannot change this" message. There is no apply in the cache
     * because there is none to write: the reference opens a picker of its own
     * from here and writes the row's varp itself. So does this client; see
     * RS_CS2Host_ScriptStarted.
     *
     * `settings_colour_varp` is LEARNED rather than tabulated. The read hub
     * `settings_get_colour` (script_4181) is a switch from setting id to
     * `calc(%var<n> - 1)`, so the varp behind a row is stated only inside that
     * script -- and the row builder calls it while laying the row out, which
     * is necessarily before anyone can click the swatch. Watching the varp
     * read it performs therefore answers "which varp is this row" from the
     * cache itself, for every colour row and every revision, instead of from
     * a fifty-line table this file would have to keep in step by hand.
     *
     * To check one by hand:
     *     3rd/rscache/tools/cs2/cs2 decompile --cache cache.osrs239 \
     *         --rev osrs239 --out /tmp/cs2 4181
     */
    int settings_colour_setting[RS_CS2_HOST_SETTINGS_COLOURS_MAX];
    int settings_colour_varp[RS_CS2_HOST_SETTINGS_COLOURS_MAX];
    int settings_colour_count;
    /** Cache ids of the two scripts above -- the op script whose run IS the
     *  click, and the read hub whose varp read names the row's varp. */
    int script_settings_colour_click;
    int script_settings_colour_get;
    /** The click waiting for the App to open a picker for it. One slot and not
     *  a queue: a second click before the first is drained is the same person
     *  changing their mind about which row they meant, and the newer one is
     *  the one they are looking at. */
    struct RS_CS2SettingsColourRequest settings_colour_request;
    bool settings_colour_pending;

    /**
     * The All Settings panel's NUMBER-INPUT rows, and the one just clicked.
     *
     * The same arrangement as the colour rows above, discovered the same way
     * and for the same reason: `settings_input_op` (the row's Select op) is
     * `~settings_op_checker` and nothing else, because the reference opens a
     * numeric entry of its own from here and writes the row's varp itself.
     * `settings_get_number_input` is the read hub, so the varp it reads inside
     * a frame of that script names the row -- which is what makes the five
     * ground-items price tiers reachable without a table of setting ids.
     *
     * The value is stored PLAIN, not offset: a threshold of zero is a real
     * threshold ("colour everything at this tier"), so there is no room for a
     * never-chosen sentinel and none is wanted -- the cache's own default for
     * these varps is zero.
     */
    int settings_number_setting[RS_CS2_HOST_SETTINGS_NUMBERS_MAX];
    int settings_number_varp[RS_CS2_HOST_SETTINGS_NUMBERS_MAX];
    int settings_number_count;
    int script_settings_number_click;
    int script_settings_number_get;
    struct RS_CS2SettingsNumberRequest settings_number_request;
    bool settings_number_pending;

    /**
     * The two varbits that name the ground-items settings' CARRIER varps.
     *
     * Not read for their own value: the App resolves each to its base varp
     * (VarPManager_VarbitBaseVar) and watches those, because a varp is what a
     * change can be noticed on. See app_ground_items_tick.
     */
    int varbit_ground_items_enabled;
    int varbit_ground_items_modifier_key;
    /** Follow-camera trailing height, backing CAM_SET/GETFOLLOWHEIGHT. The
     *  orbit-camera render path in app.c does not consume this yet; it is stored
     *  so a script that sets it can read the same value back. */
    int cam_follow_height;
    /** Group id of the open gameframe root, backing IF_GETTOP (-1 = none open).
     *  Scripts branch the whole chrome on this: toplevel_kind maps it to a
     *  layer-lookup key (161 fixed / 164,165 resizable / 548 legacy), and the
     *  tooltip + notification layers are enum-resolved from that key. A wrong
     *  value silently builds those overlays under a component of an interface
     *  that was never opened, so nothing draws. */
    int top_interface_id;
    /** Audio volumes, backing SET/GETVOLUME* and interface 116's GAMEOPTION /
     *  DEVICEOPTION calls. Values are percentages, matching the CS2 surface. */
    int volume_music;
    int volume_sounds;
    int volume_area_sounds;
    /* Two tables, not three — see enum RS_CS2OptionKind. */
    int game_options[RS_CS2_OPTION_MAX];
    int device_options[RS_CS2_OPTION_MAX];
    bool audio_settings_dirty;
    /** Minimap zoom (2..8), backing MINIMAP_SETZOOM / GETZOOM. Host-owned so a
     *  script setting it reads the same value back; the port has no minimap-zoom
     *  render path consuming it yet. */
    int minimap_zoom;

    /** Set by LOGOUT (5630) — the modern logout button's script. Drained by the
     *  App's tick, which defers it one more step onto App::session_end so
     *  the request lands behind the packets this tick has already queued. The
     *  session then ends when the server answers it, not here. */
    bool logout_requested;

    /** Set by MOBILE_KEYBOARDSHOW / SHOWSTRING / SHOWINTEGER (6520/6522/6523) and
     *  MOBILE_KEYBOARDHIDE (6521): 1 = show, -1 = hide, 0 = nothing pending.
     *  Drained by the App's tick into the chat line's focus, which is what
     *  raises and lowers the platform's soft keyboard (app_wants_text_input).
     *  The mobile scripts own the toggle's state (%varcint1226); the host
     *  only does what the last request said. */
    int keyboard_request;

    /**
     * What the device is doing, for MOBILE_BATTERYLEVEL / BATTERYCHARGING /
     * WIFIAVAILABLE.
     *
     * Seeded to the answer a machine with no battery gives -- full, on mains,
     * on an unmetered link -- so a desktop reads exactly as it did when these
     * three opcodes were literals. A platform that knows better writes them
     * through RS_CS2Host_SetDeviceStatus.
     *
     * `network` is the LINK, not just wifi: the scripts only ask "is this
     * wifi", but the same question is how a client decides it is on a metered
     * connection, and answering it from a two-state flag would lose the
     * difference between cellular and nothing at all.
     */
    int battery_percent;
    int battery_charging;
    int network_kind;

    /**
     * The renderer, as the shell reports it: which one is drawing (enum
     * ToriRS_RendererKind), which this build and window can start (a mask of
     * TORIRS_RENDERER_KIND_BIT), and the RS_CS2_DEVICEOPTION_RENDERER value
     * whose start last failed (0 = none). -1 active until the shell has
     * started one. @see RS_CS2Host_SetRendererStatus.
     */
    int renderer_active;
    unsigned renderer_available;
    int renderer_refused;
    /* The renderer RS_CS2_RENDERER_LAUNCH_DEFAULT stands for on this launch
     * (enum ToriRS_RendererKind): the flag's, else the lane's default
     * (render/renderer_launch.h). What Client Settings names its Default. */
    int renderer_default;
    /* The launch named a renderer flag, so the saved pick is not applied... */
    bool renderer_launch_flagged;
    /* ...until the player picks a renderer this session. */
    bool renderer_picked;
    /* The web page's own request (torirs_web_renderer_request: a renderer
     * that failed goes to software), the value the store holds; 0 none. It is
     * not the player's pick: it is not stored, so preferences loading later in
     * the boot cannot undo it, and it is not reported as picked, which would
     * clear the page's failure note. It stands until the player picks. */
    int renderer_page_request;

    /** Set by IF_CLOSE (3103) — an interface's close button. Drained by the
     *  App's tick, which sends CLOSE_MODAL; the server is what actually
     *  unmounts, so nothing here touches the tree. */
    bool close_modal_requested;

    /** Set by IF_RESUME_PAUSEBUTTON / CC_RESUME_PAUSEBUTTON. Packed component
     *  uid to send as RESUME_PAUSEBUTTON, or -1 when none is pending. Drained
     *  by the App through button_sink.resume_pausebutton. */
    int resume_pausebutton_component_id;

    /** VIEWPORT_SETZOOM/GETZOOM (6201/6204) = reference client.field780 and
     *  field747: the NEAR and FAR endpoints of the FOLLOW CAMERA'S ORBIT
     *  DISTANCE, interpolated over the world viewport height the same way
     *  viewport_zoom_near/far below interpolate the projection scale. Stored
     *  raw (SETFOV's method5659 decode does not apply here). Read every cycle
     *  by app_world_cam_dist_zoom — not a value/max pair. */
    int viewport_zoom;
    int viewport_zoom_max;

    /** VIEWPORT_SETFOV's two arguments, decoded the way the reference client
     *  decodes them (Statics.method5659: (int)pow(2, arg/256 + 7), falling back
     *  to 256 when that is <= 0). They are the NEAR and FAR endpoints of a zoom
     *  interpolated over the world viewport HEIGHT in class159.method5357, not a
     *  value/max pair — see docs/ORANGE_WEDGE.md 2 (deleted, see git history).
     *
     *  This decoded pair is the ONLY thing the reference stores (client.field976
     *  / field801); GETFOV re-encodes it with Statics.method9013 rather than
     *  answering the raw arguments, so the round trip is deliberately lossy —
     *  `viewport_setfov(512, 220)` reads back as 512, 219. Keeping the raw args
     *  beside these to answer GETFOV exactly would be a nicer API and a
     *  divergence, and CLAMPFOV used to overwrite them, which made GETFOV report
     *  the clamp instead of the FOV.
     *
     *  Read by the world projection scale (app/app_viewport.c, where
     *  TORIRS_WEDGE_SCALE overrides it) and by rs_cs2_viewport_effective_size. */
    int viewport_zoom_near;
    int viewport_zoom_far;

    /**
     * VIEWPORT_CLAMPFOV's four arguments (reference client.field804 / field805
     * / field1040 / field810, set by Statics.method6341 case 6202).
     *
     * They are two independent ranges, not a value/min/max: the first pair
     * bounds the interpolated FOV and the second bounds
     * `height * fov * 512 / (width * 334)`, the quantity class159.method5357
     * letterboxes on. CLAMPFOV does NOT touch the FOV itself — GETFOV keeps
     * answering whatever SETFOV last stored.
     *
     * Each argument falls back to the reference's default when <= 0 (1 for a
     * minimum, 32767 for a maximum), and each maximum is raised to its own
     * minimum. `viewport_clampfov(0, 0, 0, 0)` — what toplevel_resize sends for
     * the ordinary camera — therefore means "no clamp at all".
     */
    int viewport_fov_min;
    int viewport_fov_max_clamp;
    int viewport_aspect_min;
    int viewport_aspect_max;

    /** Raised whenever a device option that decides the canvas or the window
     *  changes value: interface scale (27), stretch mode (30), the pixel limit
     *  (31, 35) and HighDPI (34) -- or the display density the
     *  platform detects (App_SetDisplayDensity). Drained by the App, which owns the canvas —
     *  same shape as `window_mode_dirty`. The values are NOT separate fields:
     *  they live in `device_options` so the two spellings the cache uses for
     *  27 (deviceoption 27 and the UIZOOM_* opcode family) cannot disagree. */
    bool client_scale_dirty;

    /** The device's safe area (TORIRS_CMD_SAFE_AREA): window pixels in from
     *  the left, top, right and bottom edge, and the window they are of. The
     *  SAFEAREA_GET* opcodes scale them to the canvas at the time they are
     *  asked, so an interface-scale change needs no second push. All 0 on a
     *  desktop, where the opcodes answer the whole canvas. */
    int safe_area_px[4];
    int safe_area_window_w;
    int safe_area_window_h;

    /** Backing SIDEBAR_CLEARWIDTH. There is no setter opcode and no live link yet from
     *  this host to the render-side camera (app->world_views.frame->world_camera.yaw, reached via
     *  the separate UITree host bus RS_CS2Host cannot see) — 0 (facing north)
     *  until something wires the real value in. */
    int cam_yaw;

    /** The orbit camera as scripts see it, backing CAM_GETANGLE_XA/YA (5505/5506)
     *  and written by CAM_FORCEANGLE (5504). Units are the reference's
     *  orbitCameraPitch / orbitCameraYaw: pitch 128..383, yaw 0..2047 — not the
     *  renderer's. The app mirrors its live orbit camera in here once per logic
     *  tick (RS_CS2Host_SetCameraAngles), so a getter reads the real camera even
     *  though this host has no pointer to it. */
    int cam_angle_x;
    int cam_angle_y;
    /** Raised by CAM_FORCEANGLE and cleared by RS_CS2Host_TakeCameraForce. The
     *  app consumes it on the way back so a script snap survives the mirror
     *  write that would otherwise overwrite it on the next tick. */
    bool cam_angle_forced;

    /* Heap, grown on demand, dense over [0, count). As fixed
     * RS_CS2_HOST_*_TRANSMIT_HOOK_MAX slabs these three were 6.62 MB of .bss --
     * 98.3% of struct RS_CS2Host and 68% of struct App -- charged to every
     * client start to hold what a session actually registers: 0 inv hooks and
     * 6 var hooks. An entry is 4520 bytes, 4096 of it the fixed str_args
     * block, so the empty slots were the whole cost. MAX survives as the
     * ceiling, leaving the hooks-full drop path unchanged.
     *
     * Index, never hold a pointer across an acquire: a grow moves the base.
     * The dispatch protothreads already re-derive from hook_index on every
     * iteration, which is what makes that safe across their yields. */
    struct RS_CS2InvTransmitHook* inv_transmit_hooks;
    int inv_transmit_hook_count;
    int inv_transmit_hook_cap;

    struct RS_CS2VarTransmitHook* var_transmit_hooks;
    int var_transmit_hook_count;
    int var_transmit_hook_cap;

    struct RS_CS2StatTransmitHook* stat_transmit_hooks;
    int stat_transmit_hook_count;
    int stat_transmit_hook_cap;

    /** The trigger lists the three tables above borrow. Live across a
     *  checkpoint restore: a checkpoint's hooks point into it too. */
    struct RS_CS2TriggerLists trigger_lists;

    /** Set when IF_SETHIDE unhides a subtree (TS markWidgetsLoaded). Consumed once
     *  per logic tick by RS_CS2_PumpTransmits; per-hook last_seen_serial gating
     *  keeps already-fired hooks from re-running. */
    int widgets_loaded_dirty;
    /** cc_find's last parent (exec_cc_find): `find_parent_id` resolved to node
     *  `find_parent_idx` of the tree whose instance_id is `find_tree_instance`
     *  (a process-wide serial, so a later tree at the same address is another
     *  tree), its interface group mounted, while the tree's id_generation was
     *  `find_id_generation`. Good while all three
     *  hold: no id was assigned or reclaimed since, so the parent is where it
     *  was and its group root is still there. A run of cc_finds under one
     *  container then skips the group test and the parent lookup. Only a found
     *  parent is kept; a miss takes the full path (it yields or answers 0). */
    uint64_t find_tree_instance;
    int find_parent_id;
    int32_t find_parent_idx;
    uint32_t find_id_generation;
    /** Set when a varp/varc value actually changed this tick (via
     *  RS_CS2Host_NotifyVarChanged, wired to the var managers' change callbacks).
     *  RS_CS2_PumpTransmits consumes it once per tick to re-dispatch var-transmit
     *  hooks, so interfaces react to value changes and not only to unhide. */
    int var_transmit_dirty;
    /** Set when an inventory container's contents actually changed this tick
     *  (via RS_CS2Host_NotifyInvChanged, wired to the UPDATE_INV_* handlers and
     *  to local slot swaps). Consumed once per tick by RS_CS2_PumpTransmits. */
    int inv_transmit_dirty;
    /** Set when a skill's level or experience changed this tick (via
     *  RS_CS2Host_NotifyStatChanged, wired to UPDATE_STAT). Without it the
     *  skills tab paints once at build time — against the zeroes it starts
     *  with — and nothing ever asks it to paint again. */
    int stat_transmit_dirty;
    int stat_changed_ids[RS_CS2_HOST_VAR_CHANGED_MAX];
    int stat_changed_count;
    int stat_changed_all;
    /** Set when a "misc" transmit value changed — run energy and run weight at
     *  this revision. There is no id set beside it, unlike the var/inv/stat
     *  registries: the misc hooks take no trigger arguments, so every
     *  registered hook re-runs and a single flag is the whole state.
     *  Wired to UPDATE_RUNENERGY / UPDATE_RUNWEIGHT via
     *  RS_CS2Host_NotifyMiscChanged; without it the run orb showed its
     *  build-time value until some unrelated interface event repainted it. */
    int misc_transmit_dirty;
    /** Set when the friend/ignore store changed — a friend's world, a list
     *  entry, the friend-server status or the chat filter modes. No id set
     *  beside it for the same reason as misc: CC/IF_SETONFRIENDTRANSMIT carries no
     *  trigger list, so every registered hook re-runs. Wired to the four social
     *  packets via RS_CS2Host_NotifyFriendChanged. Without it the friends panel
     *  paints once at mount and never again. */
    int friend_transmit_dirty;
    /** The no-trigger server transmits: friends chat, offer slots, trading
     *  post, clan settings and clan channel. Set when their store changes;
     *  RS_CS2_PumpTransmits re-runs every registered hook. */
    int clan_transmit_dirty;
    int stock_transmit_dirty;
    int active_offers_transmit_dirty;
    int clan_settings_transmit_dirty;
    int clan_channel_transmit_dirty;
    /** Set when a message reached the chat store. Same shape as misc and
     *  friend -- CC/IF_SETONCHATTRANSMIT carries no trigger list, so every
     *  registered hook re-runs. This is the stamp the reference bumps in
     *  `addChatMessage`, and it is what makes the cache's own
     *  `[proc,rebuildchatbox]` run: the chatbox is 500 text components the
     *  scripts fill, and without this dispatch nothing ever asks them to. */
    int chat_transmit_dirty;
    /** Which container ids changed since the last dispatch, mirroring
     *  var_changed_ids. `inv_changed_all` means "re-run every inv hook". */
    int inv_changed_ids[RS_CS2_HOST_VAR_CHANGED_MAX];
    int inv_changed_count;
    int inv_changed_all;
    /** Which var ids changed since the last dispatch (TS changedVarps parity).
     *  A var-transmit hook re-runs only when the change touches one of its
     *  triggers: rev230's gameframe writes a clock varc every tick, and a
     *  dispatch that ignored the id re-ran every hook — rebuilding whole widget
     *  lists (cc_deleteall + cc_create) 50 times a second for nothing.
     *  var_changed_all means "assume every hook" (overflow, or an unhide, where
     *  the trigger set says nothing about what must be re-run). */
    int var_changed_ids[RS_CS2_HOST_VAR_CHANGED_MAX];
    int var_changed_count;
    int var_changed_all;
    /** Bumped when a var/inv value actually changes. Start at 1 so freshly
     *  registered hooks (last_seen_serial=0) fire once on first dispatch; the
     *  bump lets already-fired hooks re-run when a value changes. */
    uint32_t var_change_serial;
    uint32_t inv_change_serial;
    uint32_t stat_change_serial;
    /** What each of the last RS_CS2_HOST_CHANGE_RING changes was: change number
     *  n (the serial after it) names its varp at [n & (RING - 1)], its container
     *  likewise. A listener reads the changes since ITS OWN last look off these
     *  (RS_CS2_TransmitHookDue), as the reference's components do off the
     *  client's 32-entry rings (rev-239 class415.method9488). -1: the change
     *  did not say what it was, and every listener is due. */
    int var_changed_ring[RS_CS2_HOST_CHANGE_RING];
    int inv_changed_ring[RS_CS2_HOST_CHANGE_RING];

    /** Live pointer position in canvas coords, backing MOUSE_GETX / MOUSE_GETY
     *  (-1,-1 when the pointer is off the canvas, as the reference reports).
     *  Refreshed by RS_CS2_SyncMouseState. Unlike event_mouse_x/y below this is
     *  the *current* pointer, not the position latched for a hook dispatch:
     *  the tooltip/notification layers place themselves at it every frame. */
    int mouse_x;
    int mouse_y;

    /** Live CS2 event locals for script arg substitution (drag / mouse). */
    int event_mouse_x;
    int event_mouse_y;
    int event_drag_target_id;
    int event_drag_target_child_index;

    /**
     * Live onKey event locals. The naming follows the reference and is INVERTED
     * relative to canonical OSRS clientscript naming: event_key_typed carries
     * the OSRS internal KEY CODE (-1 when the event is a typed character), and
     * event_key_pressed carries the CHARACTER code (0 when it is a key code).
     * See struct LibToriRS_KeyEvent -- both ends must stay inverted together.
     */
    int event_key_typed;
    int event_key_pressed;

    /** Op index (1..10) for the hook being dispatched; 1 is the primary
     *  left-click op, which is what every mouse-driven dispatch uses. */
    int event_op_index;
    int event_op_subindex;

    /** Per-frame key state snapshot, indexed by OSRS internal code, backing the
     *  KEYHELD and KEYPRESSED opcodes. Refreshed by RS_CS2_SyncKeyState. */
    unsigned char osrs_key_held[TORIRS_OSRSKEY_COUNT];
    unsigned char osrs_key_pressed[TORIRS_OSRSKEY_COUNT];

    /** World map view state, backing the WORLDMAP_* opcodes. Owned here. */
    struct RS_WorldMapState* worldmap;

    /** Item-name search state, backing OC_FIND/OC_FINDNEXT/OC_FINDRESET.
     *  `item_search_results` is a SCRIPT-group, ascending-sorted array of the
     *  `item_search_count` matched obj ids (capacity `item_search_cap`);
     *  `item_search_index` is the FINDNEXT cursor. Rebuilt by each OC_FIND,
     *  walked by OC_FINDNEXT, cleared by OC_FINDRESET. Freed in RS_CS2Host_Free. */
    int* item_search_results;
    int item_search_count;
    int item_search_cap;
    int item_search_index;

    /** Active DB find-iterator (DB_FIND_PRE228* build it, DB_FINDNEXT walks it).
     *  `db_find_rows` is a malloc'd copy of the matched row ids (count
     *  `db_find_count`); `db_find_cursor` is the FINDNEXT cursor. Freed in
     *  RS_CS2Host_Free. */
    int* db_find_rows;
    int db_find_count;
    int db_find_cursor;

    /** Outbound social requests queued this tick; drained by
     *  RS_CS2Host_TakeSocialSend. Overflow drops the newest and says so once —
     *  silently losing a friend add would look exactly like a server bug.
     *
     *  Not one of the CS2-only `tables`: a CS2 script is not the only
     *  pusher. The agent's `chat` verb and the plugin drive's say and
     *  friend_add queue here on any revision, and app_cs2_flush.c turns each
     *  into a packet under CS1 as well. */
    struct RS_CS2SocialSend social_send[RS_CS2_HOST_SOCIAL_SEND_MAX];
    int social_send_count;
    int social_send_head;

    /** Components whose on-resize listener IF_CALLONRESIZE asked to run,
     *  drained by the App's tick through RS_CS2Host_TakeCallOnResize.
     *
     *  Queued rather than run in place because the request is handled from
     *  inside a running CS2 script and this host has no task runner to nest a
     *  second one on — the same arrangement `close_modal_requested` and
     *  `social_send` use. In this cache the call is the *last* statement of
     *  every site that makes it (script1911's window setup, script1906's tab
     *  click), so deferring reorders nothing observable; a site that needed the
     *  listener to have finished before the next statement would need a real
     *  nested run, and would be a finding rather than a tweak.
     *
     *  A listener may queue another, so the drain loops. */
    struct UITreeNodeRef call_on_resize[RS_CS2_HOST_CALL_ON_RESIZE_MAX];
    int call_on_resize_count;
    int call_on_resize_head;

    /** (component, op index) pairs CC_TRIGGEROP asked to run, drained by the
     *  App's tick through RS_CS2Host_TakeTriggerOp. Queued for the same
     *  reason as call_on_resize: reached from inside a running CS2 script,
     *  and this host has no task runner to nest a second one on. */
    struct RS_CS2TriggerOp trigger_op[RS_CS2_HOST_TRIGGER_OP_MAX];
    int trigger_op_count;
    int trigger_op_head;

    /** Sounds SOUND_SYNTH/SONG/JINGLE asked for, drained by the App's tick
     *  through RS_CS2Host_TakeSound. */
    struct RS_CS2Sound sound[RS_CS2_HOST_SOUND_MAX];
    int sound_count;
    int sound_head;

    /** (component, sub) pairs IF_SCRIPT_TRIGGER asked to send as IF_BUTTON1,
     *  drained by the App's tick through RS_CS2Host_TakeTriggerOpLocal. */
    /* RS_CS2_HOST_TRIGGEROPLOCAL_MAX entries (4.2 KB each, 67 KB), made by
     * the first if_scripttrigger a script raises: a client that never raises
     * one -- every CS1 revision -- never holds the ring. */
    struct RS_CS2TriggerOpLocal* triggeroplocal;
    int triggeroplocal_count;
    int triggeroplocal_head;

    /** The CS2-only tables (struct RS_CS2HostTables); NULL until
     *  RS_CS2Host_MakeTables, and for the whole run under a CS1 revision. */
    struct RS_CS2HostTables* tables;
};

/**
 * Seed the host, including every cache id it drives a feature from.
 *
 * `refs` is the boot's RevConfig id table and may be NULL (tests, and any
 * embedding with no profile). Each id it fails to supply is left at -1, and -1
 * means the running revision has no such script or varbit: the settings-panel
 * mirror and the tile-highlight bridge switch themselves off rather than
 * running whatever script happens to carry rev-239's number on some other
 * cache.
 */
void
RS_CS2Host_Init(
    struct RS_CS2Host* host,
    struct UITree* tree,
    struct CacheProvider* provider,
    struct InvManager* invs,
    struct VarPManager* varps,
    struct VarCManager* varcs,
    struct RevConfigRefs const* refs);

/**
 * Make the CS2-only tables (struct RS_CS2HostTables), once, after
 * RS_CS2Host_Init. Called for a revision whose UI logic is CS2; a CS1 client
 * never makes them. RS_CS2Host_Free frees them.
 */
void
RS_CS2Host_MakeTables(struct RS_CS2Host* host);

/** Arm the var- and inv-transmit hooks a component record declares in the
 *  cache (`onVarpTransmit`/`varpTriggers`, `onInvTransmit`/`inventoryTriggers`).
 *  The runtime `if_seton*transmit` opcodes write the same two tables; this is
 *  the same registration for the half a script never runs. Call it while baking
 *  a pack, before the mount's initial transmit dispatch. */
void
RS_CS2_RegisterCacheTransmitHooks(
    struct RS_CS2Host* host,
    struct UITree* tree,
    struct ToriRS_Component const* src);

/** Give the host the player's skill table. Separate from Init because the
 *  stats outlive a host re-init and Init has enough parameters already. */
void
RS_CS2Host_SetStats(
    struct RS_CS2Host* host,
    struct RS_PlayerStats* stats);

/** Signal that a skill changed: bumps stat_change_serial and flags a
 *  stat-transmit re-dispatch. The stat half of the same reactive loop
 *  NotifyVarChanged and NotifyInvChanged drive. Pass -1 for "all". */
void
RS_CS2Host_NotifyStatChanged(
    struct RS_CS2Host* host,
    int stat_id);

/** Signal that a "misc" transmit value changed — run energy or run weight —
 *  and flag a misc-transmit re-dispatch for the tick. No id: the misc hooks
 *  carry no trigger set, so every registered hook re-runs. Call it only when
 *  the value ACTUALLY changed; the walk touches every component. */
void
RS_CS2Host_NotifyMiscChanged(struct RS_CS2Host* host);

/** Give the host the client's friend/ignore store, the three chat filter modes
 *  it shares with the privacy bar, and this client's world id. Separate from
 *  Init for the same reason SetStats is: all three outlive a host re-init.
 *  `filter_modes` points at RS_UISlots.chat_filter_mode — three ints indexed by
 *  RS_UI_CHAT_FILTER_{PUBLIC,PRIVATE,TRADE}. */
void
RS_CS2Host_SetSocial(
    struct RS_CS2Host* host,
    struct RS_Social* social,
    int* filter_modes,
    int world);

/** Signal that the friend/ignore store changed and flag a friend-transmit
 *  re-dispatch for the tick. No id: IF_SETONFRIENDTRANSMIT carries no trigger
 *  set, so every registered hook re-runs. Wired to UPDATE_FRIENDLIST,
 *  UPDATE_IGNORELIST, FRIENDLIST_LOADED and CHAT_FILTER_SETTINGS. */
void
RS_CS2Host_NotifyFriendChanged(struct RS_CS2Host* host);

/** Point the CHAT_* history opcodes at the client's message store. Every
 *  host that runs scripts or adds messages needs one: those paths assert it. */
void
RS_CS2Host_SetChat(
    struct RS_CS2Host* host,
    struct RS_Chat* chat);

/**
 * Add a message and tell the chatbox scripts about it.
 *
 * The one entry point for anything that has a host, because the two halves
 * belong together: a message the store holds but the transmit channel never
 * announced is a line the cache's chatbox will not draw until something else
 * happens to repaint it. Stamps the client clock, which is the host's to know.
 */
/** The friends-chat and clan commands (rs_cs2_social_ops.c). */
int
RS_CS2Host_ExecSocialOp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostSignatureArgs const* args);

/** PUSH_VARCLANSETTING (74) and PUSH_VARCLAN (76). */
int
RS_CS2Host_PushVarClanSetting(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int setting_id);

int
RS_CS2Host_PushVarClan(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int var_id);

/** A varclan's base type (enum RS_VarClanType), -1 when the cache has none. */
int
RS_CS2Host_VarClanType(
    struct RS_CS2Host const* host,
    int var_id);

/** Queue one outbound request for the App to send (see RS_CS2SocialSend). */
void
RS_CS2Host_SendPush(
    struct RS_CS2Host* host,
    struct RS_CS2SocialSend const* send);

/** The client-state commands (rs_cs2_client_ops.c), given their popped
 *  signature arguments. */
int
RS_CS2Host_ExecClientOp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostSignatureArgs const* args);

/** A line the packet model has already put in the chat store
 *  (game/rs_server_state.c): raise the chat-transmit channel, as
 *  RS_CS2Host_ChatAdd does after its own store write. Nothing when no store
 *  is bound (a headless harness), as there. */
void
RS_CS2Host_NotifyChatAdded(struct RS_CS2Host* host);

void
RS_CS2Host_ChatAdd(
    struct RS_CS2Host* host,
    int type,
    char const* name,
    char const* sender,
    char const* text);

/** Pop the oldest queued outbound social request, FIFO. Returns false when the
 *  queue is empty. The App drains this once per tick and turns each entry into
 *  a packet; nothing else may consume it. */
bool
RS_CS2Host_TakeSocialSend(
    struct RS_CS2Host* host,
    struct RS_CS2SocialSend* out);

/** Pop the oldest component id queued by IF_CALLONRESIZE, FIFO. Returns false
 *  when the queue is empty. The App drains this once per tick and runs each
 *  component's on-resize listener; nothing else may consume it. */
bool
RS_CS2Host_TakeCallOnResize(
    struct RS_CS2Host* host,
    int* out_component_id);

/** Pop the oldest queued CC_TRIGGEROP request, FIFO. Returns false when the
 *  queue is empty. The App drains this once per tick and runs each
 *  component's on_op listener with event_opindex set to op_index; nothing
 *  else may consume it. */
/**
 * Pop the oldest All Settings row use, FIFO. False when the queue is empty.
 *
 * `*out_value` is the row's chosen value, or -1 for a row whose apply hub
 * carries none (every toggle, and both of the Activities buttons). The App
 * drains this once per frame and hands it to the plugin layer, which is where
 * the builtins that implement those rows live.
 */
bool
RS_CS2Host_TakeSettingsAction(
    struct RS_CS2Host* host,
    int* out_setting_id,
    int* out_value);

/**
 * Pop the oldest settings var write waiting to be mirrored to the server:
 * its kind (RS_CS2_SETTINGS_MIRROR_VARBIT / _VARP), id and value.
 *
 * FIFO, and false when the queue is empty. See `settings_mirror_kind` for why
 * a client-side settings write has to reach the server at all.
 */
bool
RS_CS2Host_TakeSettingsMirror(
    struct RS_CS2Host* host,
    int* out_kind,
    int* out_id,
    int* out_value);

/**
 * Queue a settings var write for the server directly, bypassing the "was a
 * hub on the stack" test.
 *
 * For the writers that are not the panel: `TORIRS_SIM_VARBIT`, which exists
 * precisely because nothing in the cache writes these varbits and a headless
 * run has no panel to click. A simulated write that the server never heard
 * about would make every server-side row untestable from a headless run, which
 * is the only way most of them can be tested at all.
 */
void
RS_CS2Host_QueueSettingsMirror(
    struct RS_CS2Host* host,
    int kind,
    int id,
    int value);

/**
 * cc_setobject's model half: on a MODEL widget the obj's 3D interface model,
 * else (or with no model) the obj's icon. What the app's visual task calls
 * once the obj model it waited for is here (or failed: the icon is built from
 * what arrived, as a script that waited did). It writes no pose: the set
 * posed the widget when it ran, as the reference's opcode does, and anything
 * the script wrote over that pose since must stay.
 */
void
RS_CS2Host_SetObjectModelLanded(
    struct RS_CS2Host* host,
    int component_id,
    int obj_id,
    int count,
    int num_mode);

/**
 * A clientscript is about to run, with its arguments already in its locals.
 *
 * The one seam this client has on a script's ARGUMENTS. A hook that fires from
 * inside an opcode (the way the client-layout apply does, off the varbit write
 * that opens its hub) can only see scripts that execute an opcode worth
 * watching, and `settings_colour_input_click` executes none: it plays the
 * panel's click sound and returns. Its arguments -- which row was clicked, and
 * whether the row is enabled -- are the whole of what it says, and they exist
 * only here.
 *
 * @param component_id the component the op was dispatched on, or -1.
 *
 * Deliberately narrow: it claims one script id and ignores every other, so the
 * per-script cost is one integer compare on a path that runs for every hook in
 * the cache.
 */
void
RS_CS2Host_ScriptStarted(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int component_id);

/**
 * Take the colour row waiting for a picker, if any.
 *
 * One shot: the App opens its picker on the request and owns the row from
 * there, so a second frame with nothing new to report answers false rather
 * than re-opening what is already up.
 */
bool
RS_CS2Host_TakeSettingsColourRequest(
    struct RS_CS2Host* host,
    struct RS_CS2SettingsColourRequest* out);

/** The varp a colour row writes, or -1 when the read hub has not named one
 *  yet. See `settings_colour_varp` for where the answer comes from. */
int
RS_CS2Host_SettingsColourVarp(
    struct RS_CS2Host const* host,
    int setting_id);

/** The number-input twin of the two above. */
bool
RS_CS2Host_TakeSettingsNumberRequest(
    struct RS_CS2Host* host,
    struct RS_CS2SettingsNumberRequest* out);

int
RS_CS2Host_SettingsNumberVarp(
    struct RS_CS2Host const* host,
    int setting_id);

/**
 * Drop one scripted entity overlay and the UITree layer it owns.
 *
 * For the App, which is the only thing that can tell that an overlay's subject
 * has left the world -- the script that made it gets no event for that, and an
 * overlay whose npc despawned would otherwise sit in the table forever holding
 * a layer that projects nowhere.
 *
 * A free index is a no-op, matching RS_OverlayDestroy.
 */
void
RS_CS2Host_OverlayReap(struct RS_CS2Host* host, int index);

/** Pop the oldest queued script sound. False when the queue is empty. */
bool
RS_CS2Host_TakeSound(
    struct RS_CS2Host* host,
    struct RS_CS2Sound* out);

/** Take the latest audio settings after a CS2 SET option. Coalesces slider
 *  drags to one snapshot per app tick. */
bool
RS_CS2Host_TakeAudioSettings(
    struct RS_CS2Host* host,
    struct RS_CS2AudioSettings* out);

/** Apply interface 116's varp-only mute/unmute path to the option store. */
void
RS_CS2Host_SyncAudioVarp(
    struct RS_CS2Host* host,
    int varp_id);

/**
 * The value an option holds on a fresh client.
 *
 * RS_CS2Host_Init seeds the three tables from this, and game/rs_prefs.c omits
 * from the preferences file any option still equal to it. Both need the same
 * answer, so it is one function rather than the same constant written twice —
 * a default stated in two places is a default that drifts, and the symptom
 * there would be a saved file that silently re-mutes the client.
 */
int
RS_CS2Host_OptionDefault(
    int kind,
    int option_id);

/**
 * Which table a bare CLIENTOPTION id names: device if that table has the id,
 * game otherwise, and -1 when neither does.
 *
 * The reference throws "Unrecognized client option %d" on the -1 case; this
 * client reports and carries on, because a settings id from a newer cache is
 * not a reason to kill the script that mentioned it.
 */
int
RS_CS2Host_ClientOptionKind(int option_id);

/**
 * Whether this option is one the reference keeps on disk.
 *
 * Not every option is device state. Brightness (device option 6) is applied
 * the moment it is set and never written to the preferences file — the
 * reference's option handler calls the gamma helper directly rather than a
 * `class79` setter — so restoring it at boot would be this client inventing
 * persistence the reference does not have. game/rs_prefs.c asks this before
 * writing an entry and before honouring one it read.
 */
int
RS_CS2Host_OptionPersists(
    int kind,
    int option_id);

/** Read one option table entry. Out-of-range ids read 0, as CS2's GET does. */
int
RS_CS2Host_GetOption(
    struct RS_CS2Host const* host,
    int kind,
    int option_id);

/**
 * Write one option table entry, with the side effects CS2's SET has: the four
 * volume ids are clamped to 0..100, mirrored into the volume_* fields the
 * GETVOLUME* opcodes read, and flagged for the App to push at the mixer.
 *
 * The CS2 SET opcodes and the preferences restore both go through here so a
 * restored volume behaves exactly like a dragged one.
 */
void
RS_CS2Host_SetOption(
    struct RS_CS2Host* host,
    int kind,
    int option_id,
    int value);

/**
 * The interface scale as a percentage, clamped to
 * RS_CS2_UI_SCALE_MIN..RS_CS2_UI_SCALE_MAX. Never 0 — an option table that
 * nothing has written still answers 100 here, so callers can divide by it.
 */
int
RS_CS2Host_UiScalePercent(
    struct RS_CS2Host const* host);

/** The interface presentation filter selected by device option 15. Always one
 *  of RS_CS2_UI_SCALE_MODE_NEAREST..RS_CS2_UI_SCALE_MODE_BICUBIC. */
/**
 * The frame rate the screen is capped to, or 0 for uncapped.
 *
 * The cap is the SCREEN's: the world keeps ticking at its own rate whatever
 * this says, which is why the caller applies it to the draw budget and not to
 * the pacer's period. @see RS_CS2_DEVICEOPTION_FPS_CAP.
 */
int
RS_CS2Host_FrameRateCapFps(struct RS_CS2Host const* host);

/** @see RS_CS2Host::network_kind. */
#define RS_CS2_NETWORK_NONE 0
#define RS_CS2_NETWORK_WIFI 1
#define RS_CS2_NETWORK_CELLULAR 2

/**
 * Tell the host what the device is doing: battery 0..100 (-1 when the device
 * cannot read its battery -- a browser without the Battery Status API; the
 * mobile toplevel hides its battery button on it), whether it is charging,
 * and which link it is on (RS_CS2_NETWORK_*).
 *
 * Cheap and idempotent -- the platform calls it whenever its own reading
 * changes, and a value that has not moved costs a compare.
 */
void
RS_CS2Host_SetDeviceStatus(
    struct RS_CS2Host* host,
    int battery_percent,
    int battery_charging,
    int network_kind);

/**
 * Tell the host what the renderer is doing. Written by the shell (main.c)
 * after every renderer start, read by the Client Settings page.
 * @see RS_CS2Host::renderer_active.
 */
void
RS_CS2Host_SetRendererStatus(
    struct RS_CS2Host* host,
    int active,
    unsigned available,
    int refused,
    int default_kind,
    bool launch_flagged);

/**
 * The RS_CS2_DEVICEOPTION_RENDERER value the renderer should follow now: the
 * stored pick, except RS_CS2_RENDERER_LAUNCH_DEFAULT on a launch that named a
 * renderer flag until the player picks one this session.
 */
int
RS_CS2Host_RendererRequest(struct RS_CS2Host const* host);

int
RS_CS2Host_UiScaleMode(
    struct RS_CS2Host const* host);

bool
RS_CS2Host_TakeTriggerOp(
    struct RS_CS2Host* host,
    struct RS_CS2TriggerOp* out);

/** Pop the oldest queued IF_SCRIPT_TRIGGER request, FIFO. Returns false when
 *  the queue is empty. The App drains this once per tick and sends
 *  IF_BUTTON1(component, sub); nothing else may consume it. */
bool
RS_CS2Host_TakeTriggerOpLocal(
    struct RS_CS2Host* host,
    struct RS_CS2TriggerOpLocal* out);

/**
 * A script-side varp/varbit write: the optimistic value, plus a var-transmit
 * notification when — and only when — the value actually moved.
 *
 * The change gate is load-bearing, not an optimisation. Announcing every write
 * lets a hook that re-asserts the var it watches re-trigger itself forever;
 * announcing none leaves interface 116's slider bobbles grey after the mute
 * icon writes %var3796, because script 7101 re-colours them from that varp's
 * transmit hook and nothing else calls it on that path.
 */
void
RS_CS2Host_ScriptWriteVarp(
    struct RS_CS2Host* host,
    int varp_id,
    int value);

/** True when 3905/3908/3925/3932 push their price as a long (a 241 cache). */
bool
RS_CS2Host_GePricesAreLong(struct RS_CS2Host const* host);

/** The same for a long varp (CS2 65, rev 241). */
void
RS_CS2Host_ScriptWriteVarpLong(
    struct RS_CS2Host* host,
    int varp_id,
    int64_t value);

void
RS_CS2Host_ScriptWriteVarbit(
    struct RS_CS2Host* host,
    int varbit_id,
    int value);

/** Signal that a varp/varc value changed: bumps var_change_serial and flags a
 *  var-transmit re-dispatch for the tick. Wired to the var managers' change
 *  callbacks; safe to call with any/no var id. */
void
RS_CS2Host_NotifyVarChanged(
    struct RS_CS2Host* host,
    int var_id);

/** Signal that an inventory container changed: bumps inv_change_serial and
 *  flags an inv-transmit re-dispatch for the tick. This is the container half
 *  of the same reactive loop NotifyVarChanged drives — without it the CS2
 *  scripts that paint an inventory only ever run at interface-build time, so a
 *  container that arrives afterwards (which is always, for a server-driven
 *  inventory) never reaches the screen. `container_id` < 0 means "unknown,
 *  re-run every hook". */
void
RS_CS2Host_NotifyInvChanged(
    struct RS_CS2Host* host,
    int container_id);

void
RS_CS2Host_SetBridge(
    struct RS_CS2Host* host,
    struct UITreeSceneBridge* bridge);

/** Mirror the live orbit camera into the host so CAM_GETANGLE_XA/YA and
 *  SIDEBAR_CLEARWIDTH answer with the real thing. Call once per logic tick, in script
 *  units (pitch 128..383, yaw 0..2047). A pending CAM_FORCEANGLE wins: the
 *  mirror is skipped until RS_CS2Host_TakeCameraForce has handed it over. */
void
RS_CS2Host_SetCameraAngles(
    struct RS_CS2Host* host,
    int angle_x,
    int angle_y);

/** Consume a pending CAM_FORCEANGLE. Returns true once per script snap and
 *  writes the requested angles; returns false when nothing forced them. */
bool
RS_CS2Host_TakeCameraForce(
    struct RS_CS2Host* host,
    int* out_angle_x,
    int* out_angle_y);

/** Advance CLIENTCLOCK once per game tick. */
void
RS_CS2Host_Tick(struct RS_CS2Host* host);

/**
 * Drop every host-side transmit hook (inv / var / stat) for interface
 * `group_id`, and clear that pack's reactive component listeners
 * (timer, key, transmit, resize, sub_change), including same-group dynamic
 * children. Interaction hooks (click/op/hold/drag) stay on the reused bake —
 * packs like the gameframe install those once and do not re-run on sidebar
 * remount. A block with no remaining interaction slots is freed.
 *
 * Call this when IF_CLOSESUB or a replacing IF_OPENSUB unmounts a group.
 * Hiding alone leaves the nodes in the tree for reuse; without this the
 * host registries keep firing for them (and grow again when onload
 * re-registers under new dynamic uids).
 */
void
RS_CS2Host_ClearHooksForInterfaceGroup(
    struct RS_CS2Host* host,
    int group_id);

/* =========================================================================
 * IF3 text-entry fields (component type 12)
 *
 * The caret and the keyboard for the cache's own editable boxes -- the hiscores
 * name field, the bug-report body, the loot-tracker ignore prompt. The field
 * itself is an ordinary RS_TEXT node flagged `input` (ui/uitree.h); what lives
 * here is everything the field cannot do alone: measuring a candidate line
 * against the font it draws in, and running the three CS2 hooks the scripts
 * hang off it.
 *
 * The app owns the POINTER and the KEYBOARD and calls in; nothing here polls.
 * ========================================================================= */

/** The field holding the caret, by component id, or -1. */
int
RS_CS2_InputFocusId(struct RS_CS2Host* host);

/**
 * Move the caret to `com_id`, or drop it with -1.
 *
 * Dispatches `on_input_focus_changed` on the field that LOST the caret, and not
 * on the one that took it. Both directions are a defensible reading of the
 * opcode's name; only one is a defensible reading of what the cache hangs off
 * it. `torirs_hiscores_from_text` (7527) reads the box and runs the lookup, so
 * firing on entry would search for the text you clicked in to replace, and
 * would do it again on every click into the box.
 */
void
RS_CS2_InputSetFocus(
    struct RS_CS2Host* host,
    int com_id);

/**
 * One key event for the focused field, in the `LibToriRS_KeyEvent` encoding
 * (`key_typed` = OSRS key code with `key_pressed` 0, or `key_typed` -1 with
 * `key_pressed` carrying the character).
 *
 * Returns nonzero when an available focused field consumed it, including keys
 * it does nothing with. Hidden or input-suppressed fields keep logical focus
 * but receive no keyboard events; ui_host supplies native availability. A focused text box that
 * let an unhandled letter through to the onKey broadcast would switch a sidebar
 * tab while you typed a name.
 */
int
RS_CS2_InputKey(
    struct RS_CS2Host* host,
    struct UITreeHost const* ui_host,
    int key_typed,
    int key_pressed);

/** The Grand Exchange and trading-post commands (rs_cs2_market_ops.c) that
 *  read no config: 3903-3913 and 3914-3926. */
int
RS_CS2Host_ExecMarketOp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostSignatureArgs const* args);

struct PktUpdateTradingPost;

/** UPDATE_TRADINGPOST, decoded (struct PktUpdateTradingPost): the offer list
 *  replaces the one held, or `present` 0 drops it. */
void
RS_CS2Host_ApplyTradingPost(
    struct RS_CS2Host* host,
    struct PktUpdateTradingPost const* list,
    int64_t now_ms);

/** A login succeeded: drop the friends chat, both clans and the Grand Exchange
 *  offers, as the client does after reading the login response. The varclan
 *  profile survives, as it does there. */
void
RS_CS2Host_ResetSocialForLogin(struct RS_CS2Host* host);

/** Releases what the host owns (the world map state, the CS2-only tables);
 *  the host itself is the caller's storage. */
void
RS_CS2Host_Free(struct RS_CS2Host* host);

/** The group_* commands (rs_cs2_client_ops.c). */
int
RS_CS2Host_ExecGroupOp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* request);

/**
 * CS2VM2 host_exec callback. Expects CS2VM_USER(thread) == RS_CS2Host*.
 * Never reads disk: missing clientscript / component / sprite / font / enum /
 * struct / obj / model stages into host->pending and returns YIELD.
 */
int
RS_CS2Host_Exec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request);
/* --- session checkpoint (replay/replay_checkpoint.h) ---------------------
 * A private copy of everything a session packet or a clientscript wrote into
 * the host: its own state, the friends chat, the clan and group stores, the
 * Grand Exchange, the transmit hooks, and the queues the App drains per tick.
 * The App's wiring and what the device reports are left as the restore finds
 * them (rs_cs2_host.c says which fields those are). The host must have no
 * request in flight at either end. */
struct RS_CS2Host*
RS_CS2Host_CheckpointTake(struct RS_CS2Host const* host);

void
RS_CS2Host_CheckpointRestore(
    struct RS_CS2Host* host,
    struct RS_CS2Host const* cp);

/** Accepts NULL. */
void
RS_CS2Host_CheckpointFree(struct RS_CS2Host* cp);

size_t
RS_CS2Host_CheckpointBytes(struct RS_CS2Host const* cp);

int
RS_CS2Host_CheckpointEqual(
    struct RS_CS2Host const* a,
    struct RS_CS2Host const* b,
    char* why,
    int why_cap);

#endif /* RS_CS2_HOST_H */
