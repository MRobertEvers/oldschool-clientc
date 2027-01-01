#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_wire.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "streams/player_info_write.h"
#include "streams/player_info_layout.h"

#include "torirsserver/wire/core/wire_runclientscript.h"
#include "torirsserver/torirs_server_scene.h"
#include "torirsserver/torirs_server_zone.h"


#include "rsprot_buf.h"
#include "rsprot_exec.h"

#include "packets/ambientsound_start.h"
#include "packets/if_clearinv.h"
#include "packets/loc_merge.h"
#include "packets/map_anim_specific.h"
#include "packets/set_player_op.h"
#include "packets/update_friendlist.h"
#include "packets/update_ignorelist.h"
#include "packets/update_inv_full.h"
#include "packets/update_inv_partial.h"
#include "3rd/rsprot/gen/rsprot_tables.h"
#include "packets/ambientsound_stop.h"
#include "packets/cam_lookat_v3.h"
#include "packets/cam_moveto_v3.h"
#include "packets/cam_moveto_cycles_v3.h"
#include "packets/cam_rotateto_coordinate_v3.h"
#include "packets/cam_shake.h"
#include "packets/cam_unlock.h"
#include "packets/chat_filter_settings.h"
#include "packets/if_closesub.h"
#include "packets/if_movesub.h"
#include "packets/if_opensub.h"
#include "packets/if_opentop.h"
#include "packets/if_setangle.h"
#include "packets/if_setanim.h"
#include "packets/if_setcolour.h"
#include "packets/if_setevents_v2.h"
#include "packets/if_sethide.h"
#include "packets/if_setmodel_v2.h"
#include "packets/if_setnpchead.h"
#include "packets/if_setnpchead_active.h"
#include "packets/if_setobject.h"
#include "packets/if_setplayerhead.h"
#include "packets/if_setplayermodel_basecolour.h"
#include "packets/if_setplayermodel_bodytype.h"
#include "packets/if_setplayermodel_obj.h"
#include "packets/if_setplayermodel_self.h"
#include "packets/if_setposition.h"
#include "packets/if_setrotatespeed.h"
#include "packets/if_setscrollpos.h"
#include "packets/if_settext.h"
#include "packets/loc_add_change_v2.h"
#include "packets/loc_anim.h"
#include "packets/loc_del.h"
#include "packets/map_anim.h"
#include "packets/map_projanim_v2.h"
#include "packets/scriptedproj_add.h"
#include "packets/message_game.h"
#include "packets/midi_jingle.h"
#include "packets/update_stockmarket_slot_v2.h"
#include "packets/varp_long.h"
#include "packets/midi_song_stop.h"
#include "packets/midi_song_v2.h"
#include "packets/midi_song_withsecondary.h"
#include "packets/obj_add.h"
#include "packets/obj_count.h"
#include "packets/obj_del.h"
#include "packets/obj_enabled_ops.h"
#include "packets/rebuild_normal_v2.h"
#include "packets/rebuild_region_v2.h"
#include "packets/set_map_flag_v2.h"
#include "packets/sound_area.h"
#include "packets/synth_sound.h"
#include "packets/update_inv_stoptransmit.h"
#include "packets/update_runenergy.h"
#include "packets/update_runweight.h"
#include "packets/update_stat_v2.h"
#include "packets/update_zone_full_follows.h"
#include "packets/update_zone_partial_enclosed.h"
#include "packets/update_zone_partial_follows.h"
#include "packets/varp_large.h"
#include "packets/varp_small.h"

#include <assert.h>
#include "rsprot_buf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The OSRS wire for one revision, WIRE_REV (241 on): this file is included by
 * wire/osrs<N>/osrs<N>_wire.c, which says only which revision it is. Nothing
 * below names a revision; every byte comes from RSProt for WIRE_REV:
 *
 *   - every fixed-layout server prot by running the GENERATED codec in
 *     3rd/rsprot/packets/ for the revision in the encode direction -- the
 *     function the client's executor at that revision runs to read it;
 *   - the zone sub-packet ordinals from RSProt's runtime table for the
 *     revision (rsprot_rev_table), by prot name;
 *   - a packet the revision has no codec row for (LOC_MERGE at 242 and on)
 *     is not sent -- the absence is RSProt's, not a test here;
 *   - PLAYER_INFO's tail from the revision's generated layout
 *     (player_info_layout_write); NPC_INFO's and WORLDENTITY_INFO's records
 *     are torirs_server_encode.c's, from the same layouts.
 *
 * Writers RSProt's codecs write by hand (friend and ignore entries,
 * RUNCLIENTSCRIPT, the inventories) are its codecs too, run on a message.
 */

#ifndef WIRE_REV
#error "include this from wire/osrs<N>/osrs<N>_wire.c, which defines WIRE_REV"
#endif
/* RSProt's revision: the base revision's own unless the shim names a derived
 * one (osrs243_<n>_wire.c: osrs243 with wide ids). */
#ifndef WIRE_RSPROT_REV
#define WIRE_RSPROT_REV RSPROT_OSRS_ID(WIRE_REV)
#endif
/* The appearance block's shape: v5, unless a derived shim names its wide one. */
#ifndef WIRE_APPEARANCE
#define WIRE_APPEARANCE APPEARANCE_ENC_V5
#endif
/* The highest npc type: TRANSFORMATION's two bytes, unless a derived shim's
 * are four. */
/* The wide set: 0 unless a derived shim names its own. */
#ifndef WIRE_WIDE_IDS
#define WIRE_WIDE_IDS 0u
#endif
#ifndef WIRE_NPC_TYPE_MAX
#define WIRE_NPC_TYPE_MAX TORIRSSERVER_NPC_CONFIG_MAX
#endif

/* Client -> server: the same revision's inbound decoder. */
#include "torirsserver/wire/osrs/osrs_inbound.u.h"

/* ------------------------------------------------------------------ */
/* Running a codec into an RsprotBuf                                    */
/* ------------------------------------------------------------------ */

/* The largest packet a client accepts. This was 1024, and a REBUILD_REGION for
 * an instance of two map squares (320 zones in its window, ~1130 bytes) came
 * out cut at 1024: the client could not parse it, never rebuilt, and the
 * player could not walk in the copy (Children of the Sun's tail, 2026-10-29).
 * The overflow is checked below without assert(), which OPT builds drop. */
#define WOSRS_PACKET_MAX 40000

static void
wosrs_run(struct RsprotBuf* buf, RsprotVersionRange const* ranges, int count, void* msg)
{
    uint8_t tmp[WOSRS_PACKET_MAX];
    RsprotBuf b;
    RsprotExec x;
    RsprotCodecFn fn = rsprot_version_pick(ranges, count, ((RsprotRev){ WIRE_RSPROT_REV }));

    /* Every table this file names has a row at every revision that includes
     * it (the overlay's report lists them); a NULL here is a generator
     * regression, not a runtime case. */
    assert(fn);
    rsprot_buf_wrap(&b, tmp, (int32_t)sizeof(tmp));
    rsprot_exec_encode(&x, &b);
    fn(&x, msg);
    assert(rsprot_exec_ok(&x));
    if( b.err )
    {
        fprintf(stderr, "torirsserver: an osrs%d packet outgrew %d bytes\n", WIRE_REV, WOSRS_PACKET_MAX);
        abort();
    }
    rsprot_pdata(buf, tmp, (size_t)b.wpos);
}

