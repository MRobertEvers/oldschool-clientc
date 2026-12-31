/*
 * wev_test — SAILING_PLAN C1 gate: the WORLDENTITY_INFO delta reader against
 * hand-computed byte sequences, the class458 interpolator against
 * hand-computed segments (including the 2047→1 wraparound arc), the footprint
 * corner bake, and the WevConfig decode against archive 72 of the real
 * cache.osrs239 (skipped with a loud message when the cache is absent — the
 * synthetic decode checks still run).
 *
 *   make -C src test-wev            (runs from src/, cache at ../cache.osrs239)
 */
#include "world/wev.h"
#include "world/worldview.h"
#include "world/world.h"
#include "toridraw_math.h"

#include "net/rev/gameproto_revisions.h"
#include "net/rev/revpacket.h"

/* rscache (synchronous disk read — same pattern as engine/test/seal_rig_scan.c) */
#include "dat2disk.h"
#include "datatypes/dat2_configs.h"
#include "filelist.h"
#include "revisions/revisions.h"
#include "rscache.h"

#include <assert.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* assert() with the sentence attached (same shape as rs_gameproto_exec_test):
 * aborts on the first failure, because a half-run gate proves nothing. */
#define TEST_WEV_ASSERT(cond, msg)                                                                 \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);                      \
            abort();                                                                               \
        }                                                                                          \
    } while( 0 )

/* ------------------------------------------------------------------ */
/* WORLDENTITY_INFO parse: the 2-bit-per-axis delta reader              */
/* ------------------------------------------------------------------ */

/* Free what the last parse allocated (struct PktWorldEntityInfo owns its
 * arrays) and clear the packet for the next one. */
static void
wev_packet_reset(struct RevPacket* p)
{
    gameproto_free(p);
    memset(p, 0, sizeof(*p));
}

static void
test_parse_deltas(void)
{
    struct GameProtoRevTable const* rev = GameProtoRev_OSRS239();
    struct RevPacket p = { 0 };

    /* Op 2 (enqueue), mask 0x61 = dx:i8 | dz:i16<<4 | dangle:i8<<6.
     * dx = 5, dz = 0xFED4 = -300, dangle = 0xF8 = -8; updateFlags 0x1 with
     * seq 0x0102 = 258, delay 7. Hand-laid, read back exactly. */
    uint8_t move[] = { 0x01, 0x02, 0x61, 0x05, 0xFE, 0xD4, 0xF8, 0x01, 0x01, 0x02, 0x07 };

    wev_packet_reset(&p);
    TEST_WEV_ASSERT(
        rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), move, (int)sizeof(move), &p),
        "enqueue-op packet parses");
    TEST_WEV_ASSERT(p._worldentity_info.count == 1, "one update");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].op == PKT_WEV_OP_ENQUEUE, "op is enqueue");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].dx == 5, "dx i8 positive");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].dy == 0, "dy code 0 reads nothing");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].dz == -300, "dz i16 sign-extends");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].dangle == -8, "dangle i8 sign-extends");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].update_flags == 0x1, "updateFlags kept");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].has_seq == 1, "bit 0x1 announces seq");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].seq_id == 258, "seq id u16 be");
    TEST_WEV_ASSERT(p._worldentity_info.updates[0].seq_delay == 7, "seq delay u8");
    TEST_WEV_ASSERT(p._worldentity_info.spawn_count == 0, "no spawn trailer");

    /* A byte short must fail as a whole, not apply a half-read update. */
    wev_packet_reset(&p);
    TEST_WEV_ASSERT(
        !rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), move, (int)sizeof(move) - 1, &p),
        "truncated enqueue packet rejected");

    /* A trailing byte is a malformed spawn trailer, also a whole-packet drop. */
    {
        uint8_t padded[sizeof(move) + 1];

        memcpy(padded, move, sizeof(move));
        padded[sizeof(move)] = 0x00;
        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            !rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), padded, (int)sizeof(padded), &p),
            "trailing garbage rejected");
    }

    /* Op 3 (snap) with an i32 dx (code 3): 0x00010000 = 65536. */
    {
        uint8_t snap[] = { 0x01, 0x03, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00 };

        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), snap, (int)sizeof(snap), &p),
            "snap-op packet parses");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].op == PKT_WEV_OP_SNAP, "op is snap");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].dx == 65536, "dx i32 be");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].dz == 0, "dz code 0");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].has_seq == 0, "flags 0 carries no seq");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].seq_id == -1, "no-seq default is -1");
        TEST_WEV_ASSERT(
            p._worldentity_info.updates[0].has_op_mask == 0, "flags 0 carries no op mask");
        TEST_WEV_ASSERT(
            p._worldentity_info.updates[0].op_mask == PKT_WEV_OP_MASK_ALL,
            "absent op mask defaults to all five");
    }

    /* Despawn (0) reads NOTHING past its op byte — not even a flags byte
     * (deob Statics.method977 guards the whole record on `op != 0`). Reading
     * one here would eat the next record's op and desync the walk. Op 1 is
     * flags-only; the 65535 seq id is the wire's "clear", surfaced as -1. */
    {
        uint8_t mixed[] = { 0x02, 0x00, 0x01, 0x01, 0xFF, 0xFF, 0x00 };

        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), mixed, (int)sizeof(mixed), &p),
            "despawn + flags-only packet parses");
        TEST_WEV_ASSERT(p._worldentity_info.count == 2, "two updates");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].op == PKT_WEV_OP_DESPAWN, "op 0");
        TEST_WEV_ASSERT(
            p._worldentity_info.updates[0].update_flags == 0, "despawn reads no flags byte");
        TEST_WEV_ASSERT(p._worldentity_info.updates[1].op == PKT_WEV_OP_FLAGS, "op 1");
        TEST_WEV_ASSERT(p._worldentity_info.updates[1].has_seq == 1, "seq payload present");
        TEST_WEV_ASSERT(p._worldentity_info.updates[1].seq_id == -1, "65535 clears to -1");
    }

    /* updateFlags bit 0x2 is the 5-bit op-enabled mask (deob field5694) read
     * through (128 - b) & 0xFF, and it precedes the bit-0x1 seq payload.
     * b = 0x61 (97) -> 128 - 97 = 31, every op enabled. */
    {
        uint8_t opmask[] = { 0x01, 0x01, 0x03, 0x61, 0x01, 0x02, 0x07 };

        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), opmask, (int)sizeof(opmask), &p),
            "flags 0x3 packet parses");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].has_op_mask == 1, "bit 0x2 announces mask");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].op_mask == 31, "(128 - 97) & 0xFF");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].has_seq == 1, "bit 0x1 still read after");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].seq_id == 258, "seq id follows the mask");
        TEST_WEV_ASSERT(p._worldentity_info.updates[0].seq_delay == 7, "seq delay last");
    }

    /* An op past 3, and a count whose records the frame does not hold, are
     * protocol violations the parse layer rejects whole. */
    {
        uint8_t bad_op[] = { 0x01, 0x04, 0x00 };
        uint8_t short_count[] = { 0x10 };

        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            !rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), bad_op, (int)sizeof(bad_op), &p),
            "op 4 rejected");
        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            !rev->parse_wire(
                rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), short_count, (int)sizeof(short_count), &p),
            "count 16 with no records rejected");
    }

    /* A busy world is not a violation: RSProx 4281 (a Salvaging spot) moves 25
     * hulls every tick, `19 01 00 01 00 ...`. A 15-entity bound used to drop
     * that whole frame, the recorder's own boat with it. */
    {
        uint8_t busy[1 + 25 * 2];

        busy[0] = 25;
        for( int i = 0; i < 25; i++ )
        {
            busy[1 + i * 2] = 0x01; /* op 1: flags only */
            busy[2 + i * 2] = 0x00; /* no flags */
        }
        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), busy, (int)sizeof(busy), &p),
            "25 hulls parse");
        TEST_WEV_ASSERT(p._worldentity_info.count == 25, "every record kept");
        TEST_WEV_ASSERT(p._worldentity_info.updates[24].op == PKT_WEV_OP_FLAGS, "the last one too");
    }
    wev_packet_reset(&p);

    printf("ok - WORLDENTITY_INFO delta reader (i8/i16/i32, signs, seq, bounds)\n");
}

