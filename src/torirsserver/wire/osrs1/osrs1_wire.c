/*
 * The osrs1 wire: Old School RuneScape's launch client (16 Feb 2013).
 *
 * Not an instance of wire/osrs/osrs_wire.u.h. That template names the modern
 * codec tables (the _V2 / _V3 prots, IF_BUTTONX, the GPI) and every one of
 * them is either absent here or a different packet: this is a 2007-era engine
 * with one ISAAC-keyed opcode byte, IF1 inventories, OPHELDn / INV_BUTTONn /
 * IF_BUTTONn, scene-local zone headers, a REBUILD_NORMAL that places the
 * player, and the 2007-style PLAYER_INFO / NPC_INFO streams (those two are
 * written by torirs_server_encode.c, which forks on the revision).
 *
 * Every byte below is RSProt's osrs1 codec (3rd/rsprot/packets/<prot>.h,
 * `packet_<prot>_osrs1_out` / `_in`), whose layouts were read off the client
 * (/home/user/Deob/src_osrs1_lostcity, jagex3/client/Client.java). The one
 * exception is SOUND_AREA, which RSProt has no osrs1 row for and which is
 * five fixed bytes read straight off Client.java's `ptype == 205` arm.
 *
 * What the engine emits and this revision cannot carry has no opcode below
 * (osrs1_prots.h) or no writer here: ToriRSServer_Send refuses it, reports
 * the name once and counts it into the session's drop table
 * (ToriRSServer_WireCountDrop). Nothing is written in another revision's
 * layout.
 */
#include "net/rev/packets/pkt_player_appearance.h"
#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_wire.h"
#include "torirsserver/torirs_server_zone.h"
#include "torirsserver/wire/core/wire_if_inbound.h"
#include "torirsserver/wire/core/wire_in.h"
#include "torirsserver/wire/osrs1/osrs1_prots.h"

#include "net/jbase37.h"
#include "rsprot_buf.h"
#include "rsprot_exec.h"

#include "packets/cam_shake.h"
#include "packets/chat_filter_settings.h"
#include "packets/client_cheat.h"
#include "packets/friendlist_add.h"
#include "packets/idk_savedesign.h"
#include "packets/friendlist_del.h"
#include "packets/if3_button.h"
#include "packets/if_button.h"
#include "packets/if_buttond_rs.h"
#include "packets/if_buttont.h"
#include "packets/if_clearinv.h"
#include "packets/if_closesub.h"
#include "packets/if_opensub.h"
#include "packets/if_opentop.h"
#include "packets/if_setangle.h"
#include "packets/if_setanim.h"
#include "packets/if_setcolour.h"
#include "packets/if_setevents.h"
#include "packets/if_sethide.h"
#include "packets/if_setmodel.h"
#include "packets/if_setnpchead.h"
#include "packets/if_setobject.h"
#include "packets/if_setplayerhead.h"
#include "packets/if_setposition.h"
#include "packets/if_setrotatespeed.h"
#include "packets/if_setscrollpos.h"
#include "packets/if_settext.h"
#include "packets/ignorelist_add.h"
#include "packets/ignorelist_del.h"
#include "packets/inv_button1_os1.h"
#include "packets/inv_button2_os1.h"
#include "packets/inv_button3_os1.h"
#include "packets/inv_button4_os1.h"
#include "packets/inv_button5_os1.h"
#include "packets/loc_add_change_rs.h"
#include "packets/loc_anim.h"
#include "packets/loc_del.h"
#include "packets/map_anim.h"
#include "packets/map_projanim_rs.h"
#include "packets/message_game.h"
#include "packets/message_private.h"
#include "packets/message_public.h"
#include "packets/midi_jingle.h"
#include "packets/midi_song_old.h"
#include "packets/move_click_rs.h"
#include "packets/move_minimapclick_rs.h"
#include "packets/obj_add.h"
#include "packets/obj_count.h"
#include "packets/obj_del.h"
#include "packets/opheld1_os1.h"
#include "packets/opheld2_os1.h"
#include "packets/opheld3_os1.h"
#include "packets/opheld4_os1.h"
#include "packets/opheld5_os1.h"
#include "packets/opheldu.h"
#include "packets/oploc1.h"
#include "packets/oploc2.h"
#include "packets/oploc3.h"
#include "packets/oploc4.h"
#include "packets/oploc5.h"
#include "packets/oploc6.h"
#include "packets/oploct.h"
#include "packets/oplocu.h"
#include "packets/opnpc1.h"
#include "packets/opnpc2.h"
#include "packets/opnpc3.h"
#include "packets/opnpc4.h"
#include "packets/opnpc5.h"
#include "packets/opnpc6.h"
#include "packets/opnpct.h"
#include "packets/opnpcu.h"
#include "packets/opobj1.h"
#include "packets/opobj2.h"
#include "packets/opobj3.h"
#include "packets/opobj4.h"
#include "packets/opobj5.h"
#include "packets/opobjt.h"
#include "packets/opobju.h"
#include "packets/opplayer1.h"
#include "packets/opplayer2.h"
#include "packets/opplayer3.h"
#include "packets/opplayer4.h"
#include "packets/opplayer5.h"
#include "packets/opplayer6.h"
#include "packets/opplayer7.h"
#include "packets/opplayer8.h"
#include "packets/opplayert.h"
#include "packets/opplayeru.h"
#include "packets/rebuild_normal_os1.h"
#include "packets/resume_p_countdialog.h"
#include "packets/resume_p_namedialog.h"
#include "packets/resume_p_stringdialog.h"
#include "packets/resume_pausebutton.h"
#include "packets/runclientscript.h"
#include "packets/send_snapshot.h"
#include "packets/set_player_op.h"
#include "packets/synth_sound.h"
#include "packets/update_inv_full.h"
#include "packets/update_inv_partial.h"
#include "packets/update_inv_stoptransmit.h"
#include "packets/update_runenergy_rs.h"
#include "packets/update_runweight.h"
#include "packets/update_stat_rs.h"
#include "packets/update_zone_full_follows_rs.h"
#include "packets/update_zone_partial_enclosed_rs.h"
#include "packets/update_zone_partial_follows_rs.h"
#include "packets/varp_large.h"
#include "packets/varp_small.h"

#include "torirsserver/torirs_server_mapkeys.h"

#include "dat2disk.h"
#include "reference_table.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Running a codec                                                     */
/* ------------------------------------------------------------------ */

/* NPC_INFO and the backpack are the large ones; 5000 is the client's own
 * Packet buffer (Client.java `in = new Packet(5000)`). */
#define W1_PACKET_MAX 5000

static void
w1_run(struct RsprotBuf* buf, RsprotCodecFn fn, void* msg)
{
    uint8_t tmp[W1_PACKET_MAX];
    RsprotBuf b;
    RsprotExec x;

    assert(fn);
    rsprot_buf_wrap(&b, tmp, (int32_t)sizeof(tmp));
    rsprot_exec_encode(&x, &b);
    fn(&x, msg);
    assert(rsprot_exec_ok(&x));
    if( b.err )
    {
        fprintf(stderr, "torirsserver: an osrs1 packet outgrew %d bytes\n", W1_PACKET_MAX);
        abort();
    }
    rsprot_pdata(buf, tmp, (size_t)b.wpos);
}

#define W1(PROT, MSG) w1_run(buf, (RsprotCodecFn)packet_##PROT##_osrs1_out, &(MSG))

/* ------------------------------------------------------------------ */
/* Opcodes                                                             */
/* ------------------------------------------------------------------ */

static int
w1_opcode(int pkt_name)
{
    return wire_prot_in_code(&g_osrs1_prots, pkt_name);
}

static int
w1_size(int wire_opcode)
{
    return wire_prot_in_size(&g_osrs1_prots, wire_opcode);
}

static char const*
w1_prot_name(int wire_opcode)
{
    return wire_prot_in_protname(&g_osrs1_prots, wire_opcode);
}

static int
w1_out_size(int wire_opcode)
{
    return wire_prot_out_size(&g_osrs1_prots, wire_opcode);
}

static int
w1_out_name(int wire_opcode)
{
    return wire_prot_out_name(&g_osrs1_prots, wire_opcode);
}

