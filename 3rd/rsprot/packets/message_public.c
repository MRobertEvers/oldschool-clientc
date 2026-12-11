/* MESSAGE_PUBLIC. Hand-written; see message_public.h. */
#include "message_public.h"

/* v1 -- revs 222-243. */
void
packet_message_public_v1_in(RsprotExec *x, MsgMessagePublic *m)
{
    RSPROT_U1(x, m->type);
    RSPROT_U1(x, m->colour);
    RSPROT_U1(x, m->effect);
    if (RSPROT_BRANCH(x, m->colour) >= 13 && RSPROT_BRANCH(x, m->colour) <= 20)
        for (int32_t i = 0; i < m->colour - 12; i++)
            RSPROT_U1(x, m->pattern[i]);
    RSPROT_REST_BUT(x, m->huffman, m->huffman_length, RSPROT_BRANCH(x, m->type) == 3 ? 1 : 0);
    if (RSPROT_BRANCH(x, m->type) == 3)
        RSPROT_U1(x, m->clan_type);
}

/* osrsm241 -- the Android 241.4 client (Old School mobile). */
void
packet_message_public_osrsm241_in(RsprotExec *x, MsgMessagePublic *m)
{
    RSPROT_U1(x, m->type);
    RSPROT_U1(x, m->colour);
    RSPROT_U1(x, m->effect);
    if (RSPROT_BRANCH(x, m->colour) >= 13 && RSPROT_BRANCH(x, m->colour) <= 20)
        for (int32_t i = 0; i < m->colour - 12; i++)
            RSPROT_U1(x, m->pattern[i]);
    RSPROT_REST_BUT(x, m->huffman, m->huffman_length, RSPROT_BRANCH(x, m->type) == 3 ? 1 : 0);
    if (RSPROT_BRANCH(x, m->type) == 3)
        RSPROT_U1(x, m->clan_type);
}

/* osrs1 -- the 2013 launch build: colour, effect and the WordPack text, no
 * type byte and no pattern (Client.java's CHAT_SENDPUBLIC: p1 colour, p1
 * effect, WordPack.pack). `type` stays 0. */
void
packet_message_public_osrs1_in(RsprotExec *x, MsgMessagePublic *m)
{
    RSPROT_U1(x, m->colour);
    RSPROT_U1(x, m->effect);
    RSPROT_REST(x, m->huffman, m->huffman_length);
}

const RsprotVersionRange rsprot_message_public_in[] = {
    { RSPROT_OSRS_ID(1), RSPROT_OSRS_ID(1), (RsprotCodecFn)packet_message_public_osrs1_in },
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_message_public_v1_in },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_message_public_osrsm241_in },
};

const int rsprot_message_public_in_count =
    (int)(sizeof(rsprot_message_public_in) / sizeof(rsprot_message_public_in[0]));