static void
test_parse_spawn_trailer(void)
{
    struct GameProtoRevTable const* rev = GameProtoRev_OSRS239();
    struct RevPacket p = { 0 };

    /*
     * count 0, then two trailer records in the deob's field order (id g2be,
     * updateFlags u8, sizeByte through (-b) & 0xFF, ownerTypeIndex through
     * (b - 128) & 0xFF, configId as a SIGNED LITTLE-ENDIAN u16, the absolute
     * transform, and only then the updateFlags payload):
     *
     *   id 3, flags 0, size byte 0xDF → 0x21 (2x8 by 1x8 tiles), priority
     *     byte 0x81 → 1, config 05 00 → 5, mask 0x22 (dx:i16, dz:i16),
     *     x 0x1900 = 6400, z 0x3200 = 12800; no flag payload;
     *   id 4, flags 0x1, size byte 0xEF → 0x11, priority byte 0x82 → 2,
     *     config 01 00 → 1, mask 0xC0 (dangle:i32), dangle 0x00000802 = 2050
     *     → wraps to 2, then the trailing seq 13428 delay 5.
     */
    uint8_t body[] = {
        0x00,                               /* count */
        0x00, 0x03, 0x00, 0xDF, 0x81,       /* id, flags, size, priority */
        0x05, 0x00,                         /* config (le) */
        0x22, 0x19, 0x00, 0x32, 0x00,       /* mask, x, z */
        0x00, 0x04, 0x01, 0xEF, 0x82,       /* id, flags, size, priority */
        0x01, 0x00,                         /* config (le) */
        0xC0, 0x00, 0x00, 0x08, 0x02,       /* mask, dangle */
        0x34, 0x74, 0x05,                   /* flag payload: seq, delay */
    };

    wev_packet_reset(&p);
    TEST_WEV_ASSERT(
        rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), body, (int)sizeof(body), &p),
        "spawn trailer parses");
    TEST_WEV_ASSERT(p._worldentity_info.count == 0, "no updates");
    TEST_WEV_ASSERT(p._worldentity_info.spawn_count == 2, "two spawns");

    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].id == 3, "spawn 0 id");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].update_flags == 0, "spawn 0 flags");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].size_x_tiles == 16, "high nibble x8 tiles");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].size_z_tiles == 8, "low nibble x8 tiles");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].priority_group == 1, "spawn 0 priority");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].config_id == 5, "spawn 0 config");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].x == 6400, "spawn 0 x from i16 delta");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].z == 12800, "spawn 0 z from i16 delta");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[0].angle == 0, "spawn 0 angle default 0");

    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].id == 4, "spawn 1 id");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].has_seq == 1, "spawn 1 seq present");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].seq_id == 13428, "spawn 1 seq id");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].seq_delay == 5, "spawn 1 seq delay");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].size_x_tiles == 8, "spawn 1 size x");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].size_z_tiles == 8, "spawn 1 size z");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].priority_group == 2, "spawn 1 priority");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].config_id == 1, "spawn 1 config");
    TEST_WEV_ASSERT(p._worldentity_info.spawns[1].angle == 2, "spawn angle wraps & 0x7FF");
    TEST_WEV_ASSERT(
        p._worldentity_info.spawns[1].op_mask == PKT_WEV_OP_MASK_ALL,
        "flags 0x1 leaves the op mask at its default");

    /* Truncating the last delta byte must reject the whole packet. */
    wev_packet_reset(&p);
    TEST_WEV_ASSERT(
        !rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), body, (int)sizeof(body) - 1, &p),
        "truncated spawn trailer rejected");

    /* Id 0 is a real hull before 237 (RSProx 4281 spawns one), and the decode
     * carries what the wire says either way: ids are the server's global
     * indices, mapped to view slots by the exec, never bounded here. */
    {
        uint8_t bad_id[] = { 0x00, 0x00, 0x00, 0x00, 0x11, 0x00, 0x00, 0x01, 0x00 };

        wev_packet_reset(&p);
        TEST_WEV_ASSERT(
            rev->parse_wire(rev, rev->packetin_wire(PKT_NAME_WORLDENTITY_INFO), bad_id, (int)sizeof(bad_id), &p),
            "a spawn naming id 0 decodes");
        TEST_WEV_ASSERT(p._worldentity_info.spawn_count == 1 && p._worldentity_info.spawns[0].id == 0,
                        "with its id as the wire states it");
    }
    wev_packet_reset(&p);

    printf("ok - WORLDENTITY_INFO spawn trailer (sizes, absolute transform, seq)\n");
}

/* ------------------------------------------------------------------ */
/* Interpolator (class458)                                             */
/* ------------------------------------------------------------------ */