static char const*
w1_out_prot_name(int wire_opcode)
{
    return wire_prot_out_protname(&g_osrs1_prots, wire_opcode);
}

/* UPDATE_ZONE_PARTIAL_ENCLOSED tags each sub-packet with its TOP-LEVEL opcode
 * (osrs1.ini `zone_index = opcode`; the client's enclosed loop dispatches the
 * same `ptype` arms as a standalone packet). So the sub-code is the opcode,
 * and a sub-packet the revision has no opcode for has no sub-code either. */
static int
w1_zone_sub(int pkt_name)
{
    switch( pkt_name )
    {
    case PKT_NAME_LOC_ADD_CHANGE:
    case PKT_NAME_LOC_DEL:
    case PKT_NAME_LOC_ANIM:
    case PKT_NAME_MAP_ANIM:
    case PKT_NAME_MAP_PROJANIM:
    case PKT_NAME_OBJ_ADD:
    case PKT_NAME_OBJ_DEL:
    case PKT_NAME_OBJ_COUNT:
    case PKT_NAME_SOUND_AREA:
        return w1_opcode(pkt_name);
    default:
        return -1;
    }
}

/* ------------------------------------------------------------------ */
/* What the served cache holds                                         */
/* ------------------------------------------------------------------ */

/*
 * The revision-1 client turns ANY exception while it reads a packet into a
 * logout (Client.readPacket: `catch (Exception) { ...; logout(); }`). A
 * component the cache does not have is a null Component, and a varp past
 * VarCache's 2000-slot array is an index error, so a single IF_SETTEXT on a
 * revision-243 component id ends the session. The content this server runs
 * was written against a later cache, and sends exactly those.
 *
 * So the writers ask the served cache first: interfaces and their component
 * counts (archive 3), clientscripts (archive 12) and the varp count (configs
 * group 16). A target it does not have is named once and the packet is
 * refused through `take_veto` -- counted in the drop table like a packet the
 * revision lacks, never sent with the id moved somewhere else.
 */
static pthread_once_t g_w1_index_once = PTHREAD_ONCE_INIT;
static struct RSCache_Dat2Disk* g_w1_disk;
static struct RSCache_ReferenceTable* g_w1_interfaces;
static struct RSCache_ReferenceTable* g_w1_scripts;
static int g_w1_varp_count;

static _Thread_local int g_w1_veto;

static void
w1_index_open(void)
{
    char resolved[1024];
    struct RSCache_ReferenceTable* configs;
    const char* dir = ToriRSServer_MapKeysServedCacheDir();

    g_w1_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    if( !g_w1_disk )
    {
        snprintf(resolved, sizeof(resolved), "../%s", dir);
        g_w1_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
    }
    if( !g_w1_disk )
    {
        fprintf(stderr, "torirsserver: osrs1 cannot open the served cache at %s\n", dir);
        abort();
    }
    g_w1_interfaces = RSCache_Dat2DiskReferenceTable(g_w1_disk, 3);
    g_w1_scripts = RSCache_Dat2DiskReferenceTable(g_w1_disk, 12);
    configs = RSCache_Dat2DiskReferenceTable(g_w1_disk, 2);
    if( !g_w1_interfaces || !g_w1_scripts || !configs )
    {
        fprintf(stderr, "torirsserver: osrs1: the served cache at %s has no interface, "
                        "clientscript or config table\n", dir);
        abort();
    }
    /* One past the highest varp id (the client's VarpType.list answers any id
     * below its 2000-slot array; above the cache's last one it is nobody's). */
    g_w1_varp_count = 0;
    if( RSCache_ReferenceTableHasArchive(configs, 16) )
    {
        int const n = RSCache_ReferenceTableChildCount(configs, 16);

        if( n > 0 )
            g_w1_varp_count = RSCache_ReferenceTableChildId(configs, 16, n - 1) + 1;
    }
    fprintf(stderr,
            "torirsserver: osrs1 targets checked against %s: %d interfaces, %d clientscripts, "
            "%d varps\n",
            dir, g_w1_interfaces->id_count, g_w1_scripts->id_count, g_w1_varp_count);
}

static void
w1_index(void)
{
    pthread_once(&g_w1_index_once, w1_index_open);
}

static int
w1_interface_has(int interface_id)
{
    w1_index();
    return RSCache_ReferenceTableHasArchive(g_w1_interfaces, interface_id);
}

/* Components are numbered from 0 with no gaps; the last child's id + 1 is the
 * count. */
static int
w1_component_has(int uid)
{
    int const iface = (int)((uint32_t)uid >> 16);
    int const com = uid & 0xffff;
    int count;

    if( !w1_interface_has(iface) )
        return 0;
    count = RSCache_ReferenceTableChildCount(g_w1_interfaces, iface);
    return count > 0 && com <= RSCache_ReferenceTableChildId(g_w1_interfaces, iface, count - 1);
}

/* Refuse the packet being written: named once per (kind, target), then
 * ToriRSServer_Send drops and counts it. */
static void
w1_veto(const char* kind, int target, int is_uid)
{
    /* Which (kind, interface or id) pairs have been named: the first of each
     * is printed, the rest only counted. Past the table's size nothing new is
     * printed -- the drop table still counts every one. */
    static struct
    {
        const char* kind;
        int key;
    } told[1024];
    static int told_count;
    /* Per kind, after this many names the rest are counted, not named: the
     * later content sets a few hundred varps the launch cache never had. */
    enum { W1_NAMED_PER_KIND = 8 };
    int named_of_kind = 0;
    static pthread_mutex_t told_lock = PTHREAD_MUTEX_INITIALIZER;
    int const key = is_uid ? (int)((uint32_t)target >> 16) : target;
    int first = 1;

    g_w1_veto = 1;
    pthread_mutex_lock(&told_lock);
    for( int i = 0; i < told_count && first; i++ )
    {
        if( told[i].kind == kind && told[i].key == key )
            first = 0;
        if( told[i].kind == kind )
            named_of_kind++;
    }
    if( first && named_of_kind == W1_NAMED_PER_KIND &&
        told_count < (int)(sizeof(told) / sizeof(told[0])) )
    {
        /* Said once: the marker entry makes the kind's count pass the limit. */
        told[told_count].kind = kind;
        told[told_count].key = -1;
        told_count++;
        fprintf(stderr, "torirsserver: osrs1 further %s targets not in this cache are counted "
                        "in the drop table, not named\n",
                kind);
    }
    if( first && named_of_kind < W1_NAMED_PER_KIND &&
        told_count < (int)(sizeof(told) / sizeof(told[0])) )
    {
        told[told_count].kind = kind;
        told[told_count].key = key;
        told_count++;
    }
    else
        first = 0;
    pthread_mutex_unlock(&told_lock);
    if( !first )
        return;
    if( is_uid )
        fprintf(stderr, "torirsserver: osrs1 %s %d:%d -- not in this cache; dropped (said once "
                        "per interface)\n",
                kind, key, target & 0xffff);
    else
        fprintf(stderr, "torirsserver: osrs1 %s %d -- not in this cache; dropped (said once)\n",
                kind, target);
}

static int
w1_take_veto(void)
{
    int const v = g_w1_veto;

    g_w1_veto = 0;
    return v;
}

/* ------------------------------------------------------------------ */
/* Interfaces                                                          */
/* ------------------------------------------------------------------ */

/*
 * The gameframe, by role.
 *
 * The content opens the later client's stretched toplevel (161) and mounts
 * each side tab into one of its slots (side0..side13 = 161:76..89, the
 * chatbox at 161:96). The launch build has one toplevel, the fixed 548, with
 * the same fourteen tabs at 548:99..112 and the chat at 548:90 (Lost City's
 * Engine2007 World.ts login, the order manifest_osrs1_offline.ini gives).
 * A tab is the same tab in both, so the mount is translated by its slot, and
 * the interface mounted there is the launch build's own for that tab.
 *
 * What does not translate is dropped, as everything else is: the account tab
 * (side8) has no launch-era tab, and the HUD layers (orbs, buff bar, xp
 * drops, ...) mount into 161 slots the fixed frame does not have.
 */
#define W1_TOPLEVEL_STRETCH 161
#define W1_TOPLEVEL_FIXED 548

