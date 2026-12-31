/* MESSAGE_CLANCHANNEL_SYSTEM. Hand-written; see message_clanchannel_system.h. */
#include "message_clanchannel_system.h"

/* v1 -- revs 222-243. */
void
packet_message_clanchannel_system_v1_out(RsprotExec *x, MsgMessageClanchannelSystem *m)
{
    RSPROT_U1(x, m->clan_type);
    RSPROT_U2_12(x, m->world_id);
    RSPROT_U3_123(x, m->world_message_counter);
    RSPROT_REST(x, m->huffman, m->huffman_length);
}

const RsprotVersionRange rsprot_message_clanchannel_system_out[] = {
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_message_clanchannel_system_v1_out },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_message_clanchannel_system_v1_out },
};

const int rsprot_message_clanchannel_system_out_count =
    (int)(sizeof(rsprot_message_clanchannel_system_out) / sizeof(rsprot_message_clanchannel_system_out[0]));