static void
test_interpolator(void)
{
    struct WevConfig cfg;
    struct Wevs wevs;
    struct Wev* w;

    WevConfig_Init(&cfg, 1);
    Wevs_Init(&wevs);

    /*
     * Linear x: 0 → 1280, armed at cycle 0 and landing at cycle 30.
     *
     * The window is [arm - 1, enqueue + 30] — 31 cycles wide, not 30 (deob
     * class458.method10184 sets its start a cycle in the past). So the very
     * first step is already 1/31 of the way along, and cycle 15 is 16/31, not
     * a half. These are the deob's numbers; a clean 0 / 640 would mean the
     * window had silently been re-derived.
     */
    w = Wevs_Spawn(&wevs, 1, WORLDVIEW_ROOT, &cfg, 1, 0, 0, 0, 0, 0);
    Wev_ApplyMove(w, 1280, 0, 0, 0, false, 0.0);
    Wev_Interpolate(w, 0.0);
    TEST_WEV_ASSERT(w->x == 1280 * 1 / 31, "first step is 1/31 in, not 0");
    Wev_Interpolate(w, 15.0);
    TEST_WEV_ASSERT(w->x == 1280 * 16 / 31, "cycle 15 is 16/31 of the window");
    Wev_Interpolate(w, 30.0);
    TEST_WEV_ASSERT(w->x == 1280, "segment lands exactly on its target");
    TEST_WEV_ASSERT(w->queue_count == 0, "landed segment drops the pending count");
    /* Nothing pending: rest on slot 0 however late the clock runs. */
    Wev_Interpolate(w, 500.0);
    TEST_WEV_ASSERT(w->x == 1280, "drained queue rests on the current target");

    /* Snap chains off the current target and teleports, no segment. */
    Wev_ApplyMove(w, 100, 0, 50, 10, true, 40.0);
    TEST_WEV_ASSERT(w->x == 1380, "snap x immediate");
    TEST_WEV_ASSERT(w->z == 50, "snap z immediate");
    TEST_WEV_ASSERT(w->angle == 10, "snap angle immediate");
    TEST_WEV_ASSERT(w->queue_count == 0, "snap leaves no segment");
    /* A delta after a snap chains off where the snap put it. */
    Wev_ApplyMove(w, 20, 0, 0, 0, false, 41.0);
    TEST_WEV_ASSERT(w->queue[0].x == 1400, "snap target is the next delta's base");

    /* Wraparound 2047 → 1: d = (1-2047) & 0x7FF = 2, so the arc crosses 0
     * instead of sweeping 2046 units backwards. Halfway through a 31-cycle
     * window (16/31 of an arc of 2) is one unit, i.e. exactly 0. */
    w = Wevs_Spawn(&wevs, 2, WORLDVIEW_ROOT, &cfg, 1, 0, 0, 2047, 0, 0);
    Wev_ApplyMove(w, 0, 0, 0, 2, false, 0.0);
    TEST_WEV_ASSERT(w->queue[0].angle == 1, "target = (2047+2) & 0x7FF");
    Wev_Interpolate(w, 0.0);
    Wev_Interpolate(w, 15.0);
    TEST_WEV_ASSERT(w->angle == 0, "midpoint of 2047→1 is 0, through the wrap");
    Wev_Interpolate(w, 30.0);
    TEST_WEV_ASSERT(w->angle == 1, "wraparound arc lands on 1");

    /* Reverse arc 1 → 2047: d = 2046 > 1024 → -2, crossing 0 downwards. */
    w = Wevs_Spawn(&wevs, 3, WORLDVIEW_ROOT, &cfg, 1, 0, 0, 1, 0, 0);
    Wev_ApplyMove(w, 0, 0, 0, -2, false, 0.0);
    TEST_WEV_ASSERT(w->queue[0].angle == 2047, "target = (1-2) & 0x7FF");
    Wev_Interpolate(w, 0.0);
    Wev_Interpolate(w, 15.0);
    TEST_WEV_ASSERT(w->angle == 0, "midpoint of 1→2047 is 0, through the wrap");
    Wev_Interpolate(w, 30.0);
    TEST_WEV_ASSERT(w->angle == 2047, "reverse arc lands on 2047");

    /*
     * Two segments. Deltas chain off the NEWEST queued target, and the arm
     * SNAPSHOTS its target: a segment already in flight finishes on the
     * target it was armed with, and only the next arm sees the newer one
     * (deob class458.method10184 copies the transform, it does not alias it).
     */
    w = Wevs_Spawn(&wevs, 4, WORLDVIEW_ROOT, &cfg, 1, 0, 0, 0, 0, 0);
    Wev_ApplyMove(w, 128, 0, 0, 0, false, 0.0);
    Wev_Interpolate(w, 0.0); /* arms toward 128 over [-1, 30] */
    Wev_ApplyMove(w, 128, 0, 0, 0, false, 30.0);
    TEST_WEV_ASSERT(w->queue_count == 2, "two pending segments");
    TEST_WEV_ASSERT(w->queue[0].x == 256, "second delta chains off the first target");
    TEST_WEV_ASSERT(w->queue[1].x == 128, "the rotate pushed the first target down a slot");
    Wev_Interpolate(w, 30.0);
    TEST_WEV_ASSERT(w->x == 128, "the armed segment lands on the target it was armed with");
    TEST_WEV_ASSERT(w->queue_count == 1, "one segment paid off");
    /* Re-armed at 45 over [44, 30 + 30]: half of that window is cycle 52. */
    Wev_Interpolate(w, 45.0);
    Wev_Interpolate(w, 52.0);
    TEST_WEV_ASSERT(w->x == 192, "second segment at half of its own window");
    Wev_Interpolate(w, 60.0);
    TEST_WEV_ASSERT(w->x == 256, "second segment lands");
    TEST_WEV_ASSERT(w->queue_count == 0, "queue drained");

    /*
     * A tenth pending segment is dropped, not asserted (deob
     * class467.method10446 caps field5691 at 9). The count saturates and the
     * oldest entry falls off the ring, but slot 0 — the destination — always
     * survives, so the boat still ends up where the server put it.
     */
    w = Wevs_Spawn(&wevs, 5, WORLDVIEW_ROOT, &cfg, 1, 0, 0, 0, 0, 0);
    for( int i = 0; i < 12; i++ )
        Wev_ApplyMove(w, 128, 0, 0, 0, false, (double)(i * 30));
    TEST_WEV_ASSERT(w->queue_count == WEV_TARGET_PENDING_MAX, "pending saturates at nine");
    TEST_WEV_ASSERT(w->queue[0].x == 128 * 12, "every delta still chained; nothing was lost");

    /*
     * ...and the backlog does not replay the stale path at 30 cycles a
     * segment. Every remaining segment is armed against the same slot-0
     * target with a window that expired long ago, so nine frames drain nine
     * segments and the hull is already at the destination on the first.
     */
    Wev_Interpolate(w, 400.0);
    TEST_WEV_ASSERT(w->x == 128 * 12, "an expired window lands immediately");
    TEST_WEV_ASSERT(w->queue_count == WEV_TARGET_PENDING_MAX - 1, "one drained per frame");
    for( int i = 1; i < WEV_TARGET_PENDING_MAX; i++ )
        Wev_Interpolate(w, 400.0 + (double)i);
    TEST_WEV_ASSERT(w->queue_count == 0, "backlog drained");
    TEST_WEV_ASSERT(w->x == 128 * 12, "and never left the destination");

    printf("ok - interpolator (linear, wraparound both ways, snap, backlog cap, drain)\n");
}

/* A view's World whose terrain encodes what it is sampled with, so the
 * assertions below pin which view and level each hull read, not just that
 * terrain was read: a corner at tile tx is tx * 128 high, so the interpolated
 * height at fine x is x exactly, plus 3000 per level and `marker` for the
 * view (heights are int16: the ramp stops at tile 20, past every hull here).
 * Its base is tile 0, so scene-local x is the wire's absolute x. */
static struct World*
test_view_world(int marker)
{
    struct World* world = World_New();

    World_ResetScene(world, 50, 50, 104);
    world->_base_tile_x = 0;
    world->_base_tile_z = 0;
    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        for( int z = 0; z <= world->_scene_size; z++ )
            for( int x = 0; x <= world->_scene_size; x++ )
                heightmap_set(world->heightmap, x, z, level, (x < 20 ? x : 20) * 128 + level * 3000 + marker);
    return world;
}