struct W1Tab
{
    int slot;      /* the component of 161 the content mounts into */
    int component; /* that tab's component of 548 */
    int interface; /* the launch build's interface for it */
};

static const struct W1Tab k_w1_tabs[] = {
    { 76, 99, 92 },   /* combat options (unarmed) */
    { 77, 100, 320 }, /* stats */
    { 78, 101, 274 }, /* quest journal */
    { 79, 102, 149 }, /* inventory */
    { 80, 103, 387 }, /* worn equipment */
    { 81, 104, 271 }, /* prayer */
    { 82, 105, 192 }, /* magic */
    { 83, 106, 589 }, /* chat channel -> clan chat */
    { 85, 107, 550 }, /* friends */
    { 86, 109, 182 }, /* logout */
    { 87, 110, 261 }, /* settings -> options */
    { 88, 111, 464 }, /* emotes */
    { 89, 112, 239 }, /* music */
    { 96, 90, 137 },  /* chatbox -> chat */
};

static const struct W1Tab*
w1_tab_for(int dest_uid)
{
    if( (int)((uint32_t)dest_uid >> 16) != W1_TOPLEVEL_STRETCH )
        return NULL;
    for( size_t i = 0; i < sizeof(k_w1_tabs) / sizeof(k_w1_tabs[0]); i++ )
        if( k_w1_tabs[i].slot == (dest_uid & 0xffff) )
            return &k_w1_tabs[i];
    return NULL;
}

static void
w1_if_opentop(struct RsprotBuf* buf, int interface_id)
{
    MsgIfOpenTop m = { 0 };

    if( interface_id == W1_TOPLEVEL_STRETCH )
    {
        static int told;

        if( !told )
            fprintf(stderr, "torirsserver: osrs1 toplevel %d -> %d, side tabs by role "
                            "(the launch build's one frame)\n",
                    W1_TOPLEVEL_STRETCH, W1_TOPLEVEL_FIXED);
        told = 1;
        interface_id = W1_TOPLEVEL_FIXED;
    }
    if( !w1_interface_has(interface_id) )
    {
        w1_veto("IF_OPENTOP", interface_id, 0);
        return;
    }
    m.interface_id = interface_id;
    W1(if_opentop, m);
}

static void
w1_if_opensub(struct RsprotBuf* buf, int interface_id, int dest_uid, int type)
{
    MsgIfOpenSub m = { 0 };
    const struct W1Tab* tab = w1_tab_for(dest_uid);

    if( tab )
    {
        dest_uid = (W1_TOPLEVEL_FIXED << 16) | tab->component;
        interface_id = tab->interface;
    }
    if( !w1_interface_has(interface_id) )
    {
        w1_veto("IF_OPENSUB of interface", interface_id, 0);
        return;
    }
    if( !w1_component_has(dest_uid) )
    {
        w1_veto("IF_OPENSUB into", dest_uid, 1);
        return;
    }
    m.interface_id = interface_id;
    m.destination_combined_id = dest_uid;
    m.type = type;
    W1(if_opensub, m);
}

static void
w1_if_closesub(struct RsprotBuf* buf, int dest_uid)
{
    MsgIfCloseSub m = { 0 };
    const struct W1Tab* tab = w1_tab_for(dest_uid);

    if( tab )
        dest_uid = (W1_TOPLEVEL_FIXED << 16) | tab->component;
    if( !w1_component_has(dest_uid) )
    {
        w1_veto("IF_CLOSESUB", dest_uid, 1);
        return;
    }
    m.combined_id = dest_uid;
    W1(if_closesub, m);
}

/* Every other component-addressed writer: refuse a target the cache lacks. */
#define W1_COMPONENT(KIND, UID)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !w1_component_has(UID) )                                                               \
        {                                                                                          \
            w1_veto(KIND, (UID), 1);                                                               \
            return;                                                                                \
        }                                                                                          \
    } while( 0 )

/* One mask at this revision: the classic word the two modern masks were
 * split from (ToriRSServer_IfStateSplitClassicEvents), put back together. */
static void
w1_if_setevents(struct RsprotBuf* buf, int component_uid, int start, int end, uint32_t events1,
                uint32_t events2)
{
    MsgIfSetEvents m = { 0 };
    W1_COMPONENT("IF_SETEVENTS", component_uid);
    m.combined_id = component_uid;
    m.start = start;
    m.end = end;
    m.events = (int32_t)(events1 | ((events2 & UINT32_C(0x3ff)) << 1));
    W1(if_setevents, m);
}

static void
w1_if_setcolour(struct RsprotBuf* buf, int component_uid, int colour)
{
    MsgIfSetColour m = { 0 };
    W1_COMPONENT("IF_SETCOLOUR", component_uid);
    m.combined_id = component_uid;
    m.colour15_bit_packed = colour;
    W1(if_setcolour, m);
}

static void
w1_if_sethide(struct RsprotBuf* buf, int component_uid, int hide)
{
    MsgIfSetHide m = { 0 };
    W1_COMPONENT("IF_SETHIDE", component_uid);
    m.combined_id = component_uid;
    m.hidden = hide ? 1 : 0;
    W1(if_sethide, m);
}

static void
w1_if_setmodel(struct RsprotBuf* buf, int component_uid, int model_id)
{
    MsgIfSetModel m = { 0 };
    W1_COMPONENT("IF_SETMODEL", component_uid);
    m.combined_id = component_uid;
    m.model = model_id;
    W1(if_setmodel, m);
}

static void
w1_if_setobject(struct RsprotBuf* buf, int component_uid, int obj_id, int value)
{
    MsgIfSetObject m = { 0 };
    W1_COMPONENT("IF_SETOBJECT", component_uid);
    m.combined_id = component_uid;
    m.obj = obj_id;
    m.count = value;
    W1(if_setobject, m);
}

static void
w1_if_setposition(struct RsprotBuf* buf, int component_uid, int x, int y)
{
    MsgIfSetPosition m = { 0 };
    W1_COMPONENT("IF_SETPOSITION", component_uid);
    m.combined_id = component_uid;
    m.x = x;
    m.y = y;
    W1(if_setposition, m);
}

static void
w1_if_setscroll(struct RsprotBuf* buf, int component_uid, int position)
{
    MsgIfSetScrollPos m = { 0 };
    W1_COMPONENT("IF_SETSCROLLPOS", component_uid);
    m.combined_id = component_uid;
    m.scroll_pos = position;
    W1(if_setscrollpos, m);
}

static void
w1_if_setrotatespeed(struct RsprotBuf* buf, int component_uid, int x_speed, int y_speed)
{
    MsgIfSetRotateSpeed m = { 0 };
    W1_COMPONENT("IF_SETROTATESPEED", component_uid);
    m.combined_id = component_uid;
    m.x_speed = x_speed;
    m.y_speed = y_speed;
    W1(if_setrotatespeed, m);
}

static void
w1_if_setangle(struct RsprotBuf* buf, int component_uid, int zoom, int angle_x, int angle_y)
{
    MsgIfSetAngle m = { 0 };
    W1_COMPONENT("IF_SETANGLE", component_uid);
    m.combined_id = component_uid;
    m.zoom = zoom;
    m.angle_x = angle_x;
    m.angle_y = angle_y;
    W1(if_setangle, m);
}

static void
w1_if_settext(struct RsprotBuf* buf, int uid, const char* text)
{
    MsgIfSetText m = { 0 };
    assert(text);
    W1_COMPONENT("IF_SETTEXT", uid);
    m.combined_id = uid;
    m.text = text;
    W1(if_settext, m);
}

static void
w1_if_setnpchead(struct RsprotBuf* buf, int uid, int npc_id)
{
    MsgIfSetNpcHead m = { 0 };
    W1_COMPONENT("IF_SETNPCHEAD", uid);
    m.combined_id = uid;
    m.npc = npc_id;
    W1(if_setnpchead, m);
}

static void
w1_if_setanim(struct RsprotBuf* buf, int uid, int anim_id)
{
    MsgIfSetAnim m = { 0 };
    W1_COMPONENT("IF_SETANIM", uid);
    m.combined_id = uid;
    m.anim = anim_id;
    W1(if_setanim, m);
}

