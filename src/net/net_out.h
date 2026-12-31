#ifndef SRC_NET_NET_OUT_H
#define SRC_NET_NET_OUT_H

/*
 * Outbound packet builders. Each writes an ISAAC-encrypted opcode byte
 * (reference Packet.pIsaac) followed by the payload — including the var-u8 /
 * var-u16 length byte(s) for variable packets, since the send path is raw
 * bytes — into a caller buffer, returning the byte count. Wire opcodes are
 * resolved through the revision table from canonical PKTOUT_NAME_* values;
 * a builder returns -1 when the packet is absent from the revision (caller
 * skips sending) or on overflow.
 *
 * Payload layouts follow the authoritative LostCity_Server client-packet
 * decoders (engine/src/network/game/client/codec Decoder.ts files).
 */

#include "isaac.h"
#include "rev/gameproto_revisions.h"

#include <stdint.h>

/** Native rev-239 opcode 2929 notification. Types are selected by CRC on the
 * server; integers use ZigZag/LEB128 and strings are NUL-terminated. */
int net_out_if_script_trigger(struct GameProtoRevTable const* rev,
    struct Isaac* random_out, uint8_t* buf, int cap, int crc, int component_id,
    int child, int object_id, const char* signature, const int* values,
    const char* const* strings);

/** Encrypt+write one opcode byte for a canonical out-name.
 *  Returns 1, or -1 when the revision lacks the packet. */
int
net_out_opcode(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int out_name);

/* Each builder returns total bytes written into buf, or -1 on
 * overflow / packet-absent-from-revision. */

/* -- keepalive / timers ------------------------------------------------- */
int
net_out_no_timeout(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap);
int
net_out_idle_timer(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap);
int
net_out_map_build_complete(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap);

/** SEND_PING_REPLY: the ping's two values back, with the frame rate. */
int
net_out_send_ping_reply(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int value1,
    int value2,
    int fps);

/** WINDOW_STATUS: Display layout mode 0/1/2 + canvas size; encoded per revision. */
int
net_out_window_status(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int mode,
    int width,
    int height);

/* -- interface ---------------------------------------------------------- */
int
net_out_if_button(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int component_id);
/** IF_BUTTON1..10: op `op_num` of an IF3 component. `sub` is the grid cell the
 *  click landed in, or -1 for a plain widget. */
int
net_out_if_button_op(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int component_id,
    int sub);
/** IF_BUTTON1..10 on an object-backed IF3 child. Rev239's collapsed packet
 * carries the object id as its item/component discriminator. */
int
net_out_if_button_obj_op(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int component_id,
    int sub,
    int obj_id);
/** CLICK_WORLD_MAP: the absolute tile a world-map click landed on. */
int
net_out_click_world_map(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int level,
    int abs_x,
    int abs_z);
int
net_out_resume_pausebutton(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int component_id,
    int sub_id);
int
net_out_close_modal(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap);
int
net_out_exit_freecam(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap);
int
net_out_resume_countdialog(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int amount);
/* The clientscript dialog resumes (3104..3106, 3114, 3115): the answer to the
 * server's prompt, as the command's own argument. */
int
net_out_resume_namedialog(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* name);
int
net_out_resume_stringdialog(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* text);
int
net_out_resume_countdialog_long(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int64_t amount);
int
net_out_resume_objdialog(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int obj_id);
/* bug_report (3116): the two free-text fields and the template id. */
int
net_out_bug_report(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* description, char const* instructions, int template_id);
/* chat_sendabusereport (5002), SEND_SNAPSHOT at rev 239. `rule_id` is what the
 * wire carries: the script's rule minus one. */
int
net_out_send_snapshot(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* name, int rule_id, int mute);
/* Friends chat (legacy clan chat). `name` NULL on JOIN_LEAVE is a leave. */
int
net_out_friendchat_join_leave(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* name);
int
net_out_friendchat_kick(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* name);
int
net_out_friendchat_setrank(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    char const* name, int rank);
/* Clans: the full-state requests and the three moderation requests, each
 * about member `member_index` of clan `clan_id`. */