static void
test_frame_driver(void)
{
    struct WevConfig cfg;
    struct Wevs wevs;
    struct Wev* boat;
    struct Wev* nested;

    struct WorldviewRegistry views;
    struct World* root = test_view_world(0);
    struct World* deck = test_view_world(16000);

    WevConfig_Init(&cfg, 1);
    cfg.plane = 1;
    Wevs_Init(&wevs);
    memset(&views, 0, sizeof(views));
    views.views[WORLDVIEW_ROOT].live = true;
    views.views[WORLDVIEW_ROOT].world = root;
    views.views[5].live = true;
    views.views[5].world = deck;

    /* A boat under the root and a nested entity under the boat's view: the
     * worklist must reach both, and each height comes from the hook. */
    boat = Wevs_Spawn(&wevs, 5, WORLDVIEW_ROOT, &cfg, 1, 1000, 0, 0, 0, 0);
    nested = Wevs_Spawn(&wevs, 6, 5, &cfg, 1, 2000, 0, 0, 0, 0);
    Wev_ApplyMove(boat, 300, 0, 0, 0, false, 0.0);

    /* The spawn record carries no level, so both start on the surface plane. */
    TEST_WEV_ASSERT(boat->parent_level == 0, "spawn defaults to the surface plane");

    /*
     * What SET_ACTIVE_WORLD does when the rebuild lands: the level each hull
     * floats on inside its PARENT world. Deliberately three distinct values --
     * `cfg.plane` (1) is the plane the deck is authored at inside the entity's
     * OWN staging world, and sampling the parent's terrain there is the bug
     * these numbers exist to catch. Neither hull may read it, and neither may
     * read a hardcoded 0 either.
     */
    boat->parent_level = 2;
    nested->parent_level = 3;

    Wevs_Frame(&wevs, 15.0, &views);
    TEST_WEV_ASSERT(wevs.clock == 15.0, "clock advances by frame_cycles");
    /* Armed on this very frame, so the window is [14, 30] and one cycle of it
     * has passed: 1000 + 300/16 = 1018. */
    TEST_WEV_ASSERT(boat->x == 1018, "driver interpolates the boat");
    /* 1018 + 2*3000 + 0 -- the root's terrain, the hull's own parent_level. */
    TEST_WEV_ASSERT(boat->y == 7018, "boat height sampled against the ROOT view at parent_level");
    TEST_WEV_ASSERT(nested->x == 2000, "nested entity reached through the worklist");
    /* 2000 + 3*3000 + 16000 -- the carrier's terrain, the nested parent_level. */
    TEST_WEV_ASSERT(
        nested->y == 27000, "nested height sampled against its carrier's view at parent_level");

    boat->y = -12345;
    Wevs_Frame(&wevs, 15.0, &views);
    TEST_WEV_ASSERT(wevs.clock == 30.0, "clock keeps accumulating");
    TEST_WEV_ASSERT(boat->x == 1300, "second frame lands the segment");
    /* 1300 + 2*3000: the level rides along, the height never interpolates. */
    TEST_WEV_ASSERT(boat->y == 7300, "height re-sampled every frame, never interpolated");

    World_Free(root);
    World_Free(deck);
    printf("ok - per-frame driver (worklist, clock, terrain of the parent view)\n");
}

/* ------------------------------------------------------------------ */
/* Config decode + corner bake                                         */
/* ------------------------------------------------------------------ */

static void
test_config_decode_synthetic(void)
{
    struct WevConfig cfg;

    /* One record exercising every field family. */
    uint8_t rec[] = {
        2,  1,                            /* plane */
        4,  0xFF, 0xC0,                   /* pivot_x = -64 */
        7,  0xFF, 0x00,                   /* bounds_off_z = -256 (op 7 is signed) */
        8,  0x02, 0x00,                   /* bounds_w = 512 (op 8 is the SIZE) */
        9,  0x01, 0x00,                   /* bounds_h = 256 */
        12, 'S', 'h', 'i', 'p', 0,        /* name */
        14,                               /* parameterless flag */
        15, 'B', 'o', 'a', 'r', 'd', 0,   /* ops[0] */
        20, 0x09, 0x87,                   /* category = 2439 */
        25, 0x34, 0x74,                   /* anim = 13428 */
        0,
    };

    TEST_WEV_ASSERT(
        WevConfig_Decode(&cfg, 7, rec, (int)sizeof(rec)), "synthetic record decodes clean");
    TEST_WEV_ASSERT(cfg.id == 7, "id kept");
    TEST_WEV_ASSERT(cfg.plane == 1, "plane");
    TEST_WEV_ASSERT(cfg.pivot_x == -64, "pivot_x signed");
    TEST_WEV_ASSERT(cfg.bounds_w == 512, "op 8 is the box width");
    TEST_WEV_ASSERT(cfg.bounds_h == 256, "op 9 is the box height");
    TEST_WEV_ASSERT(cfg.bounds_off_x == 0, "op 6 absent leaves the x offset 0");
    TEST_WEV_ASSERT(cfg.bounds_off_z == -256, "op 7 is the z offset, signed");
    TEST_WEV_ASSERT(cfg.name && strcmp(cfg.name, "Ship") == 0, "name string");
    TEST_WEV_ASSERT(cfg.flag14, "op 14 is a flag, not a string");
    TEST_WEV_ASSERT(cfg.ops[0] && strcmp(cfg.ops[0], "Board") == 0, "op 15 is ops[0]");
    TEST_WEV_ASSERT(cfg.category == 2439, "category");
    TEST_WEV_ASSERT(cfg.anim_id == 13428, "anim id");
    TEST_WEV_ASSERT(cfg.click_mode == 2, "click mode defaults to 2");
    TEST_WEV_ASSERT(cfg.flat_hsl == WEV_FLAT_HSL_DEFAULT, "flat HSL default 39188");

    /* Corner bake off those bounds: margin[0] = 0, so index 0 is the box
     * itself — half-extents 256 x 128, centred at (0,-256). Bucket 0 is the
     * unrotated box; bucket 4 (512 units = 90°) swaps the axes. Corner 2 is
     * (+x,+z) pre-rotation. */
    TEST_WEV_ASSERT(cfg.corner_x[0][0][0] == -256, "bucket 0 corner 0 x");
    TEST_WEV_ASSERT(cfg.corner_z[0][0][0] == -384, "bucket 0 corner 0 z");
    TEST_WEV_ASSERT(cfg.corner_x[0][0][2] == 256, "bucket 0 corner 2 x");
    TEST_WEV_ASSERT(cfg.corner_z[0][0][2] == -128, "bucket 0 corner 2 z");
    /* Bucket 4 (90°) in the ENGINE's rotation sense — the same one
     * Wev_ParentFromDeck and the descent transform apply (x' = x·cos + z·sin,
     * z' = z·cos − x·sin), so a bounds_off centre lands on the same side of
     * the hull the drawn geometry does. Corner 2 pre-rotation is
     * (+256, −128): sin=1,cos=0 maps it to (−128, −256). */
    TEST_WEV_ASSERT(cfg.corner_x[0][4][2] == -128, "90-degree bucket rotates x (engine sense)");
    TEST_WEV_ASSERT(cfg.corner_z[0][4][2] == -256, "90-degree bucket rotates z (engine sense)");
    /* The three inflations sit above the true box, never below it. */
    TEST_WEV_ASSERT(cfg.corner_x[1][0][2] == 256 + 256, "margin 1 inflates by 256");
    TEST_WEV_ASSERT(cfg.corner_x[3][0][2] == 256 + 362, "margin 3 is the widest");
    WevConfig_FreeContents(&cfg);

    /* An unknown opcode stops the decode and reports where — and clears the
     * id, so WevConfigTable_Has reports the record absent instead of handing
     * out a half-decoded boat built from default dimensions. */
    {
        uint8_t bad[] = { 2, 1, 99, 0x12, 0x34, 0 };

        TEST_WEV_ASSERT(
            !WevConfig_Decode(&cfg, 8, bad, (int)sizeof(bad)), "unknown opcode fails the decode");
        TEST_WEV_ASSERT(cfg._consumed == 2, "consumed stops before the unknown opcode");
        TEST_WEV_ASSERT(cfg.id == -1, "a failed decode reads back as absent");
        WevConfig_FreeContents(&cfg);
    }

    /* Same for a record that runs off the end without its opcode-0 terminator. */
    {
        uint8_t unterminated[] = { 2, 1, 6, 0x02, 0x00 };

        TEST_WEV_ASSERT(
            !WevConfig_Decode(&cfg, 9, unterminated, (int)sizeof(unterminated)),
            "unterminated record fails the decode");
        TEST_WEV_ASSERT(cfg.id == -1, "unterminated record reads back as absent");
        WevConfig_FreeContents(&cfg);
    }

    printf("ok - WevConfig synthetic decode + corner bake\n");
}