static void
w1_if_setplayerhead(struct RsprotBuf* buf, int uid)
{
    MsgIfSetPlayerHead m = { 0 };
    W1_COMPONENT("IF_SETPLAYERHEAD", uid);
    m.combined_id = uid;
    W1(if_setplayerhead, m);
}

static void
w1_if_clearinv(struct RsprotBuf* buf, int component_uid)
{
    MsgIfClearInv m = { 0 };
    W1_COMPONENT("IF_CLEARINV", component_uid);
    m.combined_id = component_uid;
    W1(if_clearinv, m);
}

/* ------------------------------------------------------------------ */
/* Player state                                                        */
/* ------------------------------------------------------------------ */

/* Neither the type nor the sender is on the wire at this revision: the client files
 * every MESSAGE_GAME as a game message, with the `~`-style prefixes of the day. */
static void
w1_message_game(struct RsprotBuf* buf, int type, const char* name, const char* text)
{
    MsgMessageGame m = { 0 };
    (void)type;
    (void)name;
    assert(text);
    m.message = text;
    W1(message_game, m);
}

static void
w1_varp_small(struct RsprotBuf* buf, int varp, int value)
{
    MsgVarpSmall m = { 0 };
    w1_index();
    if( varp < 0 || varp >= g_w1_varp_count )
    {
        w1_veto("VARP", varp, 0);
        return;
    }
    m.id = varp;
    m.value = value;
    W1(varp_small, m);
}

static void
w1_varp_large(struct RsprotBuf* buf, int varp, int value)
{
    MsgVarpLarge m = { 0 };
    w1_index();
    if( varp < 0 || varp >= g_w1_varp_count )
    {
        w1_veto("VARP", varp, 0);
        return;
    }
    m.id = varp;
    m.value = value;
    W1(varp_large, m);
}

/* A whole percent: the 2013 orb has no hundredths. */
static void
w1_update_runenergy(struct RsprotBuf* buf, int hundredths)
{
    MsgUpdateRunenergyRs m = { 0 };
    m.percent = hundredths / 100;
    W1(update_runenergy_rs, m);
}

static void
w1_update_runweight(struct RsprotBuf* buf, int kilograms)
{
    MsgUpdateRunWeight m = { 0 };
    m.runweight = kilograms;
    W1(update_runweight, m);
}

/* One level field, the current (boosted) one; the client derives the base
 * level from the experience, as every later client does. */
static void
w1_update_stat(struct RsprotBuf* buf, int stat, int level, int xp, int boosted)
{
    MsgUpdateStatRs m = { 0 };
    (void)level;
    m.stat = stat;
    m.experience = xp;
    m.level = boosted;
    W1(update_stat_rs, m);
}

static void
w1_chat_filter(struct RsprotBuf* buf, int public_, int private_, int trade)
{
    MsgChatFilterSettings m = { 0 };
    (void)private_;
    m.public_chat_filter = public_;
    m.trade_chat_filter = trade;
    W1(chat_filter_settings, m);
}

static void
w1_set_player_op(struct RsprotBuf* buf, int slot, int primary, const char* text)
{
    MsgSetPlayerOp m = { 0 };
    assert(text);
    m.id = slot;
    m.priority = primary ? 1 : 0;
    m.op = text;
    W1(set_player_op, m);
}

/* No status byte: FRIENDLIST_LOADED is an empty packet at osrs1 (size 0). */
static void
w1_friendlist_loaded(struct RsprotBuf* buf, int status)
{
    (void)buf;
    (void)status;
}

static void
w1_message_private(struct RsprotBuf* buf, const char* from, int world, int counter, int crown,
                   uint8_t const* text, int text_len)
{
    MsgMessagePrivate m = { 0 };
    assert(from);
    assert(text_len >= 0);
    m.sender = from;
    m.world_id = world;
    m.world_message_counter = counter;
    m.chat_crown_type = crown;
    m.huffman = text;
    m.huffman_length = text_len;
    W1(message_private, m);
}

/* ------------------------------------------------------------------ */
/* Sound and camera                                                    */
/* ------------------------------------------------------------------ */

static void
w1_synth_sound(struct RsprotBuf* buf, int id, int loops, int delay)
{
    MsgSynthSound m = { 0 };
    m.id = id;
    m.loops = loops;
    m.delay = delay;
    W1(synth_sound, m);
}

/* MIDI_SONG has no fades at this revision: the id alone. */
static void
w1_midi_song(struct RsprotBuf* buf, int id, int fade_out_delay, int fade_out_speed,
             int fade_in_delay, int fade_in_speed)
{
    MsgMidiSongOld m = { 0 };
    (void)fade_out_delay;
    (void)fade_out_speed;
    (void)fade_in_delay;
    (void)fade_in_speed;
    m.id = id;
    W1(midi_song_old, m);
}

/* MIDI_SONG_STOP's exact equivalent: MIDI_SONG 65535, which the 2013 client
 * reads as "no track" (Client.java ptype 211: `if (id == 65535) id = -1`). */
static void
w1_midi_song_stop(struct RsprotBuf* buf, int fade_out_delay, int fade_out_speed)
{
    MsgMidiSongOld m = { 0 };
    (void)fade_out_delay;
    (void)fade_out_speed;
    m.id = 65535;
    W1(midi_song_old, m);
}

static void
w1_midi_jingle(struct RsprotBuf* buf, int id, int length_ms)
{
    MsgMidiJingle m = { 0 };
    m.id = id;
    m.length_in_millis = length_ms;
    W1(midi_jingle, m);
}

static void
w1_cam_shake(struct RsprotBuf* buf, int axis, int random, int amplitude, int rate)
{
    MsgCamShake m = { 0 };
    m.axis = axis;
    m.random = random;
    m.amplitude = amplitude;
    m.rate = rate;
    W1(cam_shake, m);
}

/* ------------------------------------------------------------------ */
/* Inventories and clientscripts                                       */
/* ------------------------------------------------------------------ */

/* The component rides along at this revision: an IF1 inventory is drawn by
 * the component the packet names (Client.java ptype 29 / 222), so the uid the
 * encoder was given goes on the wire, not the modern -1. */
static void
w1_inv_full(struct RsprotBuf* buf, int uid, int container, int const* obj_ids, int const* counts,
            int slot_count)
{
    static _Thread_local MsgUpdateInvFullSlot slots[MSG_UPDATE_INV_FULL_MAX_SLOTS];
    MsgUpdateInvFull m = { 0 };

    /* -1: no component (an inventory a later revision draws by id alone),
     * which the launch client reads as "nothing to draw" -- not a target. */
    if( uid != -1 )
        W1_COMPONENT("UPDATE_INV_FULL", uid);

    assert(slot_count >= 0);
    assert(slot_count <= MSG_UPDATE_INV_FULL_MAX_SLOTS);
    for( int i = 0; i < slot_count; i++ )
    {
        int const occupied = obj_ids[i] >= 0;

        memset(&slots[i], 0, sizeof(slots[i]));
        slots[i].id = occupied ? obj_ids[i] : -1;
        slots[i].count = occupied ? counts[i] : 0;
    }
    m.combined_id = uid;
    m.inventory_id = container;
    m.capacity = slot_count;
    m.slots = slots;
    W1(update_inv_full, m);
}

static void
w1_inv_partial(struct RsprotBuf* buf, int uid, int container, int const* slot_ids,
               int const* obj_ids, int const* counts, int changed)
{
    static _Thread_local MsgUpdateInvPartialSlot slots[MSG_UPDATE_INV_PARTIAL_MAX_SLOTS];
    MsgUpdateInvPartial m = { 0 };

    if( uid != -1 )
        W1_COMPONENT("UPDATE_INV_PARTIAL", uid);

    assert(changed >= 0);
    assert(changed <= MSG_UPDATE_INV_PARTIAL_MAX_SLOTS);
    for( int i = 0; i < changed; i++ )
    {
        memset(&slots[i], 0, sizeof(slots[i]));
        slots[i].slot = slot_ids[i];
        slots[i].id = obj_ids[i] >= 0 ? obj_ids[i] : -1;
        slots[i].count = counts[i];
    }
    m.combined_id = uid;
    m.inventory_id = container;
    m.count = changed;
    m.slots = slots;
    W1(update_inv_partial, m);
}

