#ifndef SRC_GAME_CS2_OUTBOX_H
#define SRC_GAME_CS2_OUTBOX_H

/*
 * THE OUTBOX: what the client scripts ask of everyone outside the interface --
 * the server, the mixer, the window -- in the order they asked.
 *
 * A script has no socket. The op that sends in the reference (a public line, a
 * dialog's answer, a notice to the server's script) puts a record here, and the
 * App turns the records into packets, first to last, when that script has ended
 * and before the next one starts (app/app_cs2_outbox.c). One list, so what a
 * script sends reaches the server in the order the script sent it, whatever
 * kinds it mixes; and a script that comes after another's close finds the
 * interface gone.
 *
 * Two of the reference's ops do not act where they stand but at the END of the
 * script that ran them: the picked ops (cc_triggerop) and then if_close.
 * RS_CS2_ScriptEnd (game/cs2_call.h) puts those here.
 *
 * A record owns what it says and names no pointer: nothing a later script does
 * to the widget it came from changes it.
 */

#include "game/cs2_records.h"

#include <stdint.h>

#define RS_CS2_HOST_SOCIAL_NAME_LEN 32
/* A bug report's two fields are each accepted up to 500 characters. */
#define RS_CS2_HOST_SOCIAL_TEXT_LEN 501

/** The packets whose arguments are names, texts and a few numbers. */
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
    /** RESUME_COUNTDIALOG (3104). The number rides in `text`: that is the form
     *  the opcode pops it in. */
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

struct RS_CS2SocialSend
{
    int kind; /* enum RS_CS2SocialSendKind */
    /** Target player: the four list ops and MESSAGE_PRIVATE. */
    char name[RS_CS2_HOST_SOCIAL_NAME_LEN];
    /** Message body: MESSAGE_PRIVATE, MESSAGE_PUBLIC and CHEAT. */
    char text[RS_CS2_HOST_SOCIAL_TEXT_LEN];
    /** public / private / trade: CHAT_SETMODE only. */
    int modes[3];
    /** Where the line goes, MESSAGE_PUBLIC's type byte: 0 said aloud, 2 to
     *  the friends chat. MESSAGE_PUBLIC only; its colour and effect are still
     *  prefixes of `text` (net_out_chat_line takes them off). */
    int chat_type;
    /** A second text: BUG_REPORT's instructions. */
    char text2[RS_CS2_HOST_SOCIAL_TEXT_LEN];
    /** Per-kind integer arguments; see enum RS_CS2SocialSendKind. */
    int values[4];
    /** RESUME_COUNTDIALOG_LONG's amount. */
    int64_t long_value;
};

enum RS_CS2SoundKind
{
    RS_CS2_SOUND_SYNTH = 0,
    RS_CS2_SOUND_SONG,
    RS_CS2_SOUND_JINGLE,
    RS_CS2_SOUND_SONG_WITHSECONDARY,
};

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

/** What a RS_CS2SettingsVar writes. */
#define RS_CS2_SETTINGS_MIRROR_VARBIT 0
#define RS_CS2_SETTINGS_MIRROR_VARP 1

/** One account setting an All Settings row wrote (RS_CS2Host_QueueSettingsMirror). */
struct RS_CS2SettingsVar
{
    int kind;
    int id;
    int value;
};

/** An op picked by a script or a key, for the server: IF_BUTTON<op_index>. The
 *  widget as it was when the op was picked. */
struct RS_CS2WidgetOp
{
    int component_id;
    /** Where the packet addresses it: a script-made child by its container and
     *  its index, anything else by itself and -1. */
    int target;
    int sub;
    /** UITREE_NO_OBJ for none. */
    int obj_id;
    /** The ops the cache arms on it; the server's IF_SETEVENTS overrides. */
    unsigned click_mask;
    int op_index;
};

/** if_scripttrigger (2929): typed arguments for one of the server's scripts. The
 *  strings follow the record; RS_CS2_OutTriggerStrings finds them. */
#define RS_CS2_SCRIPT_TRIGGER_ARGS_MAX 16
struct RS_CS2ScriptTrigger
{
    int component_id;
    int child;
    /** The child, or the first argument where there is none: what a revision
     *  without the packet is told, as an IF_BUTTON1. */
    int sub;
    int crc;
    int obj_id; /* -1 for none */
    char signature[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX + 1];
    int values[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX];
};

enum RS_CS2OutKind
{
    /** struct RS_CS2SocialSend. */
    RS_CS2_OUT_SEND,
    /** struct RS_CS2ScriptTrigger. */
    RS_CS2_OUT_SCRIPT_TRIGGER,
    /** struct RS_CS2WidgetOp. */
    RS_CS2_OUT_WIDGET_OP,
    /** int: the component whose "continue" was pressed. */
    RS_CS2_OUT_RESUME_PAUSEBUTTON,
    /** Nothing: close the modals and tell the server. */
    RS_CS2_OUT_CLOSE_MODAL,
    /** Nothing: ask the server to log out. */
    RS_CS2_OUT_LOGOUT,
    /** int: 1 shows the soft keyboard, 0 hides it. */
    RS_CS2_OUT_KEYBOARD,
    /** struct RS_CS2SettingsVar. */
    RS_CS2_OUT_SETTINGS_VAR,
    /** struct RS_CS2Sound. */
    RS_CS2_OUT_SOUND,
    RS_CS2_OUT_KIND_COUNT
};

/** What every record starts with; its payload follows. */
struct RS_CS2Out
{
    int kind; /* enum RS_CS2OutKind */
    int pad;
};

/** Add one. `payload` is that kind's, copied; NULL for a kind that has none. */
void
RS_CS2_OutPush(
    struct RS_CS2Records* outbox,
    enum RS_CS2OutKind kind,
    void const* payload);

/** Add a script trigger: `strings` holds one text for every argument whose
 *  letter in `trigger->signature` is not 'i'. */
void
RS_CS2_OutPushScriptTrigger(
    struct RS_CS2Records* outbox,
    struct RS_CS2ScriptTrigger const* trigger,
    char const* const strings[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX]);

/** Add a settings write, or give its value to the one already waiting: a row
 *  used twice is one value to send, and the last is the answer. */
void
RS_CS2_OutPushSettingsVar(
    struct RS_CS2Records* outbox,
    struct RS_CS2SettingsVar const* setting);

/** `record`'s payload; it must be of that kind. */
void const*
RS_CS2_OutPayload(
    struct RS_CS2Out const* record,
    enum RS_CS2OutKind kind);

/** A script trigger's texts, NULL for the int arguments. They live in the record. */
void
RS_CS2_OutTriggerStrings(
    struct RS_CS2Out const* record,
    char const* strings[RS_CS2_SCRIPT_TRIGGER_ARGS_MAX]);

/** How many hold the frame: all but the settings writes, which may wait for a
 *  session that can carry them. */
int
RS_CS2_OutPending(struct RS_CS2Records const* outbox);

char const*
RS_CS2_OutKindName(enum RS_CS2OutKind kind);

#endif