static void
test_config_decode_cache(char const* cache_dir)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* files;
    int clean = 0;
    int pinned = 0;

    disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        fprintf(
            stderr,
            "\n*** SKIP: no dat2 cache at %s — the archive-72 WevConfig decode was NOT "
            "verified against real data. Run from src/ with ../cache.osrs239 present. ***\n\n",
            cache_dir);
        return;
    }
    /* Same identity step as app.c / seal_rig_scan: without it the disk answers
     * ABSENT for every logical table. */
    {
        struct RSCache profile =
            RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 239, 0u);
        RSCache_Dat2DiskSetProfile(disk, &profile);
    }

    archive = RSCache_Dat2DiskArchiveNewLoad(
        disk,
        RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_CONFIGS),
        RSCACHE_DAT2_CONFIG_KIND_WORLDENTITY);
    if( !archive )
    {
        fprintf(
            stderr,
            "\n*** SKIP: cache at %s has no config group 72 (pre-sailing cache?) — the "
            "WevConfig decode was NOT verified against real data. ***\n\n",
            cache_dir);
        RSCache_Dat2DiskFree(disk);
        return;
    }
    RSCache_Dat2DiskArchiveInitMetadata(disk, archive);
    files = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    TEST_WEV_ASSERT(files != NULL, "group 72 splits into files");
    TEST_WEV_ASSERT(archive->file_count == 14, "cache.osrs239 carries 14 world entities");

    for( int i = 0; i < files->file_count; i++ )
    {
        struct WevConfig cfg;
        int id = archive->file_ids ? archive->file_ids[i] : i;

        if( !files->files[i] || files->file_sizes[i] <= 0 )
            continue;
        TEST_WEV_ASSERT(
            WevConfig_Decode(
                &cfg, id, (uint8_t const*)files->files[i], files->file_sizes[i]),
            "every archive-72 record decodes clean (full consumption)");
        clean++;

        /* TORIRS_WEV_DUMP=1: the whole catalogue, one line per record — what
         * `::vesselspawn`'s defaults are chosen from. */
        if( getenv("TORIRS_WEV_DUMP") )
            printf(
                "wev %2d: name=%-24s plane=%d bounds=%dx%d off=%d,%d pivot=%d,%d "
                "minimap_sprite=%d anim=%d ops=[%s|%s|%s|%s|%s]\n",
                id,
                cfg.name ? cfg.name : "(none)",
                cfg.plane,
                cfg.bounds_w / 128,
                cfg.bounds_h / 128,
                cfg.bounds_off_x,
                cfg.bounds_off_z,
                cfg.pivot_x,
                cfg.pivot_z,
                cfg.minimap_sprite_id,
                cfg.anim_id,
                cfg.ops[0] ? cfg.ops[0] : "-",
                cfg.ops[1] ? cfg.ops[1] : "-",
                cfg.ops[2] ? cfg.ops[2] : "-",
                cfg.ops[3] ? cfg.ops[3] : "-",
                cfg.ops[4] ? cfg.ops[4] : "-");

        /* Pins hand-verified against the raw bytes (probe_archive72). */
        if( id == 4 )
        {
            TEST_WEV_ASSERT(cfg.plane == 0, "wev 4 plane");
            TEST_WEV_ASSERT(cfg.bounds_w == 512, "wev 4 is 4x4 tiles");
            TEST_WEV_ASSERT(cfg.bounds_h == 512, "wev 4 is 4x4 tiles");
            TEST_WEV_ASSERT(cfg.click_mode == 1, "wev 4 explicit click mode");
            pinned++;
        }
        else if( id == 5 )
        {
            TEST_WEV_ASSERT(cfg.name && strcmp(cfg.name, "Ship") == 0, "wev 5 name");
            TEST_WEV_ASSERT(cfg.flag14, "wev 5 flag14");
            TEST_WEV_ASSERT(cfg.plane == 1, "wev 5 plane");
            TEST_WEV_ASSERT(cfg.pivot_x == -64, "wev 5 pivot x (signed u16)");
            TEST_WEV_ASSERT(cfg.pivot_z == 512, "wev 5 pivot z");
            TEST_WEV_ASSERT(cfg.bounds_w == 384, "wev 5 'Ship' is 3 tiles wide");
            TEST_WEV_ASSERT(cfg.bounds_h == 1152, "wev 5 'Ship' is 9 tiles long");
            TEST_WEV_ASSERT(cfg.anim_id == 13428, "wev 5 anim");
            TEST_WEV_ASSERT(cfg.minimap_sprite_id == 7291, "wev 5 minimap sprite");
            pinned++;
        }
        else if( id == 9 )
        {
            TEST_WEV_ASSERT(cfg.name && strcmp(cfg.name, "The Zenith") == 0, "wev 9 name");
            TEST_WEV_ASSERT(cfg.ops[0] && strcmp(cfg.ops[0], "Board") == 0, "wev 9 Board op");
            TEST_WEV_ASSERT(cfg.op24 == 1, "wev 9 op24");
            TEST_WEV_ASSERT(cfg.minimap_sprite_id == 7292, "wev 9 minimap sprite");
            TEST_WEV_ASSERT(cfg.pivot_z == 192, "wev 9 pivot z");
            /* The one record with no box of its own: the Zenith's extent
             * arrives on the wire, not in archive 72. */
            TEST_WEV_ASSERT(cfg.bounds_w == 0, "wev 9 carries no footprint width");
            TEST_WEV_ASSERT(cfg.bounds_h == 0, "wev 9 carries no footprint height");
            pinned++;
        }
        else if( id == 13 )
        {
            TEST_WEV_ASSERT(
                cfg.name && strcmp(cfg.name, "The Bark of the Bight") == 0, "wev 13 name");
            TEST_WEV_ASSERT(
                cfg.bounds_off_z == -256, "wev 13 negative z offset (0xff00, signed)");
            TEST_WEV_ASSERT(cfg.bounds_w == 384, "wev 13 is 3 tiles wide");
            TEST_WEV_ASSERT(cfg.bounds_h == 1280, "wev 13 is 10 tiles long");
            TEST_WEV_ASSERT(cfg.ops[1] && strcmp(cfg.ops[1], "Attack") == 0, "wev 13 Attack op");
            TEST_WEV_ASSERT(cfg.category == 2439, "wev 13 category");
            TEST_WEV_ASSERT(cfg.minimap_sprite_id == 7290, "wev 13 minimap sprite");
            pinned++;
        }
        WevConfig_FreeContents(&cfg);
    }
    TEST_WEV_ASSERT(clean == 14, "all 14 records decoded");
    TEST_WEV_ASSERT(pinned == 4, "all 4 pinned records were present");

    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
    RSCache_Dat2DiskFree(disk);
    printf("ok - archive-72 WevConfig decode against %s (14 records, 4 pinned)\n", cache_dir);
}

/**
 * The pseudo-loc footprint the painter takes its extent from. The property that
 * matters is that it is a function of HEADING, not a constant: a hull pinned to
 * a fixed extent under-covers at some angles and scenery beside it then sorts
 * in front.
 */
