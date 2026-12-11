/* HINT_ARROW. Hand-written -- see hint_arrow.h. */
#include "hint_arrow.h"

/*
 * v1 -- revs 222-234 (RSProx 223-226 read it as 227 does).
 * g1 type, then per type (see the struct).
 */
void
packet_hint_arrow_v1_out(RsprotExec *x, MsgHintArrow *m)
{
    int32_t t;

    RSPROT_U1(x, m->type);
    t = RSPROT_BRANCH(x, m->type);
    if (t == 0) {
        RSPROT_DATA(x, m->skip0, 5);
    } else if (t == 1 || t == 10) {
        RSPROT_U2_12(x, m->index);
        RSPROT_DATA(x, m->skip0, 3);
    } else if (t >= 2 && t <= 6) {
        RSPROT_U2_12(x, m->x);
        RSPROT_U2_12(x, m->z);
        RSPROT_U1(x, m->height);
    }
    else
        rsprot_exec_fail(x, "HINT_ARROW: unknown type");
}

/*
 * v2 -- revs 235-242.
 * 227's arms, plus type 11: g2 world entity index, g3 height.
 */
void
packet_hint_arrow_v2_out(RsprotExec *x, MsgHintArrow *m)
{
    int32_t t;

    RSPROT_U1(x, m->type);
    t = RSPROT_BRANCH(x, m->type);
    if (t == 0) {
        RSPROT_DATA(x, m->skip0, 5);
    } else if (t == 1 || t == 10) {
        RSPROT_U2_12(x, m->index);
        RSPROT_DATA(x, m->skip0, 3);
    } else if (t >= 2 && t <= 6) {
        RSPROT_U2_12(x, m->x);
        RSPROT_U2_12(x, m->z);
        RSPROT_U1(x, m->height);
    } else if (t == 11) {
        RSPROT_U2_12(x, m->index);
        RSPROT_U3_123(x, m->height);
    } else {
        rsprot_exec_fail(x, "HINT_ARROW: unknown type");
    }
}

const RsprotVersionRange rsprot_hint_arrow_out[] = {
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_ID(234), (RsprotCodecFn)packet_hint_arrow_v1_out },
    { RSPROT_OSRS_ID(235), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_hint_arrow_v2_out },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_hint_arrow_v2_out },
};

const int rsprot_hint_arrow_out_count =
    (int)(sizeof(rsprot_hint_arrow_out) / sizeof(rsprot_hint_arrow_out[0]));