int
net_out_clanchannel_full_request(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int clan_id);
int
net_out_clansettings_full_request(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int clan_id);
int
net_out_clanchannel_kickuser(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int clan_id, int member_index, char const* name);
int
net_out_affinedclansettings_addbanned_fromchannel(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int clan_id, int member_index, char const* name);
int
net_out_affinedclansettings_setmuted_fromchannel(
    struct GameProtoRevTable const* rev, struct Isaac* random_out, uint8_t* buf, int cap,
    int clan_id, int member_index, int muted, char const* name);
int
net_out_tut_clickside(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int tab);

/* -- movement ----------------------------------------------------------- */
/* Reference tryMove packet: var-u8 [len=2*min(route_len,25)+3] + ctrl(1) +
 * startX(2) + startZ(2) + up to 24 signed (dx,dz) byte pairs. route uses the
 * collision_map_try_route layout ([0] = destination, ascending toward the
 * source); start = route[route_len-1] + base (scene tile -> absolute). */
/** Native sailing direction. heading is a compass point in 0..15. */
int
net_out_set_heading(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int heading);

int
net_out_move_gameclick(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int base_x,
    int base_z,
    int const* route_x,
    int const* route_z,
    int route_len,
    int ctrl_held);
int
net_out_move_opclick(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int base_x,
    int base_z,
    int const* route_x,
    int const* route_z,
    int route_len,
    int ctrl_held);
/* Minimap walk: gameclick body + the 14-byte anticheat trailer
 * (clickX, clickY, cameraYaw, 57, minimapAngle, minimapZoom, 89,
 *  playerFineX, playerFineZ, nearest, 63). */
int
net_out_move_minimapclick(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int base_x,
    int base_z,
    int const* route_x,
    int const* route_z,
    int route_len,
    int ctrl_held,
    int click_x,
    int click_y,
    int camera_yaw,
    int minimap_angle,
    int minimap_zoom,
    int player_fine_x,
    int player_fine_z,
    int nearest);

/* -- held-item / inventory-component ops -------------------------------- */
/* op is 1..5 (OPHELD1..OPHELD5 etc). */
/* The COMPONENT op number rev-239's backpack carries for OPHELD<n> (n 1..5),
 * 0 for anything else.  The mapping is not consecutive (2, 3, 4, 6, 7): op 1
 * is the generic Use row and op 5 a plain component action.  Anything that
 * speaks to the backpack in its own op space -- notably app_minimenu.c's cell
 * flash, which re-enters the cell's cc_setonop handler -- must translate
 * through this and not pass the OPHELD index, because op 1 there is the
 * shift-click-drop chain and running it drops the item. */
int
net_out_opheld_component_op(int op_num);

int
net_out_opheld(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int obj_id,
    int slot,
    int component_id);
/* OPHELD op `op_num` (1..5) with its submenu entry `subop` (0-based, the
 * obj record's `subaction=<op>,<subop + 1>,...`) as IF_SUBOP; -1 when the
 * revision has none. See net_out.c. */
int
net_out_opheld_subop(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int subop,
    int obj_id,
    int slot,
    int component_id);
int
net_out_opheldt(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int obj_id,
    int slot,
    int component_id,
    int spell_component_id);
int
net_out_opheldu(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int obj_id,
    int slot,
    int component_id,
    int use_obj_id,
    int use_slot,
    int use_component_id);
int
net_out_inv_button(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int obj_id,
    int slot,
    int component_id);
/**
 * INV_BUTTOND / IfButtonD — drag release.
 *
 * Classic (lc254 / lc245_2): p{2|4} src_com, p2 from_slot, p2 to_slot, p1 mode.
 * Rev-230: 16-byte dual-endpoint frame naming both widgets (see net_out.c);
 * `mode` is unused there. Empty slots send obj_id = -1.
 */
int
net_out_inv_buttond(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int src_com,
    int src_obj,
    int src_slot,
    int dst_com,
    int dst_obj,
    int dst_slot,
    int mode);

