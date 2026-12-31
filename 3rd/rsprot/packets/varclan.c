/* VARCLAN. Hand-written; see varclan.h. */
#include "varclan.h"

/* v1 -- revs 222-243. */
void
packet_varclan_v1_out(RsprotExec *x, MsgVarclan *m)
{
    RSPROT_U2_12(x, m->id);
    RSPROT_REST(x, m->data, m->data_length);
}

const RsprotVersionRange rsprot_varclan_out[] = {
    { RSPROT_OSRS_ID(222), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_varclan_v1_out },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_varclan_v1_out },
};

const int rsprot_varclan_out_count =
    (int)(sizeof(rsprot_varclan_out) / sizeof(rsprot_varclan_out[0]));
