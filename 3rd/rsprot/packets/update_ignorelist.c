/* UPDATE_IGNORELIST. Hand-written -- see update_ignorelist.h for why. */
#include "update_ignorelist.h"

/*
 * Transcribed from RSProt:
 *   protocol/osrs-239/.../game/outgoing/codec/social/UpdateIgnoreListEncoder.kt
 *
 *     for (ignore in message.ignores) {
 *         when (ignore) {
 *             is AddedIgnoredEntry -> {
 *                 buffer.p1(if (ignore.added) 0x1 else 0)
 *                 buffer.pjstr(ignore.name)
 *                 buffer.pjstr(ignore.previousName ?: "")
 *                 buffer.pjstr(ignore.note)
 *             }
 *             is RemovedIgnoredEntry -> {
 *                 buffer.p1(0x4)
 *                 buffer.pjstr(ignore.name)
 *             }
 *         }
 *     }
 *
 * The two arms share their first field, so hoisting it turns a type dispatch
 * into a value dispatch and the bytes are unchanged.
 */

void
packet_update_ignorelist_v1_out(RsprotExec *x, MsgUpdateIgnoreList *m)
{
    for (int32_t i = 0;
         RSPROT_MORE(x, m->count, i, MSG_UPDATE_IGNORELIST_MAX_ENTRIES);
         i++) {
        MsgUpdateIgnoreListEntry *e = &m->entries[i];

        RSPROT_U1(x, e->flags);
        RSPROT_JSTR(x, e->name);
        /* A removal ends here; an add carries two more strings. Only the
         * value 4 is a removal (deob class428.method9746 `var4 == 4`): a 5
         * is an add with its low bit set. */
        if (RSPROT_BRANCH(x, e->flags) != MSG_UPDATE_IGNORELIST_REMOVED) {
            RSPROT_JSTR(x, e->previous_name);
            RSPROT_JSTR(x, e->note);
        }
    }
}

const RsprotVersionRange rsprot_update_ignorelist_out[] = {
    { RSPROT_OSRS_ID(221), RSPROT_OSRS_ID(239), (RsprotCodecFn)packet_update_ignorelist_v1_out },
    /* 240-241 (RSProx osrs-240 and osrs-241, UpdateIgnoreListDecoder): decode body unchanged from 239. */
    { RSPROT_OSRS_ID(240), RSPROT_OSRS_DERIVED_ID(243), (RsprotCodecFn)packet_update_ignorelist_v1_out },
    { RSPROT_OSRSM_ID(241), RSPROT_OSRSM_ID(242), (RsprotCodecFn)packet_update_ignorelist_v1_out },
};

const int rsprot_update_ignorelist_out_count =
    (int)(sizeof(rsprot_update_ignorelist_out) / sizeof(rsprot_update_ignorelist_out[0]));
