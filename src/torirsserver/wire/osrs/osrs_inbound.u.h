#include "net/rev/pktnames.h"
#include "torirsserver/wire/core/wire_in.h"

#include "packets/bug_report.h"
#include "packets/friendchat_setrank.h"
#include "packets/send_snapshot.h"
#include "packets/if_buttonx.h"
#include "packets/if_subop.h"
#include "packets/resume_p_objdialog.h"
#include "torirsserver/wire/core/wire_if_inbound.h"
#include "packets/client_cheat.h"
#include "packets/opnpc6.h"
#include "packets/opworldentity1.h"
#include "packets/opworldentity2.h"
#include "packets/opworldentity3.h"
#include "packets/opworldentity4.h"
#include "packets/opworldentity5.h"
#include "packets/opworldentity6.h"
#include "packets/oploc6.h"
#include "packets/oploc6_v2.h"
#include "packets/opnpc1_v2.h"
#include "packets/opnpc2_v2.h"
#include "packets/opnpc3_v2.h"
#include "packets/opnpc4_v2.h"
#include "packets/opnpc5_v2.h"
#include "packets/oploc1_v2.h"
#include "packets/oploc2_v2.h"
#include "packets/oploc3_v2.h"
#include "packets/oploc4_v2.h"
#include "packets/oploc5_v2.h"
#include "packets/oploc1_v3.h"
#include "packets/oploc2_v3.h"
#include "packets/oploc3_v3.h"
#include "packets/oploc4_v3.h"
#include "packets/oploc5_v3.h"
#include "packets/oploct_v2.h"
#include "packets/opobj1_v2.h"
#include "packets/opobj2_v2.h"
#include "packets/opobj3_v2.h"
#include "packets/opobj4_v2.h"
#include "packets/opobj5_v2.h"
#include "packets/opplayer1.h"
#include "packets/opplayer2.h"
#include "packets/opplayer3.h"
#include "packets/opplayer4.h"
#include "packets/opplayer5.h"
#include "packets/opplayer6.h"
#include "packets/opplayer7.h"
#include "packets/opplayer8.h"
#include "packets/opnpct.h"
#include "packets/oploct.h"
#include "packets/opobjt.h"
#include "packets/opplayert.h"
#include "packets/if_buttont.h"
#include "packets/if_buttond.h"
#include "packets/move_gameclick.h"
#include "packets/move_minimapclick.h"
#include "packets/resume_pausebutton.h"
#include "packets/clickworldmap.h"
#include "packets/set_heading.h"
#include "packets/if_script_trigger.h"

#include <assert.h>
#include <string.h>
#include "3rd/rsprot/gen/rsprot_tables.h"
#include "rsprot_buf.h"

/*
 * One OSRS revision's client -> server bodies (WIRE_REV; included by
 * wire/osrs/osrs_wire.u.h), into the canonical ones the world handlers read
 * (wire/core/wire_in.h). Each packet is decoded with RSProt's codec for the
 * revision -- the function the client writes it with -- and a prot the
 * revision does not have is one its table never names, so this file says only
 * which canonical body each one becomes.
 */

/* Decode the payload with the revision's codec for TABLE into `M`; drop the
 * packet unless the revision has one and it read cleanly and exactly. */