static void
test_footprint_tiles(void)
{
    struct WevConfig cfg;
    struct Wev wev;
    /* bounds 512 x 256, offsets 0; margin[0] = 0 => half-extents 256 x 128. */
    uint8_t rec[] = {
        2, 0,             /* plane */
        8, 0x02, 0x00,    /* bounds_w = 512 */
        9, 0x01, 0x00,    /* bounds_h = 256 */
        0,
    };
    int mx;
    int mz;
    int sx;
    int sz;

    WevConfig_Init(&cfg, -1);
    TEST_WEV_ASSERT(
        WevConfig_Decode(&cfg, 3, rec, (int)sizeof(rec)), "footprint fixture decodes");

    memset(&wev, 0, sizeof(wev));
    wev.config = &cfg;

    /* Unrotated: x spans [-256,256] -> tiles -2..2, z spans [-128,128] -> -1..1. */
    wev.angle = 0;
    Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
    TEST_WEV_ASSERT(mx == -2 && sx == 5, "heading 0: 5 tiles across the long axis");
    TEST_WEV_ASSERT(mz == -1 && sz == 3, "heading 0: 3 tiles across the short axis");

    /* 90 degrees (angle 512, bucket 4) swaps them. A fixed footprint cannot be
     * right at both headings, which is the whole point of recomputing it. */
    wev.angle = 512;
    Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
    TEST_WEV_ASSERT(sx == 3 && sz == 5, "heading 90: the axes swap");

    /* Off-axis is strictly wider than either: the diagonal reaches further. */
    {
        int dx;
        int dz;

        wev.angle = 256;
        Wev_FootprintTiles(&wev, 0, &mx, &mz, &dx, &dz);
        TEST_WEV_ASSERT(dx > 5, "heading 45 is wider in x than either axis-aligned pose");
        TEST_WEV_ASSERT(dz > 5, "heading 45 is wider in z than either axis-aligned pose");
    }

    /* Every heading keeps the entity's own tile inside the box - the painter
     * descends on the tile the boat is standing on. */
    for( int a = 0; a < 2048; a += 64 )
    {
        wev.angle = a;
        Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
        TEST_WEV_ASSERT(mx <= 0 && 0 < mx + sx, "the entity tile is inside the box in x");
        TEST_WEV_ASSERT(mz <= 0 && 0 < mz + sz, "the entity tile is inside the box in z");
    }

    /* Translating by whole tiles shifts the box and leaves its extent alone. */
    wev.angle = 0;
    wev.x = 128 * 5;
    wev.z = 128 * 2;
    Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
    TEST_WEV_ASSERT(mx == -2 + 5 && sx == 5, "a whole-tile move shifts x, not the extent");
    TEST_WEV_ASSERT(mz == -1 + 2 && sz == 3, "a whole-tile move shifts z, not the extent");

    /* Negative absolute coordinates floor. >>7 gives -7 here; a /128 would
     * truncate to -6 and mis-seed the box by a whole tile. */
    wev.x = -128 * 3;
    wev.z = 0;
    Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
    TEST_WEV_ASSERT(mx == -5 && sx == 5, "a negative origin floors instead of truncating");

    /* Every heading, on and off the 16 baked buckets, actually COVERS the
     * rotated hull. This is the property the painter needs: the pseudo-loc's
     * rectangle has to contain the geometry the descent draws, or the parent's
     * own tiles sort in front of it. Bucket-rounding used to be hidden by the
     * 256-unit inflation; with margin 0 being the true box it is not, so the
     * footprint is taken at the exact angle and this checks it. */
    {
        wev.x = 0;
        wev.z = 0;
        for( int a = 0; a < 2048; a += 7 )
        {
            double theta = (double)a * (2.0 * M_PI / 2048.0);
            double sn = sin(theta);
            double cs = cos(theta);
            /* half-extents of the fixture's 512x256 box */
            double hx = 256.0;
            double hz = 128.0;
            double bx[4] = { -hx, hx, hx, -hx };
            double bz[4] = { -hz, -hz, hz, hz };

            wev.angle = a;
            Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
            for( int k = 0; k < 4; k++ )
            {
                int rx = (int)lround(bx[k] * cs - bz[k] * sn);
                int rz = (int)lround(bx[k] * sn + bz[k] * cs);

                TEST_WEV_ASSERT(
                    (rx >> 7) >= mx && (rx >> 7) < mx + sx,
                    "every heading covers the rotated hull in x");
                TEST_WEV_ASSERT(
                    (rz >> 7) >= mz && (rz >> 7) < mz + sz,
                    "every heading covers the rotated hull in z");
            }
        }
        /* The 16 buckets themselves, spelled out: a boat parked on a heading
         * is the common case and none of them may under-cover. */
        for( int b = 0; b < WEV_ORIENTATIONS; b++ )
        {
            wev.angle = b * 128;
            Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
            TEST_WEV_ASSERT(sx >= 3 && sz >= 3, "each of the 16 buckets spans the hull");
            /* Four of the sixteen are axis-aligned -- b 0/4/8/12, i.e. every
             * 90 degrees -- and only those reproduce the unrotated 5+3. b 2 is
             * 45 degrees, not an axis, and legitimately costs 6+6. */
            TEST_WEV_ASSERT(
                (b & 3) == 0 ? (sx + sz == 8) : (sx + sz >= 8),
                "the four axis buckets give 5+3; off-axis is never smaller");
        }
    }

    /* A wider margin never shrinks the box. */
    {
        int wide_sx;
        int wide_sz;

        wev.x = 0;
        wev.angle = 0;
        Wev_FootprintTiles(&wev, 0, &mx, &mz, &sx, &sz);
        Wev_FootprintTiles(&wev, WEV_FOOTPRINT_MARGINS - 1, &mx, &mz, &wide_sx, &wide_sz);
        TEST_WEV_ASSERT(wide_sx >= sx && wide_sz >= sz, "a wider margin never shrinks the box");
    }

    WevConfig_FreeContents(&cfg);
    printf("ok - rotated footprint tiles (heading, floor, margin ordering)\n");
}

/* ------------------------------------------------------------------ */
/* Wev_DeckBoxInParent: the one constructor for the deck transform       */
/* ------------------------------------------------------------------ */

/*
 * The box is five numbers, and every one of them used to be computed in three
 * places: here, at the deck camera, and at the frame emitter's descent
 * transform. Nothing catches a disagreement between them -- an actor that is
 * one deck-rectangle away from where the camera is pointed is a boat that
 * looks empty, and a camera that is one base-tile off is a deck that looks
 * like open water.
 *
 * So the cases are the terms, one at a time: the base-tile subtraction that
 * takes an absolute wire position into the parent's scene-local space, the
 * recenter that puts the authored deck's rotation centre over the hull, and
 * the fact that both of those are per-axis and signed.
 *
 * The round trip is the property that matters: a point put into deck space and
 * brought back must land where it started, because that is the invariant the
 * three call sites were separately relying on.
 */