#define WOSRS(TABLE, MSG) wosrs_run(buf, TABLE, TABLE##_count, &(MSG))

/* Does the revision carry this packet? Its codec table answers. */
static int
wosrs_has_codec(RsprotVersionRange const* ranges, int count)
{
    return rsprot_version_pick(ranges, count, ((RsprotRev){ WIRE_RSPROT_REV })) != NULL;
}

/* ------------------------------------------------------------------ */
/* Opcode resolution                                                   */
/* ------------------------------------------------------------------ */

static int
wosrs_opcode(int pkt_name)
{
    /* A revision with no LOC_MERGE codec row (242 on) does not send it,
     * neither as its own prot nor inside a zone. */
    if( pkt_name == PKT_NAME_LOC_MERGE && !wosrs_has_codec(rsprot_loc_merge_out, rsprot_loc_merge_out_count) )
        return -1;
    return wire_prot_in_code(&WIRE_PROTS, pkt_name);
}

static int
wosrs_size(int wire_opcode)
{
    return wire_prot_in_size(&WIRE_PROTS, wire_opcode);
}

static char const*
wosrs_prot_name(int wire_opcode)
{
    return wire_prot_in_protname(&WIRE_PROTS, wire_opcode);
}

static int
wosrs_out_size(int wire_opcode)
{
    return wire_prot_out_size(&WIRE_PROTS, wire_opcode);
}

static int
wosrs_out_name(int wire_opcode)
{
    return wire_prot_out_name(&WIRE_PROTS, wire_opcode);
}

static char const*
wosrs_out_prot_name(int wire_opcode)
{
    return wire_prot_out_protname(&WIRE_PROTS, wire_opcode);
}

/* The enclosed sub-packet ordinal: the place of the prot's name in the
 * revision's UPDATE_ZONE_PARTIAL_ENCLOSED order (RSProt's runtime table; RSProx's
 * IndexedZoneProtDecoder). -1 for a prot the revision has no ordinal for. */