#define DECODE(TABLE, M)                                                              \
    do                                                                                \
    {                                                                                 \
        RsprotCodecFn decode_fn_ =                                                    \
            rsprot_version_pick(TABLE, TABLE##_count, ((RsprotRev){ WIRE_RSPROT_REV }));        \
        if( !decode_fn_ )                                                             \
            return PKTOUT_NAME_NONE;                                                  \
        decode_fn_(wire_in_reader(&r, in, in_len), &(M));                             \
        if( !wire_in_read_all(&r) )                                                   \
            return PKTOUT_NAME_NONE;                                                  \
    } while( 0 )

/* Is `wire_opcode` the revision's client prot `prot`? RSProt's runtime table
 * answers; a prot the revision does not have is never it. */
static int
wosrs_client_prot_is(int wire_opcode, char const* prot)
{
    RsprotRevTable const* table = rsprot_rev_table(((RsprotRev){ WIRE_RSPROT_REV }));

    assert(table);
    for( int i = 0; i < table->client_count; i++ )
    {
        if( table->client[i].code == wire_opcode )
            return strcmp(table->client[i].name, prot) == 0;
    }
    return 0;
}

static int
wosrs_inbound_translate(
    int wire_opcode,
    int name,
    uint8_t const* in,
    int in_len,
    uint8_t* out,
    int out_cap,
    int* out_len)
{
    struct WireInReader r;
    struct RsprotBuf w;

    assert(in || in_len == 0);
    assert(out);
    assert(out_len);
    *out_len = 0;
    rsprot_buf_wrap(&w, out, (size_t)out_cap);

    /*
     * The official client's loc ops (242 on). They share their canonical names
     * with the V2/V1 forms this repo's client sends (osrs<N>_prots.h), so the
     * decoder is chosen here by opcode, ahead of the switch on the name.
     *
     * OPLOC1..5_V3 is V2 plus a sub-op byte, with the loc id in three bytes;
     * the client sends it from the menu (Deobfuscator 242 Statics.method14555,
     * class275.field3293) and V2 elsewhere. The sub-op -- which entry of a
     * loc op's sub-menu -- is read by no handler yet; a plain op sends 0.
     * OPLOCT_V2 is OPLOCT with the three-byte id. Unread before 2026-11-17:
     * RuneLite's every loc click was dropped ("not translated").
     */
    if( wosrs_client_prot_is(wire_opcode, "OPLOC1_V3") )
    {
        MsgOpLoc1V3 m = {0};
        DECODE(rsprot_oploc1_v3_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        return wire_in_done(&w, PKTOUT_NAME_OPLOC1, out_len);
    }
    if( wosrs_client_prot_is(wire_opcode, "OPLOC2_V3") )
    {
        MsgOpLoc2V3 m = {0};
        DECODE(rsprot_oploc2_v3_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        return wire_in_done(&w, PKTOUT_NAME_OPLOC2, out_len);
    }
    if( wosrs_client_prot_is(wire_opcode, "OPLOC3_V3") )
    {
        MsgOpLoc3V3 m = {0};
        DECODE(rsprot_oploc3_v3_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        return wire_in_done(&w, PKTOUT_NAME_OPLOC3, out_len);
    }
    if( wosrs_client_prot_is(wire_opcode, "OPLOC4_V3") )
    {
        MsgOpLoc4V3 m = {0};
        DECODE(rsprot_oploc4_v3_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        return wire_in_done(&w, PKTOUT_NAME_OPLOC4, out_len);
    }
    if( wosrs_client_prot_is(wire_opcode, "OPLOC5_V3") )
    {
        MsgOpLoc5V3 m = {0};
        DECODE(rsprot_oploc5_v3_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        return wire_in_done(&w, PKTOUT_NAME_OPLOC5, out_len);
    }
    if( wosrs_client_prot_is(wire_opcode, "OPLOCT_V2") )
    {
        MsgOpLocTV2 m = {0};
        int target;

        DECODE(rsprot_oploct_v2_in, m);
        target = wire_in_tile_target(&w, PKTOUT_NAME_OPLOCT, PKTOUT_NAME_OPLOCU, m.x, m.z, m.id,
                                     m.selected_obj, m.selected_sub, m.selected_combined_id);
        return wire_in_done(&w, target, out_len);
    }

    /* OPLOC6_V2: the official client's loc examine (242 on), OPLOC6 with the loc id
     * in three bytes (RSProx index 4558 [4366]). Same name, chosen by opcode. */
    if( wosrs_client_prot_is(wire_opcode, "OPLOC6_V2") )
    {
        MsgOpLoc6V2 m = {0};
        DECODE(rsprot_oploc6_v2_in, m);
        rsprot_p4_1234(&w, m.id);
        return wire_in_done(&w, PKTOUT_NAME_OPLOC6, out_len);
    }

    switch( name )
    {
    /* Examine (OPNPC6 / OPLOC6): the npc's type, the loc's id, passed on as a
     * plain g4 for the world's examine reply (MESSAGE_GAME 28 / 29). */
    /* A boat hull's ops (OPWORLDENTITY1..5): its world-entity index, passed
     * on as a g4 for the world's vessel op; OPWORLDENTITY6 its examine, by
     * type (RSProx index 4128, rev 238). */
    case PKTOUT_NAME_OPWORLDENTITY1:
    {
        MsgOpWorldEntity1 m = {0};
        DECODE(rsprot_opworldentity1_in, m);
        rsprot_p4_1234(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPWORLDENTITY2:
    {
        MsgOpWorldEntity2 m = {0};
        DECODE(rsprot_opworldentity2_in, m);
        rsprot_p4_1234(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPWORLDENTITY3:
    {
        MsgOpWorldEntity3 m = {0};
        DECODE(rsprot_opworldentity3_in, m);
        rsprot_p4_1234(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPWORLDENTITY4:
    {
        MsgOpWorldEntity4 m = {0};
        DECODE(rsprot_opworldentity4_in, m);
        rsprot_p4_1234(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPWORLDENTITY5:
    {
        MsgOpWorldEntity5 m = {0};
        DECODE(rsprot_opworldentity5_in, m);
        rsprot_p4_1234(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPWORLDENTITY6:
    {
        MsgOpWorldEntity6 m = {0};
        DECODE(rsprot_opworldentity6_in, m);
        rsprot_p4_1234(&w, m.id);
        break;
    }
    case PKTOUT_NAME_OPNPC6:
    {
        MsgOpNpc6 m = {0};
        DECODE(rsprot_opnpc6_in, m);
        rsprot_p4_1234(&w, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC6:
    {
        MsgOpLoc6 m = {0};
        DECODE(rsprot_oploc6_in, m);
        rsprot_p4_1234(&w, m.id);
        break;
    }
    /* 240 on, the cheat is the string and then the autocomplete byte, which
     * Jagex's client always sends (RuneLite 1.13.6: "give coins 200" came as
     * 16 bytes). The shared body reader takes the string alone, so before
     * 2026-11-17 every RuneLite cheat was dropped "not translated". The
     * world's reader wants the classic newline-terminated string. */
    case PKTOUT_NAME_CLIENT_CHEAT:
    {
        MsgClientCheat m = {0};
        size_t text_len;

        DECODE(rsprot_client_cheat_in, m);
        assert(m.command);
        text_len = strlen(m.command);
        if( (int)text_len + 1 > out_cap )
            return PKTOUT_NAME_NONE;
        memcpy(out, m.command, text_len);
        out[text_len] = '\n';
        *out_len = (int)text_len + 1;
        return name;
    }

    case PKTOUT_NAME_OPNPC1:
    {
        MsgOpNpc1V2 m = {0};
        DECODE(rsprot_opnpc1_v2_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC2:
    {
        MsgOpNpc2V2 m = {0};
        DECODE(rsprot_opnpc2_v2_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC3:
    {
        MsgOpNpc3V2 m = {0};
        DECODE(rsprot_opnpc3_v2_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC4:
    {
        MsgOpNpc4V2 m = {0};
        DECODE(rsprot_opnpc4_v2_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPC5:
    {
        MsgOpNpc5V2 m = {0};
        DECODE(rsprot_opnpc5_v2_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPLOC1:
    {
        MsgOpLoc1V2 m = {0};
        DECODE(rsprot_oploc1_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC2:
    {
        MsgOpLoc2V2 m = {0};
        DECODE(rsprot_oploc2_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC3:
    {
        MsgOpLoc3V2 m = {0};
        DECODE(rsprot_oploc3_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC4:
    {
        MsgOpLoc4V2 m = {0};
        DECODE(rsprot_oploc4_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPLOC5:
    {
        MsgOpLoc5V2 m = {0};
        DECODE(rsprot_oploc5_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ1:
    {
        MsgOpObj1V2 m = {0};
        DECODE(rsprot_opobj1_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ2:
    {
        MsgOpObj2V2 m = {0};
        DECODE(rsprot_opobj2_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ3:
    {
        MsgOpObj3V2 m = {0};
        DECODE(rsprot_opobj3_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ4:
    {
        MsgOpObj4V2 m = {0};
        DECODE(rsprot_opobj4_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPOBJ5:
    {
        MsgOpObj5V2 m = {0};
        DECODE(rsprot_opobj5_v2_in, m);
        wire_in_tile(&w, m.x, m.z, m.id);
        break;
    }
    case PKTOUT_NAME_OPPLAYER1:
    {
        MsgOpPlayer1 m = {0};
        DECODE(rsprot_opplayer1_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER2:
    {
        MsgOpPlayer2 m = {0};
        DECODE(rsprot_opplayer2_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER3:
    {
        MsgOpPlayer3 m = {0};
        DECODE(rsprot_opplayer3_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER4:
    {
        MsgOpPlayer4 m = {0};
        DECODE(rsprot_opplayer4_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER5:
    {
        MsgOpPlayer5 m = {0};
        DECODE(rsprot_opplayer5_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER6:
    {
        MsgOpPlayer6 m = {0};
        DECODE(rsprot_opplayer6_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER7:
    {
        MsgOpPlayer7 m = {0};
        DECODE(rsprot_opplayer7_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPPLAYER8:
    {
        MsgOpPlayer8 m = {0};
        DECODE(rsprot_opplayer8_in, m);
        wire_in_index(&w, m.index);
        break;
    }
    case PKTOUT_NAME_OPNPCT:
    {
        MsgOpNpcT m = {0};
        DECODE(rsprot_opnpct_in, m);
        name = wire_in_index_target(&w, PKTOUT_NAME_OPNPCT, PKTOUT_NAME_OPNPCU, m.index,
                                    m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }
    case PKTOUT_NAME_OPLOCT:
    {
        MsgOpLocT m = {0};
        DECODE(rsprot_oploct_in, m);
        name = wire_in_tile_target(&w, PKTOUT_NAME_OPLOCT, PKTOUT_NAME_OPLOCU, m.x, m.z, m.id,
                                   m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }
    case PKTOUT_NAME_OPOBJT:
    {
        MsgOpObjT m = {0};
        DECODE(rsprot_opobjt_in, m);
        name = wire_in_tile_target(&w, PKTOUT_NAME_OPOBJT, PKTOUT_NAME_OPOBJU, m.x, m.z, m.id,
                                   m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }
    case PKTOUT_NAME_OPPLAYERT:
    {
        MsgOpPlayerT m = {0};
        DECODE(rsprot_opplayert_in, m);
        name = wire_in_index_target(&w, PKTOUT_NAME_OPPLAYERT, PKTOUT_NAME_OPPLAYERU, m.index,
                                    m.selected_obj, m.selected_sub, m.selected_combined_id);
        break;
    }
    case PKTOUT_NAME_IF_BUTTONT:
    {
        MsgIfButtonT m = {0};
        DECODE(rsprot_if_buttont_in, m);
        name = wire_in_if_buttont(&w, m.target_combined_id, m.target_obj, m.target_sub,
                                  m.selected_combined_id, m.selected_obj, m.selected_sub);
        break;
    }
    case PKTOUT_NAME_INV_BUTTOND:
    {
        MsgIfButtonD m = {0};
        DECODE(rsprot_if_buttond_in, m);
        wire_in_inv_buttond(&w, m.selected_combined_id, m.selected_obj, m.selected_sub,
                            m.target_combined_id, m.target_obj, m.target_sub);
        break;
    }
    case PKTOUT_NAME_MOVE_GAMECLICK:
    {
        MsgMoveGameClick m = {0};
        DECODE(rsprot_move_gameclick_in, m);
        wire_in_move(&w, m.key_combination, m.x, m.z);
        break;
    }
    case PKTOUT_NAME_MOVE_MINIMAPCLICK:
    {
        MsgMoveMinimapClick m = {0};
        DECODE(rsprot_move_minimapclick_in, m);
        wire_in_move(&w, m.key_combination, m.x, m.z);
        name = PKTOUT_NAME_MOVE_GAMECLICK;
        break;
    }
    case PKTOUT_NAME_RESUME_PAUSEBUTTON:
    {
        MsgResumePauseButton m = {0};
        DECODE(rsprot_resume_pausebutton_in, m);
        wire_in_resume_pausebutton(&w, m.combined_id, m.sub);
        break;
    }
    case PKTOUT_NAME_CLICK_WORLD_MAP:
    {
        MsgClickworldmap m = {0};
        DECODE(rsprot_clickworldmap_in, m);
        wire_in_clickworldmap(&w, m.packed);
        break;
    }
    /* FRIENDCHAT_SETRANK: the name and the rank in this revision's order and
     * transform (RSProt FriendChatSetRank), normalised to p1 rank + name. */
    case PKTOUT_NAME_FRIENDCHAT_SETRANK:
    {
        MsgFriendChatSetRank m = {0};
        DECODE(rsprot_friendchat_setrank_in, m);
        if( !wire_in_friendchat_setrank(&w, m.name, m.rank) )
            return PKTOUT_NAME_NONE;
        break;
    }
    /* The chatbox's two reports: BUG_REPORT's three fields are in another order
     * at almost every revision (RSProt BugReport), SEND_SNAPSHOT's never. */
    case PKTOUT_NAME_BUG_REPORT:
    {
        MsgBugReport m = {0};
        DECODE(rsprot_bug_report_in, m);
        wire_in_bug_report(&w, m.type, m.description, m.instructions);
        break;
    }
    case PKTOUT_NAME_SEND_SNAPSHOT:
    {
        MsgSendSnapshot m = {0};
        DECODE(rsprot_send_snapshot_in, m);
        if( !wire_in_send_snapshot(&w, m.name, m.rule_id, m.mute) )
            return PKTOUT_NAME_NONE;
        break;
    }
    case PKTOUT_NAME_SET_HEADING:
    {
        MsgSetHeading m = {0};
        DECODE(rsprot_set_heading_in, m);
        wire_in_set_heading(&w, m.heading);
        break;
    }
    case PKTOUT_NAME_IF_SCRIPT_TRIGGER:
    {
        MsgIfScriptTrigger m = {0};

        RsprotCodecFn fn = rsprot_version_pick(rsprot_if_script_trigger_in,
                                               rsprot_if_script_trigger_in_count,
                                               ((RsprotRev){ WIRE_RSPROT_REV }));

        if( !fn )
            return PKTOUT_NAME_NONE;
        fn(wire_in_reader(&r, in, in_len), &m);
        if( !wire_in_read_ok(&r) ||
            !wire_in_if_script_trigger(&w, m.sub, m.obj, m.combined_id, m.crc, m.copy,
                                       m.copy_length) )
            return PKTOUT_NAME_NONE;
        break;
    }

    /* Everything else is a body that is the same at
     * 239 and every revision since, or is dropped: passing an untranslated body to a handler is
     * the failure this file exists to remove -- it frames, it validates, and
     * it acts on numbers that came out of the wrong bytes. */
    /* IF_BUTTONX / IF_SUBOP / RESUME_P_OBJDIALOG through the revision's codec,
     * into the canonical bodies: a derived revision (osrs243_<set>) has its
     * obj four bytes on the wire, and the classic layout wire_in_body reads
     * would not frame it. */
    case PKTOUT_NAME_IF_BUTTONX:
    {
        MsgIfButtonX m = {0};
        struct WireIfButton button;

        DECODE(rsprot_if_buttonx_in, m);
        button.component_id = m.combined_id;
        button.sub = m.sub;
        button.object_id = m.obj;
        button.op = m.op;
        button.subop = -1;
        if( button.op < 1 || button.op > 10 )
            return PKTOUT_NAME_NONE;
        wire_in_if_button(&w, &button, 0);
        break;
    }
    case PKTOUT_NAME_IF_SUBOP:
    {
        MsgIfSubOp m = {0};
        struct WireIfButton button;

        DECODE(rsprot_if_subop_in, m);
        button.component_id = m.combined_id;
        button.sub = m.sub;
        button.object_id = m.obj;
        button.op = m.op;
        button.subop = m.subop;
        if( button.op < 1 || button.op > 10 )
            return PKTOUT_NAME_NONE;
        wire_in_if_button(&w, &button, 1);
        break;
    }
    case PKTOUT_NAME_RESUME_P_OBJDIALOG:
    {
        MsgResumePObjDialog m = {0};

        DECODE(rsprot_resume_p_objdialog_in, m);
        wire_in_resume_object(&w, m.obj);
        break;
    }
    default:
        return wire_in_body(name, in, in_len, out, out_cap, out_len);
    }
    return wire_in_done(&w, name, out_len);
}
