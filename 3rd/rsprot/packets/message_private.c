/* MESSAGE_PRIVATE. Hand-written; see message_private.h. */
#include "message_private.h"

/* v1 -- revs 222-243. */
void
packet_message_private_v1_out(RsprotExec *x, MsgMessagePrivate *m)
{
    RSPROT_JSTR(x, m->sender);
    RSPROT_U2_12(x, m->world_id);
    RSPROT_U3_123(x, m->world_message_counter);
    RSPROT_U1(x, m->chat_crown_type);
    RSPROT_REST(x, m->huffman, m->huffman_length);
}

const RsprotVersionRange rsprot_message_private_out[] = {
    /* osrs1, the 2013 launch build: the same bytes (its client's reader). */
    { RSPROT_OSRS_ID(1), RSPROT_OSRS_ID(1), (RsprotCodecFn)packet_message_private_v1_out },
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_message_private_v1_out },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_message_private_v1_out },
};

const int rsprot_message_private_out_count =
    (int)(sizeof(rsprot_message_private_out) / sizeof(rsprot_message_private_out[0]));

/* v1 -- revs 222-243. */
void
packet_message_private_v1_in(RsprotExec *x, MsgMessagePrivateClient *m)
{
    RSPROT_JSTR(x, m->name);
    RSPROT_REST(x, m->huffman, m->huffman_length);
}

/* osrsm241 -- the Android 241.4 client (Old School mobile). */
void
packet_message_private_osrsm241_in(RsprotExec *x, MsgMessagePrivateClient *m)
{
    RSPROT_JSTR(x, m->name);
    RSPROT_REST(x, m->huffman, m->huffman_length);
}

const RsprotVersionRange rsprot_message_private_in[] = {
    /* osrs1, the 2013 launch build: the same bytes (its client's reader). */
    { RSPROT_OSRS_ID(1), RSPROT_OSRS_ID(1), (RsprotCodecFn)packet_message_private_v1_in },
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_message_private_v1_in },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_message_private_osrsm241_in },
};

const int rsprot_message_private_in_count =
    (int)(sizeof(rsprot_message_private_in) / sizeof(rsprot_message_private_in[0]));