static void
test_deck_box_in_parent(void)
{
    struct WevConfig cfg;
    struct Wev wev;
    struct WevDeckBox box;
    int deck_x;
    int deck_z;
    int back_x;
    int back_z;

    /* The trig tables are built at runtime and read zero until they are. An
     * uninitialised table collapses every rotation onto the origin, which
     * looks like a transform that works at angle 0 and loses the deck at every
     * other heading. */
    ToriDraw_InitMath();
    TEST_WEV_ASSERT(ToriDraw_Cos(0) == 65536, "the trig tables are not 16.16");
    TEST_WEV_ASSERT(ToriDraw_Cos(512) == 0, "512 is not a quarter turn");

    WevConfig_Init(&cfg, 7);
    cfg.pivot_x = 0;
    cfg.pivot_z = 0;

    memset(&wev, 0, sizeof(wev));
    wev.config = &cfg;
    wev.x = 6400; /* absolute root fine: tile 50 */
    wev.z = 7680; /* tile 60 */
    wev.angle = 0;

    /* The parent's base tile comes off the box, not off the caller: a hull at
     * absolute tile 50 in a world based at tile 40 is at scene-local tile 10.
     * Feeding the absolute value straight through is what puts every boat
     * outside the scene, where the out-of-scene guards flatten it away. */
    Wev_DeckBoxInParent(&wev, 8, 4, 40, 56, &box);
    TEST_WEV_ASSERT(box.pos_x == 6400 - (40 << 7), "deck box pos_x is not scene-local");
    TEST_WEV_ASSERT(box.pos_z == 7680 - (56 << 7), "deck box pos_z is not scene-local");
    TEST_WEV_ASSERT(box.pos_x == 1280 && box.pos_z == 512, "deck box position arithmetic");

    /* Recenter is half the deck rectangle in fine units (64 per half-tile),
     * negated, minus the config pivot. With no pivot it is exactly the centre
     * of the authored rectangle, per axis and independently. */
    TEST_WEV_ASSERT(box.recenter_x == -(8 * 64), "deck box recenter_x without a pivot");
    TEST_WEV_ASSERT(box.recenter_z == -(4 * 64), "deck box recenter_z without a pivot");
    TEST_WEV_ASSERT(box.size_x_tiles == 8 && box.size_z_tiles == 4, "deck box carries its size");
    TEST_WEV_ASSERT(box.angle == 0, "deck box angle");

    /* The pivot is SIGNED and shifts the centre, one axis at a time. The live
     * cache ships 0xffc0 = -64 on these, so a sign error here is not
     * hypothetical -- it moves the whole deck half a tile the wrong way. */
    cfg.pivot_x = -64;
    cfg.pivot_z = 128;
    Wev_DeckBoxInParent(&wev, 8, 4, 40, 56, &box);
    TEST_WEV_ASSERT(box.recenter_x == -(8 * 64) + 64, "a negative pivot_x is not subtracted");
    TEST_WEV_ASSERT(box.recenter_z == -(4 * 64) - 128, "a positive pivot_z is not subtracted");

    /* The two axes do not borrow each other's terms. A box built from a
     * rectangle that is square in neither size nor pivot catches a swap that
     * every symmetric fixture hides. */
    cfg.pivot_x = 0;
    cfg.pivot_z = 0;
    Wev_DeckBoxInParent(&wev, 8, 4, 40, 56, &box);
    TEST_WEV_ASSERT(box.recenter_x != box.recenter_z, "the deck box axes were swapped");

    /*
     * Unrotated, the box is exact and the whole transform is a subtraction, so
     * the numbers can be written out. Deck-local (0,0) is the rectangle's
     * CORNER, and its image in the parent is the hull's position plus the
     * recenter -- which is the hull's position shifted back by half the deck.
     * That is what "the deck hangs off the hull's centre" means arithmetically,
     * and getting the sign of it wrong parks every deck one rectangle away.
     */
    wev.angle = 0;
    Wev_DeckBoxInParent(&wev, 8, 4, 40, 56, &box);
    Wev_ParentFromDeck(&box, 0, 0, &back_x, &back_z);
    TEST_WEV_ASSERT(
        back_x == 1280 - 512 && back_z == 512 - 256, "the unrotated deck corner is misplaced");
    Wev_DeckFromParent(&box, back_x, back_z, &deck_x, &deck_z);
    TEST_WEV_ASSERT(deck_x == 0 && deck_z == 0, "the unrotated round trip is not exact");

    /* The hull's own position is the deck's centre, again exactly. */
    Wev_DeckFromParent(&box, box.pos_x, box.pos_z, &deck_x, &deck_z);
    TEST_WEV_ASSERT(
        deck_x == 8 * 64 && deck_z == 4 * 64, "the hull position is not the deck's centre");

    /*
     * Rotated, the round trip is a property rather than an identity: the
     * tables are 16.16 and sin(quarter turn) is 65535, not 65536, so the
     * forward and inverse rotations are not exact inverses. One fine unit is
     * 1/128 of a tile and nothing renders differently for it -- but the trip
     * has to stay bounded, because an unbounded one is a transform that is
     * wrong rather than rounded.
     */
    wev.angle = 512; /* a quarter turn */
    Wev_DeckBoxInParent(&wev, 8, 4, 40, 56, &box);
    Wev_ParentFromDeck(&box, 0, 0, &back_x, &back_z);
    Wev_DeckFromParent(&box, back_x, back_z, &deck_x, &deck_z);
    TEST_WEV_ASSERT(
        deck_x >= -2 && deck_x <= 2 && deck_z >= -2 && deck_z <= 2,
        "the quarter-turn round trip did not land back on the deck corner");

    /* A point on the deck, not at its corner: the same trip, so the box is not
     * accidentally only correct at the origin. */
    Wev_ParentFromDeck(&box, 300, 100, &back_x, &back_z);
    Wev_DeckFromParent(&box, back_x, back_z, &deck_x, &deck_z);
    TEST_WEV_ASSERT(
        deck_x >= 298 && deck_x <= 302 && deck_z >= 98 && deck_z <= 102,
        "the quarter-turn round trip off the corner");

    /* A quarter turn swings the deck's +x axis onto the parent's -z axis --
     * the check the tolerances above cannot make, because it is the difference
     * between a rotation and no rotation at all. The deck's centre stays on
     * the hull whatever the heading, which is what makes it the centre. */
    Wev_ParentFromDeck(&box, 8 * 64, 4 * 64, &back_x, &back_z);
    TEST_WEV_ASSERT(
        back_x == box.pos_x && back_z == box.pos_z,
        "the deck centre does not sit on the hull at a quarter turn");
    Wev_ParentFromDeck(&box, 8 * 64 + 256, 4 * 64, &back_x, &back_z);
    TEST_WEV_ASSERT(
        back_z <= box.pos_z - 255 && back_x >= box.pos_x - 2 && back_x <= box.pos_x + 2,
        "a quarter turn did not swing the deck's +x onto the parent's -z");

    /* And membership reads off the same box: the rectangle is [0, size*128)
     * per axis, so the far edge belongs to whatever is out there instead. */
    TEST_WEV_ASSERT(Wev_DeckContainsDeckPoint(&box, 0, 0), "deck corner is aboard");
    TEST_WEV_ASSERT(
        Wev_DeckContainsDeckPoint(&box, 8 * 128 - 1, 4 * 128 - 1), "deck far corner is aboard");
    TEST_WEV_ASSERT(
        !Wev_DeckContainsDeckPoint(&box, 8 * 128, 0), "the x edge is not aboard");
    TEST_WEV_ASSERT(
        !Wev_DeckContainsDeckPoint(&box, 0, 4 * 128), "the z edge is not aboard");

    printf("ok: Wev_DeckBoxInParent\n");
}

/* ------------------------------------------------------------------ */
/* WorldviewRegistry_HomeViewForAbsTile: whose deck is this tile on?     */
/* ------------------------------------------------------------------ */

