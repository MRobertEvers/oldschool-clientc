#ifndef RSPROT_PACKET_IF_OPENTOP_H
#define RSPROT_PACKET_IF_OPENTOP_H

/*
 * IF_OPENTOP — server -> client. Opens an interface as the tree root.
 *
 * ============================================================================
 * THIS FILE IS THE PATTERN every packet file follows. It is hand-written; the
 * generated ones (tools/rsprot_gen.py, from spec/packets) have exactly this
 * shape. Read it before reading the generator.
 * ============================================================================
 *
 * Four things, in this order, and nothing else:
 *
 *   1. the message struct — ONE per packet, stable across every version
 *   2. one codec per distinct layout VERSION, both directions
 *   3. a per-revision alias, so a revision's answer is greppable by name
 *   4. the revision -> version range table
 *
 * ## Why the version, and not the revision, is the unit
 *
 * Measured over RSProt's 19 vendored revision modules (221-239), 423 codec
 * classes: **198 never change layout at all**, and 348 have every layout in a
 * single contiguous run. Organising by revision would copy those 198 layouts
 * nineteen times.
 *
 * IF_OPENTOP is at the other end of that distribution — and is the reason the
 * distinction between a *run* and a *layout* has to be made precisely:
 *
 *     13 contiguous revision runs
 *      4 distinct layouts
 *
 * It cycles p2 / p2_21_add128 / p2_21 / p2_12_add128 and revisits each of them, so the
 * naive "one row per run" scheme would emit thirteen codec bodies for four
 * layouts, and "increment the version on every change" would hand the same
 * bytes four different numbers.
 *
 * ## Version numbers
 *
 * v1..v4 below count this packet's layouts in first-use order, as every
 * generated packet's do (spec/packets/<file>.json lists them in that order). A
 * layout keeps its number where it reappears (IF_OPENTOP's v1 is used at 221,
 * 225 and again at 236): a version is a layout, not a revision run.
 *
 * ## What is deliberately NOT here
 *
 * No opcode and no length. Those are per revision, live in gen/osrs<N>_prot.h,
 * and are the framing layer's business. A codec writes a body.
 */

#include "../include/rsprot_exec.h"

/**
 * One struct for every version — the union of all their fields.
 *
 * This is what keeps the layer above revision-free: the server fills a
 * MsgIfOpenTop and the wire picks the codec. A field a version does not carry
 * is simply not transferred, which is the policy the old hand-written wire
 * adapter already stated ("a writer that ignores an argument is stating that
 * its revision does not carry it") — expressed once per packet here instead of
 * once per argument list there.
 */
typedef struct MsgIfOpenTop
{
    int32_t interface_id;
} MsgIfOpenTop;

/*
 * The four layouts. Every one is two bytes, and every one is a *different* two
 * bytes — which is the shape of bug that costs days: the packet frames
 * perfectly, passes every length assert, and opens a different interface.
 * Under a per-revision layout they would live in four files and could disagree;
 * here they are four lines apart.
 */

/* v1 — revs 221, 225, 236.            IfOpenTopEncoder: p2(interfaceId)     */
void packet_if_opentop_v1_out(RsprotExec *x, MsgIfOpenTop *m);
/* v2 — revs 222, 226, 235, 238.       IfOpenTopEncoder: p2_21_add128(interfaceId) */
void packet_if_opentop_v2_out(RsprotExec *x, MsgIfOpenTop *m);
/* v3 — revs 223-224, 227-230,
 *             232-234, 237.           IfOpenTopEncoder: p2_21(interfaceId) */
void packet_if_opentop_v3_out(RsprotExec *x, MsgIfOpenTop *m);
/* v4 — revs 231, 239.                 IfOpenTopEncoder: p2_12_add128(interfaceId) */
void packet_if_opentop_v4_out(RsprotExec *x, MsgIfOpenTop *m);

/*
 * The per-revision aliases.
 *
 * `packet_if_opentop_osrs239_out` is greppable, which is the point — "what does
 * 239 do for IF_OPENTOP" is answerable without reading a table. They are
 * aliases and not wrappers so there is exactly one function per layout.
 *
 * Every vendored revision gets a row. A revision with no row would be
 * indistinguishable from a revision this packet does not exist in, and those
 * are different facts.
 */
#define packet_if_opentop_osrs1_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs221_out packet_if_opentop_v1_out
#define packet_if_opentop_osrs222_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs223_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs224_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs225_out packet_if_opentop_v1_out
#define packet_if_opentop_osrs226_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs227_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs228_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs229_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs230_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs231_out packet_if_opentop_v4_out
#define packet_if_opentop_osrs232_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs233_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs234_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs235_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs236_out packet_if_opentop_v1_out
#define packet_if_opentop_osrs237_out packet_if_opentop_v3_out
#define packet_if_opentop_osrs238_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs239_out packet_if_opentop_v4_out
#define packet_if_opentop_osrs240_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs241_out packet_if_opentop_v4_out
#define packet_if_opentop_osrs242_out packet_if_opentop_v4_out
#define packet_if_opentop_osrs243_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_1_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_2_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_3_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_4_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_5_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_6_out packet_if_opentop_v2_out
#define packet_if_opentop_osrs243_7_out packet_if_opentop_v2_out
/* osrsm242 -- the Android 242.3 client. */
void packet_if_opentop_osrsm242_out(RsprotExec *x, MsgIfOpenTop *m);
#define packet_if_opentop_osrsm241_out packet_if_opentop_v2_out
#define packet_if_opentop_osrsm242_out packet_if_opentop_osrsm242_out

/** Ranges, because 348 of 423 codec classes have every layout in one
 *  contiguous run — most of these tables are a single row. This packet is the
 *  worst case in the tree at thirteen. */
extern const RsprotVersionRange rsprot_if_opentop_out[];
extern const int rsprot_if_opentop_out_count;

#endif
