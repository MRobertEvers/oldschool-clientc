/* FRIENDCHAT_JOIN_LEAVE. Hand-written; see friendchat_join_leave.h. */
#include "friendchat_join_leave.h"

/* v1 -- revs 222-243. */
void
packet_friendchat_join_leave_v1_in(RsprotExec *x, MsgFriendchatJoinLeave *m)
{
    for (int32_t i = 0; RSPROT_MORE(x, m->has_name, i, 1); i++)
        RSPROT_JSTR(x, m->name);
}

/* osrsm241 -- the Android 241.4 client (Old School mobile). */
void
packet_friendchat_join_leave_osrsm241_in(RsprotExec *x, MsgFriendchatJoinLeave *m)
{
    for (int32_t i = 0; RSPROT_MORE(x, m->has_name, i, 1); i++)
        RSPROT_JSTR(x, m->name);
}

const RsprotVersionRange rsprot_friendchat_join_leave_in[] = {
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_friendchat_join_leave_v1_in },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_friendchat_join_leave_osrsm241_in },
};

const int rsprot_friendchat_join_leave_in_count =
    (int)(sizeof(rsprot_friendchat_join_leave_in) / sizeof(rsprot_friendchat_join_leave_in[0]));