/*
 * Every spawned view reserves a rectangle of off-map map square, and a wire
 * coordinate landing in one of them names a spot on that view's deck. Get this
 * wrong in the permissive direction and an actor standing on the open map is
 * routed into a boat's world, where it is drawn inside a hull somewhere else
 * entirely; get it wrong in the strict direction and every actor aboard is
 * left standing in the water the boat is sailing over.
 *
 * The registry is filled in directly here rather than through Register: the
 * rectangle test is what is under test, and the registration path needs a
 * World and a WorldBuilder that have nothing to do with it.
 */
static void
test_home_view_for_abs_tile(void)
{
    struct WorldviewRegistry reg;
    int local_x;
    int local_z;
    int id;

    WorldviewRegistry_Init(&reg);

    /* An unclaimed tile is the root's, and the root's local coordinates ARE
     * the absolute ones: its rectangle is whatever no sub-view took. */
    local_x = local_z = -1;
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 3200, 3200, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "an unclaimed tile is not the root's");
    TEST_WEV_ASSERT(local_x == 3200 && local_z == 3200, "the root does not pass tiles through");

    /* View 3 reserves an 8x16 rectangle out in the staging region. */
    reg.views[3].id = 3;
    reg.views[3].live = true;
    reg.views[3].base_x = 2000;
    reg.views[3].base_z = 5000;
    reg.views[3].size_x_tiles = 8;
    reg.views[3].size_z_tiles = 16;

    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 5000, &local_x, &local_z);
    TEST_WEV_ASSERT(id == 3, "the rectangle's own corner is not in it");
    TEST_WEV_ASSERT(local_x == 0 && local_z == 0, "the corner is not deck-local 0,0");

    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2007, 5015, &local_x, &local_z);
    TEST_WEV_ASSERT(id == 3, "the rectangle's last tile is not in it");
    TEST_WEV_ASSERT(local_x == 7 && local_z == 15, "the last tile's local coordinates");

    /* Half-open on both axes, and the two axes are read independently -- an
     * 8x16 rectangle catches a size swap that a square one cannot. */
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2008, 5000, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "one tile past the x edge is still aboard");
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 5016, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "one tile past the z edge is still aboard");
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 1999, 5000, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "one tile before the x edge is aboard");
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 4999, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "one tile before the z edge is aboard");
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 5008, &local_x, &local_z);
    TEST_WEV_ASSERT(id == 3, "the rectangle is being read as square");

    /* A view that is live but has never been rebuilt still sits at base 0,0
     * with a size of zero. Both of those have to be refused: the first would
     * claim the corner of the world map, and the second would claim a
     * rectangle with nothing in it. */
    reg.views[5].id = 5;
    reg.views[5].live = true;
    reg.views[5].base_x = 0;
    reg.views[5].base_z = 0;
    reg.views[5].size_x_tiles = 8;
    reg.views[5].size_z_tiles = 8;
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 0, 0, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "an unrebuilt view claimed the map origin");

    /* A view with a rectangle of no width claims nothing, and there is no
     * test for that: the half-open bounds are already empty at size 0. Both
     * axes get the case, because each is only ever read on its own. */
    reg.views[5].base_x = 2000;
    reg.views[5].base_z = 6000;
    reg.views[5].size_x_tiles = 0;
    reg.views[5].size_z_tiles = 8;
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 6000, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "a zero-width view claimed a tile");

    reg.views[5].size_x_tiles = 8;
    reg.views[5].size_z_tiles = 0;
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 6000, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "a zero-height view claimed a tile");

    /* A dead slot claims nothing, whatever its stale rectangle says. */
    reg.views[3].live = false;
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2000, 5000, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "a released view still claimed its rectangle");
    TEST_WEV_ASSERT(
        local_x == 2000 && local_z == 5000, "the root fallback did not pass the tile through");

    /* The root slot itself is never a candidate: it is the fallback. Even
     * given a rectangle it has no business having, it must not be returned by
     * the scan -- the root is the answer only when nothing else matched. */
    reg.views[WORLDVIEW_ROOT].id = WORLDVIEW_ROOT;
    reg.views[WORLDVIEW_ROOT].live = true;
    reg.views[WORLDVIEW_ROOT].base_x = 2000;
    reg.views[WORLDVIEW_ROOT].base_z = 5000;
    reg.views[WORLDVIEW_ROOT].size_x_tiles = 8;
    reg.views[WORLDVIEW_ROOT].size_z_tiles = 16;
    id = WorldviewRegistry_HomeViewForAbsTile(&reg, 2004, 5004, &local_x, &local_z);
    TEST_WEV_ASSERT(id == WORLDVIEW_ROOT, "the root is not the fallback");
    TEST_WEV_ASSERT(
        local_x == 2004 && local_z == 5004,
        "the root matched its own rectangle instead of passing the tile through");

    printf("ok: WorldviewRegistry_HomeViewForAbsTile\n");
}

/*
 * The packet cursor SET_ACTIVE_WORLD moves: the root after Init; a
 * SetActiveWorld records the level clamped, beside the cursor and on the view;
 * a bare SetActive leaves the level; a reset puts both back. The view's own
 * level outlives the reset.
 */
static void
test_active_world_cursor(void)
{
    struct WorldviewRegistry reg;

    WorldviewRegistry_Init(&reg);
    TEST_WEV_ASSERT(WorldviewRegistry_Active(&reg) == WORLDVIEW_ROOT, "a fresh cursor is not the root");
    TEST_WEV_ASSERT(WorldviewRegistry_ActiveLevel(&reg) == 0, "a fresh level is not 0");

    reg.views[5].live = true;
    WorldviewRegistry_SetActiveWorld(&reg, 5, 7);
    TEST_WEV_ASSERT(WorldviewRegistry_Active(&reg) == 5, "the cursor did not move");
    TEST_WEV_ASSERT(WorldviewRegistry_ActiveLevel(&reg) == 3, "a level past 3 was not clamped");
    TEST_WEV_ASSERT(reg.views[5].level == 3, "the view did not take the level");
    WorldviewRegistry_SetActiveWorld(&reg, 5, -2);
    TEST_WEV_ASSERT(WorldviewRegistry_ActiveLevel(&reg) == 0, "a negative level was not clamped");
    WorldviewRegistry_SetActiveWorld(&reg, 5, 1);

    WorldviewRegistry_SetActive(&reg, WORLDVIEW_ROOT);
    TEST_WEV_ASSERT(WorldviewRegistry_Active(&reg) == WORLDVIEW_ROOT, "SetActive did not move the cursor");
    TEST_WEV_ASSERT(WorldviewRegistry_ActiveLevel(&reg) == 1, "SetActive changed the level");
    WorldviewRegistry_SetActive(&reg, 5);

    WorldviewRegistry_ResetActive(&reg);
    TEST_WEV_ASSERT(WorldviewRegistry_Active(&reg) == WORLDVIEW_ROOT, "the reset left the cursor off the root");
    TEST_WEV_ASSERT(WorldviewRegistry_ActiveLevel(&reg) == 0, "the reset left the level");
    TEST_WEV_ASSERT(reg.views[5].level == 1, "the reset cleared the view's own level");
    printf("ok: WorldviewRegistry active cursor\n");
}

int
main(int argc, char** argv)
{
    char const* cache_dir = argc > 1 ? argv[1] : "../cache.osrs239";

    test_parse_deltas();
    test_parse_spawn_trailer();
    test_interpolator();
    test_frame_driver();
    test_config_decode_synthetic();
    test_footprint_tiles();
    test_deck_box_in_parent();
    test_home_view_for_abs_tile();
    test_active_world_cursor();
    test_config_decode_cache(cache_dir);

    printf("wev_test: all passed\n");
    return 0;
}
