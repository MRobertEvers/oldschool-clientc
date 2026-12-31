#ifndef SRC_GAME_CS2_TRANSMIT_H
#define SRC_GAME_CS2_TRANSMIT_H

/*
 * THE TRANSMIT LISTENERS: which scripts a changed value runs.
 *
 * Three channels keep a table of listeners with trigger lists -- varps,
 * inventories, skills -- and a pass walks one table and calls every listener
 * that is due (RS_CS2_TransmitPass). The rest (friends, chat, run energy, ...)
 * have no trigger list: every widget holding the hook runs, and the widgets are
 * noted when the change is reported, before any script of that round runs
 * (RS_CS2_RaiseTreeHooks).
 */

#include "ui/uitree.h"

#include <stdint.h>

struct RS_CS2Host;
struct RS_CS2TransmitHook;

enum RS_CS2TransmitChannel
{
    RS_CS2_TRANSMIT_INV = 0,
    RS_CS2_TRANSMIT_VAR,
    RS_CS2_TRANSMIT_STAT,
};

/** Call every due listener of `channel`, one after another. `unhidden_only`:
 *  only those that missed a change while hidden. `ids` are the changed skills
 *  (RS_CS2_TRANSMIT_STAT; none: every listener); the other two channels read
 *  what changed from the host's rings, and take `ids` for the trace alone. */
void
RS_CS2_TransmitPass(
    struct RS_CS2Host* host,
    enum RS_CS2TransmitChannel channel,
    int unhidden_only,
    int const* ids,
    int id_count);

/** Raise hook `kind` of every node that holds one, in node order. With
 *  `shown_only` a node that is hidden, or under one that is, is passed over. */
void
RS_CS2_RaiseTreeHooks(
    struct RS_CS2Host* host,
    enum UITreeHookKind kind,
    int shown_only);

/** Call the onSubChange hook of every node that holds one: a sub-interface came
 *  or went. The gameframe's decide whether the sidebar shows its tab strip or
 *  what replaced it. */
void
RS_CS2_CallSubChangeHooks(struct RS_CS2Host* host);

/** Whether a transmit listener is due: the reference's per-component rule.
 *  `serial` is the channel's change count and must be past `last_seen_serial`;
 *  `ring` is that channel's RS_CS2_HOST_CHANGE_RING ids. `trigger_ids` is
 *  sorted ascending (a hook's interned list always is). */
int
RS_CS2_TransmitHookDue(
    int const* trigger_ids,
    int trigger_count,
    uint32_t last_seen_serial,
    uint32_t serial,
    int const* ring);

/** True when a var-transmit hook's compiled varp trigger set intersects the
 *  changed base-varp ids. A zero-sized side is the wildcard form. */
int
RS_CS2_VarTransmitTriggersMatch(
    struct RS_CS2TransmitHook const* hook,
    int const* var_ids,
    int var_count);

#endif