static int
wosrs_zone_sub(int pkt_name)
{
    static const struct
    {
        int pkt_name;
        char const* prot;
    } k_zone_prots[] = {
        { PKT_NAME_LOC_DEL, "LOC_DEL" },
        { PKT_NAME_OBJ_COUNT, "OBJ_COUNT" },
        { PKT_NAME_MAP_ANIM, "MAP_ANIM" },
        { PKT_NAME_SOUND_AREA, "SOUND_AREA" },
        { PKT_NAME_LOC_ADD_CHANGE, "LOC_ADD_CHANGE_V2" },
        { PKT_NAME_OBJ_ADD, "OBJ_ADD" },
        { PKT_NAME_LOC_ANIM, "LOC_ANIM" },
        { PKT_NAME_OBJ_DEL, "OBJ_DEL" },
        { PKT_NAME_OBJ_REVEAL, "OBJ_ENABLED_OPS" },
        { PKT_NAME_MAP_PROJANIM, "MAP_PROJANIM_V2" },
        { PKT_NAME_SCRIPTEDPROJ_ADD, "SCRIPTEDPROJ_ADD" },
        { PKT_NAME_LOC_MERGE, "LOC_MERGE" },
    };
    RsprotRevTable const* table = rsprot_rev_table(((RsprotRev){ WIRE_RSPROT_REV }));

    assert(table);
    for( size_t i = 0; i < sizeof(k_zone_prots) / sizeof(k_zone_prots[0]); i++ )
    {
        if( k_zone_prots[i].pkt_name != pkt_name )
            continue;
        for( int ordinal = 0; ordinal < table->zone_count; ordinal++ )
        {
            if( strcmp(table->zone_order[ordinal], k_zone_prots[i].prot) == 0 )
                return ordinal;
        }
        return -1;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Interfaces                                                          */
/* ------------------------------------------------------------------ */

static void
wosrs_if_opentop(struct RsprotBuf* buf, int interface_id)
{
    MsgIfOpenTop m = { 0 };
    m.interface_id = interface_id;
    WOSRS(rsprot_if_opentop_out, m);
}

static void
wosrs_if_opensub(struct RsprotBuf* buf, int interface_id, int dest_uid, int type)
{
    MsgIfOpenSub m = { 0 };
    m.interface_id = interface_id;
    m.destination_combined_id = dest_uid;
    m.type = type;
    WOSRS(rsprot_if_opensub_out, m);
}

static void
wosrs_if_closesub(struct RsprotBuf* buf, int dest_uid)
{
    MsgIfCloseSub m = { 0 };
    m.combined_id = dest_uid;
    WOSRS(rsprot_if_closesub_out, m);
}

static void
wosrs_if_movesub(struct RsprotBuf* buf, int source_uid, int dest_uid)
{
    MsgIfMoveSub m = { 0 };
    m.source_combined_id = source_uid;
    m.destination_combined_id = dest_uid;
    WOSRS(rsprot_if_movesub_out, m);
}

/* Two masks, the button ops in the second -- see w239_if_setevents. */
static void
wosrs_if_setevents(
    struct RsprotBuf* buf,
    int component_uid,
    int start,
    int end,
    uint32_t events1,
    uint32_t events2)
{
    MsgIfSetEventsV2 m = { 0 };
    m.combined_id = component_uid;
    m.start = start;
    m.end = end;
    m.events1 = (int32_t)events1;
    m.events2 = (int32_t)events2;
    WOSRS(rsprot_if_setevents_v2_out, m);
}

static void
wosrs_if_setcolour(struct RsprotBuf* buf, int component_uid, int colour)
{
    MsgIfSetColour m = { 0 };
    m.combined_id = component_uid;
    m.colour15_bit_packed = colour;
    WOSRS(rsprot_if_setcolour_out, m);
}

static void
wosrs_if_sethide(struct RsprotBuf* buf, int component_uid, int hide)
{
    MsgIfSetHide m = { 0 };
    m.combined_id = component_uid;
    m.hidden = hide ? 1 : 0;
    WOSRS(rsprot_if_sethide_out, m);
}

static void
wosrs_if_setmodel(struct RsprotBuf* buf, int component_uid, int model_id)
{
    MsgIfSetModelV2 m = { 0 };
    m.combined_id = component_uid;
    m.model = model_id;
    WOSRS(rsprot_if_setmodel_v2_out, m);
}

static void
wosrs_if_setobject(struct RsprotBuf* buf, int component_uid, int obj_id, int value)
{
    MsgIfSetObject m = { 0 };
    m.combined_id = component_uid;
    m.obj = obj_id;
    m.count = value;
    WOSRS(rsprot_if_setobject_out, m);
}

static void
wosrs_if_setposition(struct RsprotBuf* buf, int component_uid, int x, int y)
{
    MsgIfSetPosition m = { 0 };
    m.combined_id = component_uid;
    m.x = x;
    m.y = y;
    WOSRS(rsprot_if_setposition_out, m);
}

static void
wosrs_if_setscroll(struct RsprotBuf* buf, int component_uid, int position)
{
    MsgIfSetScrollPos m = { 0 };
    m.combined_id = component_uid;
    m.scroll_pos = position;
    WOSRS(rsprot_if_setscrollpos_out, m);
}

static void
wosrs_if_setrotatespeed(struct RsprotBuf* buf, int component_uid, int x_speed, int y_speed)
{
    MsgIfSetRotateSpeed m = { 0 };
    m.combined_id = component_uid;
    m.x_speed = x_speed;
    m.y_speed = y_speed;
    WOSRS(rsprot_if_setrotatespeed_out, m);
}

static void
wosrs_if_setangle(struct RsprotBuf* buf, int component_uid, int zoom, int angle_x, int angle_y)
{
    MsgIfSetAngle m = { 0 };
    m.combined_id = component_uid;
    m.zoom = zoom;
    m.angle_x = angle_x;
    m.angle_y = angle_y;
    WOSRS(rsprot_if_setangle_out, m);
}

static void
wosrs_if_setnpchead_active(struct RsprotBuf* buf, int component_uid, int index)
{
    MsgIfSetNpcHeadActive m = { 0 };
    m.combined_id = component_uid;
    m.index = index;
    WOSRS(rsprot_if_setnpchead_active_out, m);
}

static void
wosrs_if_setplayermodel_basecolour(struct RsprotBuf* buf, int component_uid, int index, int colour)
{
    MsgIfSetPlayerModelBaseColour m = { 0 };
    m.combined_id = component_uid;
    m.index = index;
    m.colour = colour;
    WOSRS(rsprot_if_setplayermodel_basecolour_out, m);
}

static void
wosrs_if_setplayermodel_bodytype(struct RsprotBuf* buf, int component_uid, int body_type)
{
    MsgIfSetPlayerModelBodyType m = { 0 };
    m.combined_id = component_uid;
    m.body_type = body_type;
    WOSRS(rsprot_if_setplayermodel_bodytype_out, m);
}

static void
wosrs_if_setplayermodel_obj(struct RsprotBuf* buf, int component_uid, int obj_id)
{
    MsgIfSetPlayerModelObj m = { 0 };
    m.combined_id = component_uid;
    m.obj = obj_id;
    WOSRS(rsprot_if_setplayermodel_obj_out, m);
}

static void
wosrs_if_setplayermodel_self(struct RsprotBuf* buf, int component_uid, int copy_objs)
{
    MsgIfSetPlayerModelSelf m = { 0 };
    m.combined_id = component_uid;
    m.copy_objs = copy_objs;
    WOSRS(rsprot_if_setplayermodel_self_out, m);
}

static void
wosrs_if_settext(struct RsprotBuf* buf, int uid, const char* text)
{
    MsgIfSetText m = { 0 };
    m.combined_id = uid;
    m.text = text ? text : "";
    WOSRS(rsprot_if_settext_out, m);
}

static void
wosrs_if_setnpchead(struct RsprotBuf* buf, int uid, int npc_id)
{
    MsgIfSetNpcHead m = { 0 };
    m.combined_id = uid;
    m.npc = npc_id;
    WOSRS(rsprot_if_setnpchead_out, m);
}

static void
wosrs_if_setanim(struct RsprotBuf* buf, int uid, int anim_id)
{
    MsgIfSetAnim m = { 0 };
    m.combined_id = uid;
    m.anim = anim_id;
    WOSRS(rsprot_if_setanim_out, m);
}

static void
wosrs_if_setplayerhead(struct RsprotBuf* buf, int uid)
{
    MsgIfSetPlayerHead m = { 0 };
    m.combined_id = uid;
    WOSRS(rsprot_if_setplayerhead_out, m);
}

/* ------------------------------------------------------------------ */
/* Player state                                                        */
/* ------------------------------------------------------------------ */

static void
wosrs_message_game(struct RsprotBuf* buf, int type, const char* name, const char* text)
{
    MsgMessageGame m = { 0 };
    m.type = type;
    m.name_present = name ? 1 : 0;
    m.name = name;
    m.message = text ? text : "";
    WOSRS(rsprot_message_game_out, m);
}

static void
wosrs_varp_small(struct RsprotBuf* buf, int varp, int value)
{
    MsgVarpSmall m = { 0 };
    m.id = varp;
    m.value = value;
    WOSRS(rsprot_varp_small_out, m);
}

static void
wosrs_varp_large(struct RsprotBuf* buf, int varp, int value)
{
    MsgVarpLarge m = { 0 };
    m.id = varp;
    m.value = value;
    WOSRS(rsprot_varp_large_out, m);
}

static void
wosrs_update_runenergy(struct RsprotBuf* buf, int hundredths)
{
    MsgUpdateRunEnergy m = { 0 };
    m.runenergy = hundredths;
    WOSRS(rsprot_update_runenergy_out, m);
}

static void
wosrs_update_runweight(struct RsprotBuf* buf, int kilograms)
{
    MsgUpdateRunWeight m = { 0 };
    m.runweight = kilograms;
    WOSRS(rsprot_update_runweight_out, m);
}

/* The boosted level in both level fields, as w239_update_stat explains. */
static void
wosrs_update_stat(struct RsprotBuf* buf, int stat, int level, int xp, int boosted)
{
    MsgUpdateStatV2 m = { 0 };
    (void)level;
    m.stat = stat;
    m.current_level = boosted;
    m.invisible_boosted_level = boosted;
    m.experience = xp;
    WOSRS(rsprot_update_stat_v2_out, m);
}

static void
wosrs_set_map_flag(struct RsprotBuf* buf, int level, int x, int z)
{
    MsgSetMapFlagV2 m = { 0 };
    m.coord_grid_packed = ((level & 0x3) << 28) | ((x & 0x3fff) << 14) | (z & 0x3fff);
    WOSRS(rsprot_set_map_flag_v2_out, m);
}

static void
wosrs_unset_map_flag(struct RsprotBuf* buf)
{
    MsgSetMapFlagV2 m = { 0 };
    m.coord_grid_packed = -1;
    WOSRS(rsprot_set_map_flag_v2_out, m);
}

/* Two bytes; the private filter has its own packet (see w239_chat_filter). */
static void
wosrs_chat_filter(struct RsprotBuf* buf, int public_, int private_, int trade)
{
    MsgChatFilterSettings m = { 0 };
    (void)private_;
    m.public_chat_filter = public_;
    m.trade_chat_filter = trade;
    WOSRS(rsprot_chat_filter_settings_out, m);
}

/* ------------------------------------------------------------------ */
/* Sound                                                               */
/* ------------------------------------------------------------------ */

static void
wosrs_synth_sound(struct RsprotBuf* buf, int id, int loops, int delay)
{
    MsgSynthSound m = { 0 };
    m.id = id;
    m.loops = loops;
    m.delay = delay;
    WOSRS(rsprot_synth_sound_out, m);
}

static void
wosrs_midi_song(
    struct RsprotBuf* buf,
    int id,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed)
{
    MsgMidiSongV2 m = { 0 };
    m.id = id;
    m.fade_out_delay = fade_out_delay;
    m.fade_out_speed = fade_out_speed;
    m.fade_in_delay = fade_in_delay;
    m.fade_in_speed = fade_in_speed;
    WOSRS(rsprot_midi_song_v2_out, m);
}

static void
wosrs_midi_song_withsecondary(
    struct RsprotBuf* buf,
    int primary_id,
    int secondary_id,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed)
{
    MsgMidiSongWithSecondary m = { 0 };
    m.primary_id = primary_id;
    m.secondary_id = secondary_id;
    m.fade_out_delay = fade_out_delay;
    m.fade_out_speed = fade_out_speed;
    m.fade_in_delay = fade_in_delay;
    m.fade_in_speed = fade_in_speed;
    WOSRS(rsprot_midi_song_withsecondary_out, m);
}

static void
wosrs_midi_song_stop(struct RsprotBuf* buf, int fade_out_delay, int fade_out_speed)
{
    MsgMidiSongStop m = { 0 };
    m.fade_out_delay = fade_out_delay;
    m.fade_out_speed = fade_out_speed;
    WOSRS(rsprot_midi_song_stop_out, m);
}

static void
wosrs_midi_jingle(struct RsprotBuf* buf, int id, int length_ms)
{
    MsgMidiJingle m = { 0 };
    m.id = id;
    m.length_in_millis = length_ms;
    WOSRS(rsprot_midi_jingle_out, m);
}

static void
wosrs_varp_long(struct RsprotBuf* buf, int id, int64_t value)
{
    MsgVarpLong m = { 0 };
    m.id = id;
    m.high = (int32_t)(value >> 32);
    m.low = (int32_t)(value & 0xFFFFFFFF);
    WOSRS(rsprot_varp_long_out, m);
}

/* The escaped form every 241 slot takes (first_state 7, version 2): `status`
 * after it, 8-byte price and gold, no extension. RSProx index 4426 [97]:
 * "slot=3, version=2, status=1, id=hunting_ojibway_bird_snare (10006),
 * price=21, count=6"; the empty slot [106] is status 0 with nothing set. */
static void
wosrs_update_stockmarket_slot(
    struct RsprotBuf* buf,
    int slot,
    int status,
    int obj,
    int64_t price,
    int count,
    int completed_count,
    int64_t completed_gold)
{
    MsgUpdateStockmarketSlotV2 m = { 0 };
    m.slot = slot;
    m.first_state = 7;
    m.version = 2;
    m.status = status;
    m.obj = obj;
    m.price = price;
    m.count = count;
    m.completed_count = completed_count;
    m.completed_gold = completed_gold;
    WOSRS(rsprot_update_stockmarket_slot_v2_out, m);
}

static void
wosrs_ambientsound_start(struct RsprotBuf* buf, int id, int fade)
{
    MsgAmbientSoundStart m = { 0 };
    m.id = id;
    m.fade = fade ? 1 : 0;
    WOSRS(rsprot_ambientsound_start_out, m);
}

static void
wosrs_ambientsound_stop(struct RsprotBuf* buf, int fade)
{
    MsgAmbientSoundStop m = { 0 };
    m.fade = fade ? 1 : 0;
    WOSRS(rsprot_ambientsound_stop_out, m);
}

/* ------------------------------------------------------------------ */
/* Social and inventories -- unchanged bodies                          */
/* ------------------------------------------------------------------ */

/* FriendListLoaded: zero bytes, as at 239. */
static void
wosrs_friendlist_loaded(struct RsprotBuf* buf, int status)
{
    (void)buf;
    (void)status;
}

/* UPDATE_FRIENDLIST: one entry, RSProt's codec run on a one-entry list (the
 * packet is its entries back to back, with no count). "" for a friend never
 * renamed: Jagex's rows carry one only after a rename (RSProx index 236 [3]:
 * 7 of the 94 in the login dump), and the name twice reads as one. */
static void
wosrs_friend_entry(struct RsprotBuf* buf, const char* name, const char* previous,
                 int match_previous, int world, int rank)
{
    MsgUpdateFriendListEntry e = { 0 };
    MsgUpdateFriendList m = { 0 };

    e.added = match_previous ? 1 : 0;
    e.name = name ? name : "";
    e.previous_name = previous ? previous : "";
    e.world_id = world;
    e.rank = rank & 0xff;
    e.properties = 0;
    e.world_name = "";
    e.platform = 0;
    e.world_flags = 0;
    e.notes = "";
    m.count = 1;
    m.entries = &e;
    WOSRS(rsprot_update_friendlist_out, m);
}

/* UPDATE_IGNORELIST: one entry, as above. */
static void
wosrs_ignore_entry(struct RsprotBuf* buf, const char* name, const char* previous)
{
    MsgUpdateIgnoreListEntry e = { 0 };
    MsgUpdateIgnoreList m = { 0 };

    e.flags = 0x1;
    e.name = name ? name : "";
    e.previous_name = previous ? previous : "";
    e.note = "";
    m.count = 1;
    m.entries = &e;
    WOSRS(rsprot_update_ignorelist_out, m);
}

/* UPDATE_INV_FULL and UPDATE_INV_PARTIAL, whole, through RSProt's codecs: the
 * slot order and every field's transform are the revision's row. The
 * component is sent as -1 (gCombinedId -1, as Jagex's server sends it). An
 * empty slot is id -1 with a count of 0. */
static void
wosrs_inv_full(struct RsprotBuf* buf, int uid, int container, int const* obj_ids,
             int const* counts, int slot_count)
{
    static MsgUpdateInvFullSlot slots[MSG_UPDATE_INV_FULL_MAX_SLOTS];
    MsgUpdateInvFull m = { 0 };

    (void)uid;
    assert(slot_count >= 0);
    assert(slot_count <= MSG_UPDATE_INV_FULL_MAX_SLOTS);
    for( int i = 0; i < slot_count; i++ )
    {
        int const occupied = obj_ids[i] >= 0;

        memset(&slots[i], 0, sizeof(slots[i]));
        slots[i].id = occupied ? obj_ids[i] : -1;
        slots[i].count = occupied ? counts[i] : 0;
    }
    m.combined_id = -1;
    m.inventory_id = container;
    m.capacity = slot_count;
    m.slots = slots;
    WOSRS(rsprot_update_inv_full_out, m);
}

/* `slot_ids` names each changed slot; an empty one carries no count. */
static void
wosrs_inv_partial(struct RsprotBuf* buf, int uid, int container, int const* slot_ids,
                int const* obj_ids, int const* counts, int changed)
{
    static MsgUpdateInvPartialSlot slots[MSG_UPDATE_INV_PARTIAL_MAX_SLOTS];
    MsgUpdateInvPartial m = { 0 };

    (void)uid;
    assert(changed >= 0);
    assert(changed <= MSG_UPDATE_INV_PARTIAL_MAX_SLOTS);
    for( int i = 0; i < changed; i++ )
    {
        memset(&slots[i], 0, sizeof(slots[i]));
        slots[i].slot = slot_ids[i];
        slots[i].id = obj_ids[i] >= 0 ? obj_ids[i] : -1;
        slots[i].count = counts[i];
    }
    m.combined_id = -1;
    m.inventory_id = container;
    m.count = changed;
    m.slots = slots;
    WOSRS(rsprot_update_inv_partial_out, m);
}

static void
wosrs_inv_stop_transmit(struct RsprotBuf* buf, int component_uid, int inv_id)
{
    MsgUpdateInvStopTransmit m = { 0 };
    (void)component_uid;
    m.inventory_id = inv_id;
    WOSRS(rsprot_update_inv_stoptransmit_out, m);
}

/* RUNCLIENTSCRIPT: RSProt's runclientscript.c, one layout for 240 on. */
static void
wosrs_run_clientscript(
    struct RsprotBuf* buf,
    int script_id,
    const char* types,
    int const* intv,
    const char* const* strv,
    int argc)
{
    struct WireClientScriptArg args[WIRE_RUNCLIENTSCRIPT_ARG_MAX] = { 0 };

    if( argc < 0 || argc > WIRE_RUNCLIENTSCRIPT_ARG_MAX )
    {
        buf->err |= RSPROT_BUF_ERR_RANGE;
        return;
    }
    for( int i = 0; i < argc; i++ )
    {
        args[i].int_value = intv ? intv[i] : 0;
        args[i].string_value = strv ? strv[i] : NULL;
    }
    if( !wire_encode_runclientscript(buf, script_id, types, args, argc) )
        buf->err |= RSPROT_BUF_ERR_RANGE;
}

/* ------------------------------------------------------------------ */
/* Camera                                                              */
/* ------------------------------------------------------------------ */

/* CAM_MOVETO_V3 / CAM_LOOKAT_V3 (the V2 prots went at 241). The extra
 * heightRelative byte is 0 -- the height is the V2 meaning. */
static void
wosrs_cam_moveto(struct RsprotBuf* buf, int x, int z, int height, int rate, int rate2)
{
    MsgCamMoveToV3 m = { 0 };
    m.x = x;
    m.z = z;
    m.height = height;
    m.rate = rate;
    m.rate2 = rate2;
    m.height_relative = 0;
    WOSRS(rsprot_cam_moveto_v3_out, m);
}

/* The eased pair. height_relative is 0 (an absolute height) and
 * track_target 0, as every recorded send has them (RSProx 4293 [174..205]). */
static void
wosrs_cam_moveto_cycles(struct RsprotBuf* buf, int x, int z, int height, int cycles,
                       int ignore_terrain, int easing)
{
    MsgCamMoveToCyclesV3 m = { 0 };
    m.x = x;
    m.z = z;
    m.height = height;
    m.cycles = cycles;
    m.ignore_terrain = ignore_terrain;
    m.easing_id = easing;
    m.height_relative = 0;
    WOSRS(rsprot_cam_moveto_cycles_v3_out, m);
}

static void
wosrs_cam_rotateto_coordinate(struct RsprotBuf* buf, int x, int z, int height, int cycles, int easing)
{
    MsgCamRotateToCoordinateV3 m = { 0 };
    m.x = x;
    m.z = z;
    m.height = height;
    m.cycles = cycles;
    m.easing_id = easing;
    m.height_relative = 0;
    m.track_target = 0;
    WOSRS(rsprot_cam_rotateto_coordinate_v3_out, m);
}

static void
wosrs_cam_lookat(struct RsprotBuf* buf, int x, int z, int height, int rate, int rate2)
{
    MsgCamLookAtV3 m = { 0 };
    m.x = x;
    m.z = z;
    m.height = height;
    m.rate = rate;
    m.rate2 = rate2;
    m.height_relative = 0;
    WOSRS(rsprot_cam_lookat_v3_out, m);
}

static void
wosrs_cam_shake(struct RsprotBuf* buf, int axis, int random, int amplitude, int rate)
{
    MsgCamShake m = { 0 };
    m.axis = axis;
    m.random = random;
    m.amplitude = amplitude;
    m.rate = rate;
    WOSRS(rsprot_cam_shake_out, m);
}

/* CAM_UNLOCK: RSProt cam_unlock's row for the revision. */
static void
wosrs_cam_unlock(struct RsprotBuf* buf, int unlock)
{
    MsgCamUnlock m = { 0 };
    m.unlock = unlock;
    WOSRS(rsprot_cam_unlock_out, m);
}

/* ------------------------------------------------------------------ */
/* Map                                                                 */
/* ------------------------------------------------------------------ */

static void
wosrs_rebuild_normal(
    struct RsprotBuf* buf,
    int world_area,
    int zone_x,
    int zone_z,
    const int32_t* keys,
    int key_squares)
{
    MsgRebuildNormalV2 m = { 0 };
    (void)keys;
    (void)key_squares;
    m.world_area = world_area;
    m.zone_x = zone_x;
    m.zone_z = zone_z;
    WOSRS(rsprot_rebuild_normal_v2_out, m);
}

static void
wosrs_rebuild_region(
    struct RsprotBuf* buf,
    int zone_x,
    int zone_z,
    int reload,
    int32_t const* zones,
    int distinct_squares,
    int32_t const* keys)
{
    /* No key block at this layout (V2): map archives are plain from 237. */
    (void)keys;
    static MsgRebuildRegionV2 m;

    _Static_assert(sizeof(m.zones) / sizeof(m.zones[0]) ==
                       TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                           TORIRSSERVER_MAPINSTANCE_SCENE_ZONES,
                   "the codec's grid is the instance window");
    memset(&m, 0, sizeof(m));
    m.zone_x = zone_x;
    m.zone_z = zone_z;
    m.reload = reload ? 1 : 0;
    m.distinct_mapsquare_count = distinct_squares;
    memcpy(m.zones, zones, sizeof(m.zones));
    WOSRS(rsprot_rebuild_region_v2_out, m);
}

/* REBUILD_WORLDENTITY_V4's head (RSProt: v1 for 237 on); the encoder appends the zone grid. */
static void
wosrs_rebuild_worldentity(struct RsprotBuf* buf, int base_x, int base_z, int source_squares)
{
    rsprot_p2_12(buf, base_x);
    rsprot_p2_12(buf, base_z);
    rsprot_p2_12(buf, source_squares);
}


/* ------------------------------------------------------------------ */
/* Zones                                                               */
/* ------------------------------------------------------------------ */

static void
wosrs_zone_header(struct RsprotBuf* buf, int pkt_name, int zone_x, int zone_z, int level)
{
    switch( pkt_name )
    {
    case PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS:
    {
        MsgUpdateZoneFullFollows m = { 0 };
        m.zone_x = zone_x;
        m.zone_z = zone_z;
        m.level = level;
        WOSRS(rsprot_update_zone_full_follows_out, m);
        break;
    }
    case PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS:
    {
        MsgUpdateZonePartialFollows m = { 0 };
        m.zone_x = zone_x;
        m.zone_z = zone_z;
        m.level = level;
        WOSRS(rsprot_update_zone_partial_follows_out, m);
        break;
    }
    default: /* PARTIAL_ENCLOSED */
    {
        MsgDesktopUpdateZonePartialEnclosed m = { 0 };
        m.zone_x = zone_x;
        m.zone_z = zone_z;
        m.level = level;
        WOSRS(rsprot_update_zone_partial_enclosed_out, m);
        break;
    }
    }
}

#define OSRS_LOC_OPS_ALL_SHOWN 0x1f

/*
 * The zone sub-packets, by codec. The value conversions are w239_zone_payload's
 * and are explained there: the 0-based op slot (key - 1 on the wire), the
 * client player index for LOC_MERGE and the projectile ends, the heights
 * times four, the absolute packed destination.
 */
static int
wosrs_zone_payload(
    struct RsprotBuf* buf,
    int pkt_name,
    const struct ToriRSServerZoneEvent* event,
    int pos,
    int props)
{
    switch( pkt_name )
    {
    case PKT_NAME_LOC_ADD_CHANGE:
    {
        MsgLocAddChangeV2 m = { 0 };
        Rsprot_MsgLocAddChangeV2_opsElem ops[5];
        int count = 0;

        for( int i = 0; i < 5; i++ )
        {
            if( event->ops.name[i][0] == '\0' )
                continue;
            ops[count].key = i + 1;
            ops[count].value = event->ops.name[i];
            count++;
        }
        m.ops = ops;
        m.ops_count = count;
        m.op_flags = event->ops.flags & OSRS_LOC_OPS_ALL_SHOWN;
        m.loc_properties_packed = props;
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        WOSRS(rsprot_loc_add_change_v2_out, m);
        return 1;
    }
    case PKT_NAME_LOC_DEL:
    {
        MsgLocDel m = { 0 };
        m.loc_properties_packed = props;
        m.coord_in_zone_packed = pos;
        WOSRS(rsprot_loc_del_out, m);
        return 1;
    }
    case PKT_NAME_LOC_ANIM:
    {
        MsgLocAnim m = { 0 };
        m.loc_properties_packed = props;
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        WOSRS(rsprot_loc_anim_out, m);
        return 1;
    }
    case PKT_NAME_MAP_ANIM:
    {
        MsgMapAnim m = { 0 };
        m.height = event->src_height;
        m.id = event->id;
        m.delay = event->start_delay;
        m.coord_in_zone_packed = pos;
        WOSRS(rsprot_map_anim_out, m);
        return 1;
    }
    case PKT_NAME_SOUND_AREA:
    {
        MsgSoundArea m = { 0 };
        m.coord_in_zone_packed = pos;
        m.drop_off_range = event->old_count;
        m.range = event->count;
        m.delay = event->start_delay;
        m.loops = event->shape;
        m.id = event->id;
        WOSRS(rsprot_sound_area_out, m);
        return 1;
    }
    case PKT_NAME_LOC_MERGE:
    {
        MsgLocMerge m = { 0 };

        if( !wosrs_has_codec(rsprot_loc_merge_out, rsprot_loc_merge_out_count) )
            return 0;
        m.min_x = event->west;
        m.min_z = event->south;
        m.max_x = event->east;
        m.max_z = event->north;
        m.index = ToriRSServer_WirePlayerIndex(event->player_pid);
        m.loc_properties_packed = props;
        m.id = event->id;
        m.start = event->start_cycle;
        m.end = event->end_cycle;
        m.coord_in_zone_packed = pos;
        WOSRS(rsprot_loc_merge_out, m);
        return 1;
    }
    case PKT_NAME_MAP_PROJANIM:
    {
        MsgMapProjAnimV2 m = { 0 };
        m.start_time = event->start_delay;
        m.coord_in_zone_packed = pos;
        m.progress = event->arc;
        m.id = event->id;
        m.end_time = event->end_delay;
        m.end_packed = ((event->dst_level & 3) << 28) | ((event->dst_x & 0x3fff) << 14) |
                       (event->dst_z & 0x3fff);
        m.end_height = event->heights_raw ? event->dst_height : event->dst_height * 4;
        m.source_index = event->source < 0 ? event->source - 1 : event->source;
        m.angle = event->peak;
        m.start_height = event->heights_raw ? event->src_height : event->src_height * 4;
        m.target_index = event->target < 0 ? event->target - 1 : event->target;
        WOSRS(rsprot_map_projanim_v2_out, m);
        return 1;
    }
    /*
     * ScriptedProjAddDecoder (RSProx; RSProt carries the revision's row). The source is the shot's own
     * tile (`pos`) and the target an absolute CoordGrid, each with an actor
     * index the client prefers when it can find it (deob class56.method1476);
     * the index convention is MAP_PROJANIM_V2's. Heights are raw -- the deob
     * subtracts them from the ground as they are -- and the four sub-tile
     * offsets are 0 in every recorded shot.
     */
    case PKT_NAME_SCRIPTEDPROJ_ADD:
    {
        MsgScriptedProjAdd m = { 0 };
        m.curve_script_a = event->curve_a;
        m.source_index = event->source < 0 ? event->source - 1 : event->source;
        m.source_height = event->src_height;
        m.target_height = event->dst_height;
        m.id = event->id;
        m.target_index = event->target < 0 ? event->target - 1 : event->target;
        m.end_time = event->end_delay;
        m.slot = event->slot;
        m.start_time = event->start_delay;
        m.curve_script_t = event->curve_t;
        m.target_coord_packed = ((event->dst_level & 3) << 28) |
                                ((event->dst_x & 0x3fff) << 14) | (event->dst_z & 0x3fff);
        m.curve_script_h = event->curve_h;
        m.coord_in_zone_packed = pos;
        WOSRS(rsprot_scriptedproj_add_out, m);
        return 1;
    }
    case PKT_NAME_OBJ_REVEAL:
    {
        MsgObjEnabledOps m = { 0 };
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        m.op_flags = 0xff;
        WOSRS(rsprot_obj_enabled_ops_out, m);
        return 1;
    }
    case PKT_NAME_OBJ_DEL:
    {
        MsgObjDel m = { 0 };
        m.id = event->id;
        m.coord_in_zone_packed = pos;
        m.quantity = event->count;
        WOSRS(rsprot_obj_del_out, m);
        return 1;
    }
    case PKT_NAME_OBJ_COUNT:
    {
        MsgObjCount m = { 0 };
        m.old_quantity = event->old_count;
        m.coord_in_zone_packed = pos;
        m.new_quantity = event->count;
        m.id = event->id;
        WOSRS(rsprot_obj_count_out, m);
        return 1;
    }
    case PKT_NAME_OBJ_ADD:
    {
        MsgObjAdd m = { 0 };
        m.coord_in_zone_packed = pos;
        m.time_until_public = 0;
        m.ownership_type = 0;
        m.id = event->id;
        m.never_becomes_public = 0;
        m.op_flags = 0xff;
        m.time_until_despawn = event->despawn_ticks & 0xffff;
        m.quantity = event->count;
        WOSRS(rsprot_obj_add_out, m);
        return 1;
    }
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* The tables                                                          */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Packets the encoder used to write per revision                      */
/* ------------------------------------------------------------------ */

static void
wosrs_if_clearinv(struct RsprotBuf* buf, int component_uid)
{
    MsgIfClearInv m = { 0 };

    m.combined_id = component_uid;
    WOSRS(rsprot_if_clearinv_out, m);
}

/* `primary`: the op is the player's left-click option (priority 1). */
static void
wosrs_set_player_op(struct RsprotBuf* buf, int slot, int primary, const char* text)
{
    MsgSetPlayerOp m = { 0 };

    m.id = slot;
    m.priority = primary ? 1 : 0;
    m.op = text ? text : "";
    WOSRS(rsprot_set_player_op_out, m);
}

/* `coord_packed`: CoordInBuildArea.packedMedium -- the zone's corner tile in
 * the build area (a multiple of 8) for x and z, and the tile in the zone. */
static void
wosrs_map_anim_specific(struct RsprotBuf* buf, int id, int height, int delay, int coord_packed)
{
    MsgMapAnimSpecific m = { 0 };

    m.id = id;
    m.height = height;
    m.delay = delay;
    m.coord_in_build_area_packed = coord_packed;
    WOSRS(rsprot_map_anim_specific_out, m);
}

/* PLAYER_INFO: the GPI sections, then the tail from the revision's layout. */
static void
wosrs_player_info(
    struct RsprotBuf* buf,
    struct RsprotPlayerInfoWriter* state,
    const struct RsprotPlayerUpdate* updates,
    int count)
{
    PlayerInfoV6Write const* layout = player_info_v6_write(((RsprotRev){ WIRE_RSPROT_REV }));

    assert(layout);
    player_info_layout_write(buf, state, updates, count, layout);
}

static const struct ToriRSServerWirePayload k_wosrs_payload = {
    .if_clearinv = wosrs_if_clearinv,
    .set_player_op = wosrs_set_player_op,
    .map_anim_specific = wosrs_map_anim_specific,
    .player_info = wosrs_player_info,
    .message_private = ToriRSServer_WireMessagePrivateOsrs,
    .if_movesub = wosrs_if_movesub,
    .if_setcolour = wosrs_if_setcolour,
    .if_sethide = wosrs_if_sethide,
    .if_setmodel = wosrs_if_setmodel,
    .if_setobject = wosrs_if_setobject,
    .if_setposition = wosrs_if_setposition,
    .if_setscroll = wosrs_if_setscroll,
    .if_setrotatespeed = wosrs_if_setrotatespeed,
    .if_setangle = wosrs_if_setangle,
    .if_setnpchead_active = wosrs_if_setnpchead_active,
    .if_setplayermodel_basecolour = wosrs_if_setplayermodel_basecolour,
    .if_setplayermodel_bodytype = wosrs_if_setplayermodel_bodytype,
    .if_setplayermodel_obj = wosrs_if_setplayermodel_obj,
    .if_setplayermodel_self = wosrs_if_setplayermodel_self,
    .message_game = wosrs_message_game,
    .if_settext = wosrs_if_settext,
    .if_setnpchead = wosrs_if_setnpchead,
    .if_setanim = wosrs_if_setanim,
    .if_setplayerhead = wosrs_if_setplayerhead,
    .set_map_flag = wosrs_set_map_flag,
    .unset_map_flag = wosrs_unset_map_flag,
    .chat_filter = wosrs_chat_filter,
    .synth_sound = wosrs_synth_sound,
    .midi_song = wosrs_midi_song,
    .midi_song_stop = wosrs_midi_song_stop,
    .midi_song_withsecondary = wosrs_midi_song_withsecondary,
    .midi_jingle = wosrs_midi_jingle,
    .update_stockmarket_slot = wosrs_update_stockmarket_slot,
    .varp_long = wosrs_varp_long,
    .ambientsound_start = wosrs_ambientsound_start,
    .ambientsound_stop = wosrs_ambientsound_stop,
    .friendlist_loaded = wosrs_friendlist_loaded,
    .friend_entry = wosrs_friend_entry,
    .friendchat_full = ToriRSServer_WireFriendchatFullOsrs,
    .friendchat_user = ToriRSServer_WireFriendchatUserOsrs,
    .message_friendchannel = ToriRSServer_WireMessageFriendchannelOsrs,
    .inv_full = wosrs_inv_full,
    .inv_partial = wosrs_inv_partial,
    .inv_stop_transmit = wosrs_inv_stop_transmit,
    .run_clientscript = wosrs_run_clientscript,
    .ignore_entry = wosrs_ignore_entry,
    .zone_header = wosrs_zone_header,
    .zone_payload = wosrs_zone_payload,
    .cam_moveto = wosrs_cam_moveto,
    .cam_lookat = wosrs_cam_lookat,
    .cam_moveto_cycles = wosrs_cam_moveto_cycles,
    .cam_rotateto_coordinate = wosrs_cam_rotateto_coordinate,
    .cam_shake = wosrs_cam_shake,
    .cam_unlock = wosrs_cam_unlock,
    .rebuild_region = wosrs_rebuild_region,
    .rebuild_worldentity = wosrs_rebuild_worldentity,
    .if_opentop = wosrs_if_opentop,
    .if_opensub = wosrs_if_opensub,
    .if_closesub = wosrs_if_closesub,
    .if_setevents = wosrs_if_setevents,
    .varp_small = wosrs_varp_small,
    .varp_large = wosrs_varp_large,
    .update_runenergy = wosrs_update_runenergy,
    .update_runweight = wosrs_update_runweight,
    .update_stat = wosrs_update_stat,
    .rebuild_normal = wosrs_rebuild_normal,
};

/* Every one of these has a writer above, or a hook its send site in
 * torirs_server_encode.c calls. LOC_MERGE is added where the revision has
 * its codec (wosrs_transcribed). */
static const int k_wosrs_transcribed[] = {
    /* Friends chat: the shared writers in torirs_server_wire.c (RSProt's one
     * 222..242 row each). */
    PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL, PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_SINGLEUSER,
    PKT_NAME_MESSAGE_FRIENDCHANNEL,
    /* MessagePrivateEncoder through the `message_private` hook: display name,
     * world, 24-bit counter, crown, then the packed text. */
    PKT_NAME_MESSAGE_PRIVATE,
    PKT_NAME_IF_OPENTOP,       PKT_NAME_IF_OPENSUB,      PKT_NAME_IF_CLOSESUB,
    PKT_NAME_IF_MOVESUB,       PKT_NAME_IF_RESYNC_V2,    PKT_NAME_IF_CLEARINV,
    PKT_NAME_IF_SETEVENTS,     PKT_NAME_IF_SETCOLOUR,
    PKT_NAME_IF_SETHIDE,       PKT_NAME_IF_SETMODEL,     PKT_NAME_IF_SETOBJECT,
    PKT_NAME_IF_SETPOSITION,   PKT_NAME_IF_SETSCROLLPOS,
    PKT_NAME_IF_SETROTATESPEED, PKT_NAME_IF_SETANGLE,
    PKT_NAME_IF_SETNPCHEAD_ACTIVE,
    PKT_NAME_IF_SETPLAYERMODEL_BASECOLOUR,
    PKT_NAME_IF_SETPLAYERMODEL_BODYTYPE,
    PKT_NAME_IF_SETPLAYERMODEL_OBJ,
    PKT_NAME_IF_SETPLAYERMODEL_SELF,
    PKT_NAME_VARP_SMALL,       PKT_NAME_VARP_LARGE,
    PKT_NAME_UPDATE_RUNENERGY, PKT_NAME_UPDATE_RUNWEIGHT, PKT_NAME_UPDATE_STAT,
    PKT_NAME_REBUILD_NORMAL,   PKT_NAME_REBUILD_REGION,
    PKT_NAME_CAM_MOVETO_CYCLES, PKT_NAME_CAM_ROTATETO_COORDINATE,
    PKT_NAME_CAM_MOVETO,       PKT_NAME_CAM_LOOKAT,      PKT_NAME_CAM_SHAKE,
    PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS, PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS,
    PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED,
    PKT_NAME_LOC_ADD_CHANGE,   PKT_NAME_LOC_DEL,         PKT_NAME_LOC_ANIM,
    PKT_NAME_MAP_ANIM,         PKT_NAME_OBJ_ADD,         PKT_NAME_OBJ_DEL,
    PKT_NAME_OBJ_COUNT,        PKT_NAME_MAP_PROJANIM,
    PKT_NAME_SOUND_AREA,
    PKT_NAME_SCRIPTEDPROJ_ADD,
    PKT_NAME_MAP_ANIM_SPECIFIC,
    PKT_NAME_OBJ_REVEAL,       PKT_NAME_MESSAGE_GAME,    PKT_NAME_IF_SETTEXT,
    PKT_NAME_IF_SETNPCHEAD,    PKT_NAME_IF_SETANIM,      PKT_NAME_IF_SETPLAYERHEAD,
    PKT_NAME_UNSET_MAP_FLAG,   PKT_NAME_CHAT_FILTER_SETTINGS,
    PKT_NAME_MINIMAP_TOGGLE,
    PKT_NAME_CAM_UNLOCK,
    PKT_NAME_HIDENPCOPS,       PKT_NAME_HIDELOCOPS,      PKT_NAME_HIDEOBJOPS,
    PKT_NAME_HINT_ARROW,
    PKT_NAME_SYNTH_SOUND,      PKT_NAME_MIDI_SONG,          PKT_NAME_MIDI_SONG_STOP,
    PKT_NAME_MIDI_SONG_WITHSECONDARY,
    PKT_NAME_MIDI_JINGLE,
    PKT_NAME_UPDATE_STOCKMARKET_SLOT,
    PKT_NAME_VARP_LONG,
    PKT_NAME_FRIENDLIST_LOADED,
    PKT_NAME_AMBIENTSOUND_START, PKT_NAME_AMBIENTSOUND_STOP,
    PKT_NAME_UPDATE_INV_FULL,  PKT_NAME_UPDATE_INV_PARTIAL,
    PKT_NAME_UPDATE_INV_STOP_TRANSMIT,
    PKT_NAME_RUNCLIENTSCRIPT,  PKT_NAME_UPDATE_FRIENDLIST,
    PKT_NAME_UPDATE_IGNORELIST,
    PKT_NAME_PLAYER_INFO,
    PKT_NAME_NPC_INFO,
    PKT_NAME_SET_NPC_UPDATE_ORIGIN,
    PKT_NAME_SET_ACTIVE_WORLD,
    PKT_NAME_PACKET_GROUP_START,
    PKT_NAME_REBUILD_WORLDENTITY,
    PKT_NAME_WORLDENTITY_INFO,
    PKT_NAME_SERVER_TICK_END, PKT_NAME_VARP_RESET, PKT_NAME_VARP_SYNC,
    PKT_NAME_CAM_RESET,       PKT_NAME_RESET_ANIMS,
    /* No body (size 0 in every spec): the server ending a session, which the
     * client answers by closing and returning to the title, never reconnecting
     * (torirs_server_control.c CTL_LOGOUT). */
    PKT_NAME_LOGOUT,
    /* One byte, the reason (0 requested, 1 kicked, 2 updating): the answer to
     * the Logout button (ToriRSServer_SendLogout). */
    PKT_NAME_LOGOUT_WITHREASON,
    PKT_NAME_TRIGGER_ONDIALOGABORT,
    /* SET_PLAYER_OP, IF_CLEARINV and MAP_ANIM_SPECIFIC: the hooks above. */
    PKT_NAME_SET_PLAYER_OP,
};

/* The list above, and LOC_MERGE where the revision carries it. */
static int k_wosrs_transcribed_all[sizeof(k_wosrs_transcribed) / sizeof(k_wosrs_transcribed[0]) + 1];

static struct ToriRSServerWire k_wosrs_wire = {
    .name = WIRE_NAME,
    .revision = WIRE_REV,
    .rsprot_rev = WIRE_RSPROT_REV,
    .appearance = WIRE_APPEARANCE,
    .wide_ids = WIRE_WIDE_IDS,
    .npc_type_max = WIRE_NPC_TYPE_MAX,
    .local_pid = WIRE_PID_LOGIN_REPLY,
    .opcode = wosrs_opcode,
    .payload_size = wosrs_size,
    .prot_name = wosrs_prot_name,
    .zone_sub_code = wosrs_zone_sub,
    .packetout_size = wosrs_out_size,
    .packetout_name = wosrs_out_name,
    .packetout_prot_name = wosrs_out_prot_name,
    .translate_in = wosrs_inbound_translate,
    .opcode_smart2 = 1, /* server opcodes reach 150 */
    .payload = &k_wosrs_payload,
};

const struct ToriRSServerWire*
WIRE_ENTRY(void)
{
    if( !k_wosrs_wire.transcribed )
    {
        int n = (int)(sizeof(k_wosrs_transcribed) / sizeof(k_wosrs_transcribed[0]));

        memcpy(k_wosrs_transcribed_all, k_wosrs_transcribed, sizeof(k_wosrs_transcribed));
        if( wosrs_has_codec(rsprot_loc_merge_out, rsprot_loc_merge_out_count) )
            k_wosrs_transcribed_all[n++] = PKT_NAME_LOC_MERGE;
        k_wosrs_wire.transcribed_count = n;
        k_wosrs_wire.transcribed = k_wosrs_transcribed_all;
    }
    return &k_wosrs_wire;
}