static void
w1_inv_stop_transmit(struct RsprotBuf* buf, int component_uid, int inv_id)
{
    MsgUpdateInvStopTransmit m = { 0 };
    (void)component_uid;
    m.inventory_id = inv_id;
    W1(update_inv_stoptransmit, m);
}

static void
w1_run_clientscript(struct RsprotBuf* buf, int script_id, const char* types, int const* intv,
                    const char* const* strv, int argc)
{
    static _Thread_local MsgRunClientScriptArg args[MSG_RUNCLIENTSCRIPT_MAX_ARGS];
    char type_text[MSG_RUNCLIENTSCRIPT_MAX_ARGS + 1];
    MsgRunClientScript m = { 0 };

    assert(argc >= 0);
    assert(argc <= MSG_RUNCLIENTSCRIPT_MAX_ARGS);
    w1_index();
    if( !RSCache_ReferenceTableHasArchive(g_w1_scripts, script_id) )
    {
        w1_veto("RUNCLIENTSCRIPT", script_id, 0);
        return;
    }
    for( int i = 0; i < argc; i++ )
    {
        int const is_string = types && types[i] == 's';

        memset(&args[i], 0, sizeof(args[i]));
        type_text[i] = is_string ? 's' : 'i';
        if( is_string )
            args[i].sval = (strv && strv[i]) ? strv[i] : "";
        else
            args[i].ival = intv ? intv[i] : 0;
    }
    type_text[argc] = '\0';
    m.types = type_text;
    m.id = script_id;
    m.args = args;
    W1(runclientscript, m);
}

/* ------------------------------------------------------------------ */
/* Map and zones                                                       */
/* ------------------------------------------------------------------ */

/* The local player's tile and level ride in the rebuild at this revision
 * (Client.java rebuildPacket -> startRebuild): there is no GPI init block. */
static void
w1_rebuild_normal_placed(struct RsprotBuf* buf, int local_x, int local_z, int level, int zone_x,
                         int zone_z, const int32_t* keys, int key_squares)
{
    static _Thread_local MsgRebuildNormalOs1 m;

    assert(key_squares >= 0);
    assert(key_squares <= RSPROT_REBUILD_NORMAL_OS1_KEYS_MAX);
    memset(&m, 0, sizeof(m));
    m.local_x = local_x;
    m.local_z = local_z;
    m.level = level;
    m.zone_x = zone_x;
    m.zone_z = zone_z;
    m.xtea_count = key_squares;
    if( key_squares > 0 )
    {
        assert(keys);
        memcpy(m.keys, keys, (size_t)key_squares * 4 * sizeof(int32_t));
    }
    W1(rebuild_normal_os1, m);
}

/* Scene-local tiles, no level: the client applies a zone's events on the
 * plane it is standing on (`minusedlevel`). */
static void
w1_zone_header(struct RsprotBuf* buf, int pkt_name, int zone_x, int zone_z, int level)
{
    (void)level;
    if( pkt_name == PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS )
    {
        MsgUpdateZoneFullFollowsRs m = { 0 };
        m.zone_x = zone_x;
        m.zone_z = zone_z;
        W1(update_zone_full_follows_rs, m);
    }
    else if( pkt_name == PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS )
    {
        MsgUpdateZonePartialFollowsRs m = { 0 };
        m.zone_x = zone_x;
        m.zone_z = zone_z;
        W1(update_zone_partial_follows_rs, m);
    }
    else
    {
        /* PARTIAL_ENCLOSED: the head alone; the caller appends the records. */
        MsgUpdateZonePartialEnclosedRs m = { 0 };
        m.zone_x = zone_x;
        m.zone_z = zone_z;
        m.payload = NULL;
        m.payload_length = 0;
        W1(update_zone_partial_enclosed_rs, m);
    }
}