/* -- world entity ops --------------------------------------------------- */
int
net_out_oploc(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int abs_x,
    int abs_z,
    int loc_id);
int
net_out_oploct(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int abs_x,
    int abs_z,
    int loc_id,
    int spell_component_id);
int
net_out_oplocu(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int abs_x,
    int abs_z,
    int loc_id,
    int use_obj_id,
    int use_slot,
    int use_component_id);
int
net_out_opnpc(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int npc_slot);
/* A boat hull's op 1..5 (OPWORLDENTITY1..5), by world-entity index. */
int
net_out_opworldentity(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int index);
/* Examine: the revision's OPNPC6 / OPLOC6 (proto_out_has tells whether it
 * has one). The text is the server's reply. */
int
net_out_opnpc6(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int npc_type);
int
net_out_oploc6(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int loc_id);
int
net_out_opnpct(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int npc_slot,
    int spell_component_id);
int
net_out_opnpcu(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int npc_slot,
    int use_obj_id,
    int use_slot,
    int use_component_id);
int
net_out_opobj(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int abs_x,
    int abs_z,
    int obj_id);
int
net_out_opobjt(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int abs_x,
    int abs_z,
    int obj_id,
    int spell_component_id);
int
net_out_opobju(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int abs_x,
    int abs_z,
    int obj_id,
    int use_obj_id,
    int use_slot,
    int use_component_id);
int
net_out_opplayer(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int op_num,
    int player_slot);
int
net_out_opplayert(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int player_slot,
    int spell_component_id);
int
net_out_opplayeru(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int player_slot,
    int use_obj_id,
    int use_slot,
    int use_component_id);

/* -- chat / social ------------------------------------------------------ */
/** A public line as it was typed: "wave:hello", "green:shake:hello". On an
 *  OldSchool revision the colour's and the effect's name are taken off it and
 *  sent as numbers, as the reference does where it builds this packet (deob
 *  Statics.method13580); a name that is none of them stays in the text. Of a
 *  LostCity revision the line goes as it is, in plain yellow.
 *  `chat_type`: 0 said aloud, 2 to the friends chat. */
int
net_out_chat_line(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    char const* text,
    int chat_type);
/** The same with the colour and effect known already. `colour_effect` is the pair the wire carries
 * as two bytes and every other surface carries as one int: high byte the chat colour, low byte the
 * effect (the same packing PLAYER_INFO's inbound chat block uses). 0 is plain yellow, which is what
 * a client with no chat-style selector always sends. */
int
net_out_message_public(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    char const* text,
    int colour_effect);
int
net_out_message_private(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int64_t to_name37,
    char const* text);
int
net_out_client_cheat(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    char const* text);
int
net_out_chat_setmode(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int public_mode,
    int private_mode,
    int trade_mode);
int
net_out_friendlist_add(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int64_t name37);
int
net_out_friendlist_del(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int64_t name37);
int
net_out_ignorelist_add(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int64_t name37);
int
net_out_ignorelist_del(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int64_t name37);
int
net_out_report_abuse(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int64_t name37,
    int reason,
    int moderator_mute);

/* -- misc --------------------------------------------------------------- */
/**
 * LostCity 225's REBUILD_GETMAPS: the map files a REBUILD_NORMAL named that the
 * client lacks, `count` of them, each a kind (0 terrain, 1 locs) and a square.
 * Sent even when empty, as the reference sends it.
 */
int
net_out_rebuild_getmaps(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int count,
    int32_t const* kind,
    int32_t const* map_x,
    int32_t const* map_z);
int
net_out_idk_savedesign(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    int gender,
    int const idkit[7],
    int const colours[5]);
/** var-u16 tracking blob reply (stub payload allowed: len 0). */
int
net_out_event_tracking(
    struct GameProtoRevTable const* rev,
    struct Isaac* random_out,
    uint8_t* buf,
    int cap,
    uint8_t const* data,
    int len);

#endif