static int
w1_zone_payload(struct RsprotBuf* buf, int pkt_name, const struct ToriRSServerZoneEvent* event,
                int pos, int props)
{
    assert(event);
    switch( pkt_name )
    {
    case PKT_NAME_LOC_ADD_CHANGE:
    {
        /* No op list at this revision: a loc's ops are its type's. */
        MsgLocAddChangeRs m = { 0 };
        m.coord_in_zone_packed = pos;
        m.loc_properties_packed = props;
        m.id = event->id;
        W1(loc_add_change_rs, m);
        return 1;
    }
    case PKT_NAME_LOC_DEL:
    {
        MsgLocDel m = { 0 };
        m.loc_properties_packed = props;
        m.coord_in_zone_packed = pos;
        W1(loc_del, m);
        return 1;
    }
    case PKT_NAME_LOC_ANIM:
    {
        MsgLocAnim m = { 0 };
        m.loc_properties_packed = props;
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        W1(loc_anim, m);
        return 1;
    }
    case PKT_NAME_MAP_ANIM:
    {
        MsgMapAnim m = { 0 };
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        m.height = event->src_height;
        m.delay = event->start_delay;
        W1(map_anim, m);
        return 1;
    }
    case PKT_NAME_MAP_PROJANIM:
    {
        /* The 2007 shape: signed tile deltas to the destination, one target
         * index (npc slot + 1, or -(client player index) - 1 for a player;
         * the event's `-pid - 1` is one below that, as for MAP_PROJANIM_V2),
         * and heights the client multiplies by four. */
        MsgMapProjanimRs m = { 0 };
        m.coord_in_zone_packed = pos;
        m.delta_x = event->dx_offset;
        m.delta_z = event->dz_offset;
        m.target_index = event->target < 0 ? event->target - 1 : event->target;
        m.id = event->id;
        m.start_height = event->heights_raw ? event->src_height / 4 : event->src_height;
        m.end_height = event->heights_raw ? event->dst_height / 4 : event->dst_height;
        m.start_time = event->start_delay;
        m.end_time = event->end_delay;
        m.angle = event->peak;
        m.progress = event->arc;
        W1(map_projanim_rs, m);
        return 1;
    }
    case PKT_NAME_OBJ_ADD:
    {
        MsgObjAdd m = { 0 };
        m.coord_in_zone_packed = pos;
        m.quantity = event->count > 0xffff ? 0xffff : event->count;
        m.id = event->id;
        W1(obj_add, m);
        return 1;
    }
    case PKT_NAME_OBJ_DEL:
    {
        MsgObjDel m = { 0 };
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        m.quantity = event->count;
        W1(obj_del, m);
        return 1;
    }
    case PKT_NAME_OBJ_COUNT:
    {
        MsgObjCount m = { 0 };
        m.coord_in_zone_packed = pos;
        m.id = event->id;
        m.old_quantity = event->old_count > 0xffff ? 0xffff : event->old_count;
        m.new_quantity = event->count > 0xffff ? 0xffff : event->count;
        W1(obj_count, m);
        return 1;
    }
    case PKT_NAME_SOUND_AREA:
        /* Client.java ptype 205: g1 pos, g2 synth id, g1 (range << 4 | loops),
         * g1 delay. RSProt has no osrs1 row; five plain bytes. */
        rsprot_p1(buf, pos);
        rsprot_p2_12(buf, event->id);
        rsprot_p1(buf, ((event->count & 0xf) << 4) | (event->shape & 0x7));
        rsprot_p1(buf, event->start_delay & 0xff);
        return 1;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* Client -> server                                                    */
/* ------------------------------------------------------------------ */

/* Decode the payload with the osrs1 codec for PROT into M; drop the packet
 * unless it read cleanly and exactly. */
#define DECODE1(PROT, M)                                                                         \
    do                                                                                           \
    {                                                                                            \
        packet_##PROT##_osrs1_in(wire_in_reader(&r, in, in_len), &(M));                          \
        if( !wire_in_read_all(&r) )                                                              \
            return PKTOUT_NAME_NONE;                                                             \
    } while( 0 )

/* A body the modern translator already turns into the canonical one, built
 * from an osrs1 string field: `text` and its NUL, then `tail`. */
static int
w1_modern_string_body(int name, const char* text, uint8_t const* tail, int tail_len, uint8_t* out,
                      int out_cap, int* out_len)
{
    uint8_t body[512];
    size_t text_len;

    assert(text);
    assert(tail_len >= 0);
    text_len = strlen(text);
    if( text_len + 1 + (size_t)tail_len > sizeof(body) )
        return PKTOUT_NAME_NONE;
    memcpy(body, text, text_len);
    body[text_len] = '\0';
    if( tail_len > 0 )
    {
        assert(tail);
        memcpy(body + text_len + 1, tail, (size_t)tail_len);
    }
    return wire_in_body(name, body, (int)text_len + 1 + tail_len, out, out_cap, out_len);
}

static int
w1_inbound_translate(int wire_opcode, int name, uint8_t const* in, int in_len, uint8_t* out,
                     int out_cap, int* out_len)
{
    struct WireInReader r;
    struct RsprotBuf w;

    (void)wire_opcode;
    assert(in || in_len == 0);
    assert(out);
    assert(out_len);
    *out_len = 0;
    rsprot_buf_wrap(&w, out, (size_t)out_cap);

    switch( name )
    {
    /* The IF1 inventory family: the obj, its slot, the component. Both land
     * on handle_opheld's canonical `obj, slot, com` (wire_in_held). */
    case PKTOUT_NAME_OPHELD1:
    case PKTOUT_NAME_OPHELD2:
    case PKTOUT_NAME_OPHELD3:
    case PKTOUT_NAME_OPHELD4:
    case PKTOUT_NAME_OPHELD5:
    {
        MsgOpheld m = { 0 };
        if( name == PKTOUT_NAME_OPHELD1 )
            DECODE1(opheld1_os1, m);
        else if( name == PKTOUT_NAME_OPHELD2 )
            DECODE1(opheld2_os1, m);
        else if( name == PKTOUT_NAME_OPHELD3 )
            DECODE1(opheld3_os1, m);
        else if( name == PKTOUT_NAME_OPHELD4 )
            DECODE1(opheld4_os1, m);
        else
            DECODE1(opheld5_os1, m);
        wire_in_held(&w, m.obj, m.sub, m.combined_id);
        break;
    }
    case PKTOUT_NAME_INV_BUTTON1:
    case PKTOUT_NAME_INV_BUTTON2:
    case PKTOUT_NAME_INV_BUTTON3:
    case PKTOUT_NAME_INV_BUTTON4:
    case PKTOUT_NAME_INV_BUTTON5:
    {
        MsgInvButton m = { 0 };
        if( name == PKTOUT_NAME_INV_BUTTON1 )
            DECODE1(inv_button1_os1, m);
        else if( name == PKTOUT_NAME_INV_BUTTON2 )
            DECODE1(inv_button2_os1, m);
        else if( name == PKTOUT_NAME_INV_BUTTON3 )
            DECODE1(inv_button3_os1, m);
        else if( name == PKTOUT_NAME_INV_BUTTON4 )
            DECODE1(inv_button4_os1, m);
        else
            DECODE1(inv_button5_os1, m);
        wire_in_held(&w, m.obj, m.sub, m.combined_id);
        break;
    }
    /* An inventory drag inside one component: slots only, as
     * handle_inv_buttond moves by slot alone (the obj fields are unread). */
    case PKTOUT_NAME_INV_BUTTOND:
    {
        MsgIfButtondRs m = { 0 };
        DECODE1(if_buttond_rs, m);
        wire_in_inv_buttond(&w, m.combined_id, WIRE_IF_OBJ_NONE, m.selected_sub, m.combined_id, WIRE_IF_OBJ_NONE,
                            m.target_sub);
        break;
    }
    case PKTOUT_NAME_OPHELDU:
    {
        MsgOpheldu m = { 0 };
        DECODE1(opheldu, m);
        name = wire_in_if_buttont(&w, m.combined_id, m.obj, m.sub, m.selected_combined_id,
                                  m.selected_obj, m.selected_sub);
        break;
    }
    case PKTOUT_NAME_IF_BUTTONT:
    case PKTOUT_NAME_OPHELDT:
    {
        MsgIfButtonT m = { 0 };
        DECODE1(if_buttont, m);
        name = wire_in_if_buttont(&w, m.target_combined_id, m.target_obj, m.target_sub,
                                  m.selected_combined_id, m.selected_obj, m.selected_sub);
        break;
    }
    /* IF3 component ops: handle_if_button_op's `g4 uid, g2 sub`. */
    case PKTOUT_NAME_IF_BUTTON1:
    case PKTOUT_NAME_IF_BUTTON2:
    case PKTOUT_NAME_IF_BUTTON3:
    case PKTOUT_NAME_IF_BUTTON4:
    case PKTOUT_NAME_IF_BUTTON5:
    case PKTOUT_NAME_IF_BUTTON6:
    case PKTOUT_NAME_IF_BUTTON7:
    case PKTOUT_NAME_IF_BUTTON8:
    case PKTOUT_NAME_IF_BUTTON9:
    case PKTOUT_NAME_IF_BUTTON10:
    {
        MsgIf3Button m = { 0 };
        DECODE1(if3_button, m);
        rsprot_p4_1234(&w, m.combined_id);
        rsprot_p2_12(&w, m.sub);
        break;
    }
    /* The IF1 button click: handle_if_button's `g4 uid`. */
    case PKTOUT_NAME_IF_BUTTON:
    {
        MsgIf1Button m = { 0 };
        DECODE1(if_button, m);
        rsprot_p4_1234(&w, m.combined_id);
        break;
    }

    case PKTOUT_NAME_OPLOC1:
    {
        MsgOpLoc1 m = { 0 };
        DECODE1(oploc1, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC2:
    {
        MsgOpLoc2 m = { 0 };
        DECODE1(oploc2, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC3:
    {
        MsgOpLoc3 m = { 0 };
        DECODE1(oploc3, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC4:
    {
        MsgOpLoc4 m = { 0 };
        DECODE1(oploc4, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC5:
    {
        MsgOpLoc5 m = { 0 };
        DECODE1(oploc5, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC6:
    {
        MsgOpLoc6 m = { 0 };
        DECODE1(oploc6, m);
        rsprot_p4_1234(&w, m.id);
        break;
    }
    /*
     * W1_SPELL_ONLY: revision 1's OPxxxT carries no selected obj and no slot
     * (the use-on is OPxxxU, an opcode of its own), so it is always a cast.
     * The shared wire_in_*_target tells a cast from a use-on by the obj and
     * slot sentinels; with no obj field it read 0, took every cast for a
     * use-on, and the spell's trigger never ran. Write the spell tail.
     */
    case PKTOUT_NAME_OPLOCT:
    {
        MsgOpLocT m = { 0 };
        DECODE1(oploct, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        rsprot_p4_1234(&w, (uint32_t)m.selected_combined_id); /* W1_SPELL_ONLY */
        break;
    }
    case PKTOUT_NAME_OPLOCU:
    {
        MsgOplocu m = { 0 };
        DECODE1(oplocu, m);
        name = wire_in_tile_target(&w, PKTOUT_NAME_OPLOCT, PKTOUT_NAME_OPLOCU, m.x, m.z, m.id,
                                   m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }

    case PKTOUT_NAME_OPNPC1:
    {
        MsgOpNpc1 m = { 0 };
        DECODE1(opnpc1, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC2:
    {
        MsgOpNpc2 m = { 0 };
        DECODE1(opnpc2, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC3:
    {
        MsgOpNpc3 m = { 0 };
        DECODE1(opnpc3, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC4:
    {
        MsgOpNpc4 m = { 0 };
        DECODE1(opnpc4, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC5:
    {
        MsgOpNpc5 m = { 0 };
        DECODE1(opnpc5, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC6:
    {
        MsgOpNpc6 m = { 0 };
        DECODE1(opnpc6, m);
        rsprot_p4_1234(&w, m.id);
        break;
    }
    case PKTOUT_NAME_OPNPCT:
    {
        MsgOpNpcT m = { 0 };
        DECODE1(opnpct, m);
        wire_in_index(&w, m.index);
        rsprot_p4_1234(&w, (uint32_t)m.selected_combined_id); /* W1_SPELL_ONLY */
        break;
    }
    case PKTOUT_NAME_OPNPCU:
    {
        MsgOpnpcu m = { 0 };
        DECODE1(opnpcu, m);
        name = wire_in_index_target(&w, PKTOUT_NAME_OPNPCT, PKTOUT_NAME_OPNPCU, m.index,
                                    m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }

    case PKTOUT_NAME_OPOBJ1:
    {
        MsgOpObj1 m = { 0 };
        DECODE1(opobj1, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ2:
    {
        MsgOpObj2 m = { 0 };
        DECODE1(opobj2, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ3:
    {
        MsgOpObj3 m = { 0 };
        DECODE1(opobj3, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ4:
    {
        MsgOpObj4 m = { 0 };
        DECODE1(opobj4, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ5:
    {
        MsgOpObj5 m = { 0 };
        DECODE1(opobj5, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJT:
    {
        MsgOpObjT m = { 0 };
        DECODE1(opobjt, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        rsprot_p4_1234(&w, (uint32_t)m.selected_combined_id); /* W1_SPELL_ONLY */
        break;
    }
    case PKTOUT_NAME_OPOBJU:
    {
        MsgOpobju m = { 0 };
        DECODE1(opobju, m);
        name = wire_in_tile_target(&w, PKTOUT_NAME_OPOBJT, PKTOUT_NAME_OPOBJU, m.x, m.z, m.id,
                                   m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }

    case PKTOUT_NAME_OPPLAYER1:
    {
        MsgOpPlayer1 m = { 0 };
        DECODE1(opplayer1, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER2:
    {
        MsgOpPlayer2 m = { 0 };
        DECODE1(opplayer2, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER3:
    {
        MsgOpPlayer3 m = { 0 };
        DECODE1(opplayer3, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER4:
    {
        MsgOpPlayer4 m = { 0 };
        DECODE1(opplayer4, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER5:
    {
        MsgOpPlayer5 m = { 0 };
        DECODE1(opplayer5, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER6:
    {
        MsgOpPlayer6 m = { 0 };
        DECODE1(opplayer6, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER7:
    {
        MsgOpPlayer7 m = { 0 };
        DECODE1(opplayer7, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER8:
    {
        MsgOpPlayer8 m = { 0 };
        DECODE1(opplayer8, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYERT:
    {
        MsgOpPlayerT m = { 0 };
        DECODE1(opplayert, m);
        wire_in_index(&w, m.index);
        rsprot_p4_1234(&w, (uint32_t)m.selected_combined_id); /* W1_SPELL_ONLY */
        break;
    }
    case PKTOUT_NAME_OPPLAYERU:
    {
        MsgOpplayeru m = { 0 };
        DECODE1(opplayeru, m);
        name = wire_in_index_target(&w, PKTOUT_NAME_OPPLAYERT, PKTOUT_NAME_OPPLAYERU, m.index,
                                    m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }

    /*
     * A walk. The client sends its own route: the first step absolute, the
     * rest as signed deltas from it, the LAST being the destination
     * (Client.java tryMove: the route array is written from the step nearest
     * the player out to routeX[0], the clicked tile, unless the route was cut
     * at 25). The server paths for itself, so the destination is all it needs.
     */
    case PKTOUT_NAME_MOVE_GAMECLICK:
    {
        MsgMoveClickRs m = { 0 };
        int last;

        DECODE1(move_click_rs, m);
        last = m.route_count - 1;
        wire_in_move(&w, m.key_combination, m.route_x + (last >= 0 ? m.route_dx[last] : 0),
                     m.route_z + (last >= 0 ? m.route_dz[last] : 0));
        break;
    }
    case PKTOUT_NAME_MOVE_MINIMAPCLICK:
    {
        MsgMoveMinimapclickRs m = { 0 };
        int last;

        DECODE1(move_minimapclick_rs, m);
        last = m.route_count - 1;
        wire_in_move(&w, m.key_combination, m.route_x + (last >= 0 ? m.route_dx[last] : 0),
                     m.route_z + (last >= 0 ? m.route_dz[last] : 0));
        name = PKTOUT_NAME_MOVE_GAMECLICK;
        break;
    }
    /* The walk the client sends ahead of an op (OPLOCn, OPNPCn, ...): the op
     * that follows it is what the engine acts on, and the engine walks to its
     * target itself. Nothing to route. */
    case PKTOUT_NAME_MOVE_OPCLICK:
        return PKTOUT_NAME_NONE;

    case PKTOUT_NAME_RESUME_PAUSEBUTTON:
    {
        MsgResumePauseButton m = { 0 };
        DECODE1(resume_pausebutton, m);
        wire_in_resume_pausebutton(&w, m.combined_id, m.sub);
        break;
    }
    /* The character design's Accept: gender, seven kits, five colours, one
     * byte each (the engine's body is the same thirteen bytes). */
    case PKTOUT_NAME_IDK_SAVEDESIGN:
    {
        MsgIdkSavedesign m = { 0 };
        DECODE1(idk_savedesign, m);
        rsprot_p1(&w, m.gender);
        for( int i = 0; i < 7; i++ )
            rsprot_p1(&w, m.idkit[i]);
        for( int i = 0; i < 5; i++ )
            rsprot_p1(&w, m.colours[i]);
        break;
    }
    case PKTOUT_NAME_RESUME_P_COUNTDIALOG:
    {
        MsgResumePCountDialog m = { 0 };
        DECODE1(resume_p_countdialog, m);
        rsprot_p4_1234(&w, m.count);
        break;
    }
    case PKTOUT_NAME_RESUME_P_NAMEDIALOG:
    {
        MsgResumePNameDialog m = { 0 };
        DECODE1(resume_p_namedialog, m);
        if( !m.name )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.name, NULL, 0, out, out_cap, out_len);
    }
    case PKTOUT_NAME_RESUME_P_STRINGDIALOG:
    {
        MsgResumePStringDialog m = { 0 };
        DECODE1(resume_p_stringdialog, m);
        if( !m.string )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.string, NULL, 0, out, out_cap, out_len);
    }
    case PKTOUT_NAME_CLIENT_CHEAT:
    {
        MsgClientCheat m = { 0 };
        size_t text_len;

        DECODE1(client_cheat, m);
        if( !m.command )
            return PKTOUT_NAME_NONE;
        text_len = strlen(m.command);
        if( (int)text_len + 1 > out_cap )
            return PKTOUT_NAME_NONE;
        memcpy(out, m.command, text_len);
        out[text_len] = '\n';
        *out_len = (int)text_len + 1;
        return name;
    }
    /* Public chat has no type byte at this revision: it is always said aloud
     * (type 0). Colour, effect, then the packed text as the world stores it. */
    case PKTOUT_NAME_MESSAGE_PUBLIC:
    {
        MsgMessagePublic m = { 0 };

        DECODE1(message_public, m);
        if( m.huffman_length <= 0 )
            return PKTOUT_NAME_NONE;
        rsprot_p1(&w, 0);
        rsprot_p1(&w, m.colour);
        rsprot_p1(&w, m.effect);
        rsprot_pdata(&w, m.huffman, (size_t)m.huffman_length);
        break;
    }
    case PKTOUT_NAME_MESSAGE_PRIVATE:
    {
        MsgMessagePrivateClient m = { 0 };
        DECODE1(message_private, m);
        if( !m.name )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.name, m.huffman, m.huffman_length, out, out_cap,
                                     out_len);
    }
    case PKTOUT_NAME_FRIENDLIST_ADD:
    {
        MsgFriendListAdd m = { 0 };
        DECODE1(friendlist_add, m);
        if( !m.name )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.name, NULL, 0, out, out_cap, out_len);
    }
    case PKTOUT_NAME_FRIENDLIST_DEL:
    {
        MsgFriendListDel m = { 0 };
        DECODE1(friendlist_del, m);
        if( !m.name )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.name, NULL, 0, out, out_cap, out_len);
    }
    case PKTOUT_NAME_IGNORELIST_ADD:
    {
        MsgIgnoreListAdd m = { 0 };
        DECODE1(ignorelist_add, m);
        if( !m.name )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.name, NULL, 0, out, out_cap, out_len);
    }
    case PKTOUT_NAME_IGNORELIST_DEL:
    {
        MsgIgnoreListDel m = { 0 };
        DECODE1(ignorelist_del, m);
        if( !m.name )
            return PKTOUT_NAME_NONE;
        return w1_modern_string_body(name, m.name, NULL, 0, out, out_cap, out_len);
    }

    /* The 2007 client's report form; it has no bug report. */
    case PKTOUT_NAME_SEND_SNAPSHOT:
    {
        MsgSendSnapshot m = { 0 };
        DECODE1(send_snapshot, m);
        if( !wire_in_send_snapshot(&w, m.name, m.rule_id, m.mute) )
            return PKTOUT_NAME_NONE;
        break;
    }

    /* Empty, or the same three bytes at every revision (CHAT_SETMODE). */
    case PKTOUT_NAME_CLOSE_MODAL:
    case PKTOUT_NAME_IDLE_TIMER:
    case PKTOUT_NAME_NO_TIMEOUT:
    case PKTOUT_NAME_EVENT_MOUSE_MOVE:
    case PKTOUT_NAME_MAP_BUILD_COMPLETE:
    case PKTOUT_NAME_EVENT_APPLET_FOCUS:
    case PKTOUT_NAME_CHAT_SETMODE:
        return wire_in_body(name, in, in_len, out, out_cap, out_len);

    default:
        return PKTOUT_NAME_NONE;
    }
    return wire_in_done(&w, name, out_len);
}

/* ------------------------------------------------------------------ */
/* The tables                                                          */
/* ------------------------------------------------------------------ */

static const struct ToriRSServerWirePayload k_w1_payload = {
    .if_opentop = w1_if_opentop,
    .if_opensub = w1_if_opensub,
    .if_closesub = w1_if_closesub,
    .if_setevents = w1_if_setevents,
    .if_setcolour = w1_if_setcolour,
    .if_sethide = w1_if_sethide,
    .if_setmodel = w1_if_setmodel,
    .if_setobject = w1_if_setobject,
    .if_setposition = w1_if_setposition,
    .if_setscroll = w1_if_setscroll,
    .if_setrotatespeed = w1_if_setrotatespeed,
    .if_setangle = w1_if_setangle,
    .if_settext = w1_if_settext,
    .if_setnpchead = w1_if_setnpchead,
    .if_setanim = w1_if_setanim,
    .if_setplayerhead = w1_if_setplayerhead,
    .if_clearinv = w1_if_clearinv,
    .message_game = w1_message_game,
    .message_private = w1_message_private,
    .varp_small = w1_varp_small,
    .varp_large = w1_varp_large,
    .update_runenergy = w1_update_runenergy,
    .update_runweight = w1_update_runweight,
    .update_stat = w1_update_stat,
    .chat_filter = w1_chat_filter,
    .set_player_op = w1_set_player_op,
    .friendlist_loaded = w1_friendlist_loaded,
    .synth_sound = w1_synth_sound,
    .midi_song = w1_midi_song,
    .midi_song_stop = w1_midi_song_stop,
    .midi_jingle = w1_midi_jingle,
    .cam_shake = w1_cam_shake,
    /* cam_moveto / cam_lookat: NULL. The encoder's own body is this
     * revision's layout exactly (scene-local x, z, p2 height, p1 rate, p1
     * rate2 -- RSProt cam_moveto/cam_lookat v3, the osrs1 row). */
    .inv_full = w1_inv_full,
    .inv_partial = w1_inv_partial,
    .inv_stop_transmit = w1_inv_stop_transmit,
    .run_clientscript = w1_run_clientscript,
    .rebuild_normal_placed = w1_rebuild_normal_placed,
    .zone_header = w1_zone_header,
    .zone_payload = w1_zone_payload,
};

/* Every name here has a writer above, or is written by its send site in
 * torirs_server_encode.c in a layout checked against this revision's codec:
 * HINT_ARROW (p1 type, p2, p2, p1), MINIMAP_TOGGLE (p1), CAM_MOVETO /
 * CAM_LOOKAT, the empty VARP_SYNC / VARP_RESET / CAM_RESET / RESET_ANIMS /
 * LOGOUT, and PLAYER_INFO / NPC_INFO (the 2007 streams, forked there). */
static const int k_w1_transcribed[] = {
    PKT_NAME_IF_OPENTOP,       PKT_NAME_IF_OPENSUB,         PKT_NAME_IF_CLOSESUB,
    PKT_NAME_IF_SETEVENTS,     PKT_NAME_IF_SETCOLOUR,       PKT_NAME_IF_SETHIDE,
    PKT_NAME_IF_SETMODEL,      PKT_NAME_IF_SETOBJECT,       PKT_NAME_IF_SETPOSITION,
    PKT_NAME_IF_SETSCROLLPOS,  PKT_NAME_IF_SETROTATESPEED,  PKT_NAME_IF_SETANGLE,
    PKT_NAME_IF_SETTEXT,       PKT_NAME_IF_SETNPCHEAD,      PKT_NAME_IF_SETANIM,
    PKT_NAME_IF_SETPLAYERHEAD, PKT_NAME_IF_CLEARINV,
    PKT_NAME_MESSAGE_GAME,     PKT_NAME_MESSAGE_PRIVATE,
    PKT_NAME_VARP_SMALL,       PKT_NAME_VARP_LARGE,         PKT_NAME_VARP_SYNC,
    PKT_NAME_VARP_RESET,
    PKT_NAME_UPDATE_RUNENERGY, PKT_NAME_UPDATE_RUNWEIGHT,   PKT_NAME_UPDATE_STAT,
    PKT_NAME_CHAT_FILTER_SETTINGS, PKT_NAME_SET_PLAYER_OP,  PKT_NAME_FRIENDLIST_LOADED,
    PKT_NAME_SYNTH_SOUND,      PKT_NAME_MIDI_SONG,          PKT_NAME_MIDI_SONG_STOP,
    PKT_NAME_MIDI_JINGLE,
    PKT_NAME_CAM_SHAKE,        PKT_NAME_CAM_MOVETO,         PKT_NAME_CAM_LOOKAT,
    PKT_NAME_CAM_RESET,        PKT_NAME_RESET_ANIMS,        PKT_NAME_MINIMAP_TOGGLE,
    PKT_NAME_HINT_ARROW,
    PKT_NAME_UPDATE_INV_FULL,  PKT_NAME_UPDATE_INV_PARTIAL, PKT_NAME_UPDATE_INV_STOP_TRANSMIT,
    PKT_NAME_RUNCLIENTSCRIPT,
    PKT_NAME_REBUILD_NORMAL,
    PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS, PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS,
    PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED,
    PKT_NAME_LOC_ADD_CHANGE,   PKT_NAME_LOC_DEL,            PKT_NAME_LOC_ANIM,
    PKT_NAME_MAP_ANIM,         PKT_NAME_MAP_PROJANIM,       PKT_NAME_OBJ_ADD,
    PKT_NAME_OBJ_DEL,          PKT_NAME_OBJ_COUNT,          PKT_NAME_SOUND_AREA,
    PKT_NAME_PLAYER_INFO,      PKT_NAME_NPC_INFO,
    PKT_NAME_LOGOUT,
};

static const struct ToriRSServerWire k_w1_wire = {
    .name = "osrs1",
    .revision = 1,
    .opcode = w1_opcode,
    .payload_size = w1_size,
    .prot_name = w1_prot_name,
    .zone_sub_code = w1_zone_sub,
    .packetout_size = w1_out_size,
    .packetout_name = w1_out_name,
    .packetout_prot_name = w1_out_prot_name,
    .translate_in = w1_inbound_translate,
    .opcode_smart2 = 0, /* one opcode byte in both directions */
    .appearance = APPEARANCE_ENC_OS1,
    .npc_type_max = TORIRSSERVER_NPC_CONFIG_MAX,
    .local_pid = WIRE_PID_LOGIN_REPLY,
    .rebuild_keys_skip_tutorial_squares = 1,
    .payload = &k_w1_payload,
    .transcribed = k_w1_transcribed,
    .transcribed_count = (int)(sizeof(k_w1_transcribed) / sizeof(k_w1_transcribed[0])),
    .take_veto = w1_take_veto,
};

const struct ToriRSServerWire*
ToriRSServer_Wire1(void)
{
    return &k_w1_wire;
}
