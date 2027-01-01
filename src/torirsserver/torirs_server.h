#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_H

/** Player `hpbar_open`: the panel exists but has not been fed yet / is live
 *  (torirs_server_hpbar.c; mounted with the gameframe, torirs_server_encode.c). */
#define TORIRSSERVER_HPBAR_OPENING 1
#define TORIRSSERVER_HPBAR_LIVE 2


struct RSCache_ServerPack;

/*
 * OSRS rev-230 game server: shared state, and the seam between its files.
 *
 * NOT a mock any more, whatever the filenames say. It is the server this
 * project runs, and the `ToriRSServer_` prefix is a misnomer twice over — it also
 * reads a rev-239 cache while speaking the rev-230 wire. Renaming is on the
 * roadmap (docs/archive/2026-07/osrs230_mockserver.md §6.1) and has not happened yet.
 *
 *   torirs_server_main.c       the listening socket and the 600 ms tick loop
 *   torirs_server_transport.c  where bytes come from — a socket, or an in-process queue
 *   torirs_server_ws.c         the socket byte stream: raw TCP or WebSocket, sniffed
 *   torirs_server_session.c    login handshake + ISAAC + inbound framing, as a state machine
 *   torirs_server_embed.c      the server hosted inside another process, no socket at all
 *   torirs_server_save.c       player persistence, one ini per player
 *   torirs_server_boot.c       the loader order, which is load-bearing
 *   torirs_server_world.c      game state — movement, NPCs, containers, interactions
 *   torirs_server_encode.c     every server->client packet
 *   torirs_server_scripts.c    the ServerScript host seam (166 of 396 opcodes)
 *   torirs_server_content.c    the LostCity content tree: packs, configs, map spawns
 *   torirs_server_objinfo.c    obj metadata (name / wearpos / stackable) from the cache
 *   torirs_server_friends.c    friend / ignore / private-chat state, keyed by name
 *
 * ── How the three structures relate ──────────────────────────────────
 *
 *   ToriRSServer   the WORLD. npcs, ground objs, scene, tick, scripts, and a
 *                   pool of players. One per process today.
 *   ToriRSServerPlayer   a PLAYER. Its own inventory, stats, varps, interaction —
 *                   plus `world`, `session` and `pid`, so it is addressable on
 *                   its own. This is the struct that gets saved.
 *   ToriRSServerSession  a CONNECTION. Transport, both ISAAC ciphers, the login
 *                   state machine, the inbound frame reader. No game state.
 *
 * These were one struct until the split. The session hangs off the player
 * rather than the world — a packet is addressed to a player, and with more than
 * one, "send the inventory" has to know whose.
 *
 * ── `srv->active_player` is not "the player" ──────────────────────────
 *
 * It is **whose turn it is**: the player the phase currently running, or the
 * packet currently being decoded, or the script currently executing is acting
 * on. The per-player phases set it as they iterate the pool
 * (`ToriRSServer_WorldSetActive`), the session sets it before dispatching a packet,
 * and it is meaningless outside those. A subsystem that reads it is asking "who
 * am I doing this for", which is the right question; a subsystem that reads it
 * to mean "the player in this world" is a bug, and the field is named the way it
 * is so that reads like one. It was called `player` while the pool held one, and
 * every such read looked correct.
 *
 * The reference keeps the same thing on its script state (`activePlayer`); what
 * is different here is that the engine paths read it off the world rather than
 * being handed a player, which is the residue of the single-player era and is
 * removed one subsystem at a time by giving the function a `ToriRSServerPlayer*`.
 *
 * What is genuinely per-player now: the entity streams (PLAYER_INFO tracks
 * other players, NPC_INFO tracks npcs per player), the scene rebuild flag, the
 * ground-obj "already told them" set, and every encoder. What is still shared:
 * the *scene origin* — one 104x104 build area for the whole world, so players
 * further apart than it can cover would fight over it (`ToriRSServer_SceneBuild` is
 * a singleton). See docs/archive/2026-07/osrs230_mockserver.md §6.1 step 3: zones are what
 * removes that.
 *
 * ── Authority ────────────────────────────────────────────────────────
 *
 * The server is authoritative in the way a real one is: the client asks to
 * walk, to wear, to swap two inventory slots, and nothing moves until a packet
 * comes back saying it did. That exercises the client's server-driven paths
 * rather than its local-prediction ones.
 *
 * Wire encoding lives entirely in torirs_server_encode.c and goes through
 * rsprot's buffer (3rd/rsprot/src/rsprot_buf.h). See docs/archive/2026-07/osrs230_mockserver.md for the protocol notes, the
 * transport seam (§3.13b), the interaction model (§3.13c), the dispatch tables
 * and opcode gap report (§3.13d), and the roadmap (§6.1).
 */

/*
 * The cache this server reads, and the profile revision every decoder is opened
 * with. The content tree in OSRS-Content/osrs-content is an unpack of exactly
 * this cache — its `meta.ini` says so — and the ids in its pack files are that
 * cache's. Pointing one at a different cache than the other silently spawns the
 * wrong npc rather than failing.
 *
 * The server still speaks the rev-230 protocol: what moved to 239 is the content,
 * not the wire.
 */
#define TORIRSSERVER_CACHE_REVISION 243

#include <stdint.h>

struct RSCache;
/*
 * The cache revision this run reads: TORIRSSERVER_CACHE_REVISION above unless
 * the boot config says otherwise (`TORIRSSERVER_CACHE_REVISION=1` beside
 * `TORIRSSERVER_CACHE=cache.osrs1`). Every decoder opens the cache with
 * ToriRSServer_CacheProfile -- the identity (oldschool, dat2, revision)
 * resolved by rscache's revision registry, so it carries its revision table
 * (`rev`) and every layout that table names. Asserts that the registry lists
 * the revision: a server pinned to a revision with no table cannot decode.
 * Defined in torirs_server_scene.c, which every binary that decodes the cache
 * links (the pack tools included; torirs_server_content.c is not linked by
 * the scene-only collision tests).
 */
void
ToriRSServer_SetCacheRevision(int revision);
int
ToriRSServer_CacheRevision(void);
struct RSCache
ToriRSServer_CacheProfile(void);
/*
 * The revision the SERVER PACK's client records were encoded under -- the
 * content tree's `meta.ini` [cache] revision, which cachepack encodes with --
 * and its profile. It equals the cache revision unless the served cache is
 * another revision than the tree's (TORIRSSERVER_CACHE=cache.osrs1 over a tree
 * unpacked from 243): then the cache is decoded with ToriRSServer_CacheProfile
 * and every server-pack record with ToriRSServer_PackProfile, never one with
 * the other's codec. 0 = follow the cache revision.
 */
void
ToriRSServer_SetPackRevision(int revision);
struct RSCache
ToriRSServer_PackProfile(void);
/*
 * Pick the cache revision by name: a revision derived from the cache
 * revision's own (osrs243_<set>, the wide ids the server cache's stamp records;
 * docs/PACK_REVCONFIG.md, "Wide ids on the client"). Both profiles above then
 * decode with its tables, as they would with any revision's; its wide set is
 * the profile's (RSCache_ProfileWide), and the wire the boot serves is the
 * one of the same name (ToriRSServer_BootWire).
 */
void
ToriRSServer_SetCacheRevisionName(const char* name);
/*
 * The pristine cache, deliberately: the world reads the same directory JS5
 * serves. Every server-authored value reaches the runtime through the content
 * tree's text and the server band — nothing server-side needs a bake — and
 * booting from one is how the world drifted from its own tree (a stale
 * cache.osrs239.baked carried old params and door counts: 32 selftest failures
 * against it vs 23 against pristine + tree, measured 2026-08-06). When
 * client-visible content matters, point BOTH the world and JS5 at the baked
 * cache; run-osrs239.sh makes that one knob ($CACHE).
 */
#define TORIRSSERVER_CACHE_DIR_DEFAULT "cache.osrs243"

#include "torirs_server_bank.h"
#include "torirs_server_varps.h"
#include "torirs_server_idslot.h"
#include "torirs_server_save_kept.h"
#include "torirs_server_interface_state.h"
#include "torirs_server_poh.h"
#include "torirs_server_report.h"
#include "torirs_server_session_key.h"
#include "torirs_server_wire.h"
#include "torirsserver/wire/core/wire_runclientscript.h"
#include "streams/player_info_write.h"
#include "torirs_server_vessel.h"
#include "torirs_server_zone.h"

#include "world/map/collision_map.h"
#include "net/chat_huffman.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

struct RSCache_Dat2Disk;

struct ToriRSServerConn;
struct ToriRSServerSession;
struct ToriRSServerSceneWindow;

/* ------------------------------------------------------------------ */
/* Coordinates                                                         */
/* ------------------------------------------------------------------ */

/*
 * RuneScript packs a coord into one int as
 * (level << 28) | ((mx * 64 + lx) << 14) | (mz * 64 + lz).
 *
 * The compiler emits coord literals this way (`ssc_lex.c`) and the host has to
 * read them the same way, so this is a wire agreement between two halves of
 * this repo rather than a convenience.
 *
 * It is stated here because it was already stated in five places —
 * torirs_server_scripts.c's four file-local statics, torirs_server_db.c, torirs_server_worldmap.c,
 * torirs_server_world.c and ssc_lex.c — and a per-domain opcode file that needs a
 * coord had no way to reach any of them. Adding a sixth private copy is the
 * drift this repo has paid for before, so the shared form lives in the header
 * the domain files already include. **The statics in torirs_server_scripts.c should
 * be deleted in favour of these**; that is a pure deletion and it needs the
 * one-time torirs_server_scripts.c exception this lane does not hold.
 */
static inline int32_t
ToriRSServer_CoordPack(int level, int x, int z)
{
    return (int32_t)(((uint32_t)level << 28) | ((uint32_t)x << 14) | (uint32_t)z);
}

static inline int
ToriRSServer_CoordLevel(int32_t coord)
{
    return (int)(((uint32_t)coord >> 28) & 0x3);
}

static inline int
ToriRSServer_CoordX(int32_t coord)
{
    return (int)(((uint32_t)coord >> 14) & 0x3fff);
}

static inline int
ToriRSServer_CoordZ(int32_t coord)
{
    return (int)((uint32_t)coord & 0x3fff);
}

/**
 * LostCity CoordGrid.fine(pos, size) — half-tile face point for FACE_COORD.
 * A 1×1 tile at `pos` centres at `2*pos+1`; a WxL loc centres at `2*pos+W`.
 */
static inline int
ToriRSServer_CoordFine(int pos, int size)
{
    return pos * 2 + size;
}

/* ------------------------------------------------------------------ */
/* Limits                                                              */
/* ------------------------------------------------------------------ */

#include "torirs_server_cap.h"

enum
{
    /*
     * Npcs this world can hold, and — separately — npcs one client can be
     * tracking.
     *
     * These were one number, 256, annotated "the tracked count is an 8-bit
     * field on the wire, so this must stay under 256". The annotation is true
     * about the *tracked* count and says nothing about the world. In OSRS239
     * v5, NPC_INFO's 16-bit index is local to one player's client and names a
     * nearby instance; it is neither a cache type id nor a world-roster id.
     * (The classic stream's equivalent index is 14 bits.)
     *
     * The mock currently reuses its world-pool slot as the client's local-slot
     * number because TORIRSSERVER_NPC_MAX is only 4096. That is an implementation
     * convenience, not protocol identity; a larger pool would add a per-player
     * slot map rather than constrain cache NPC ids.
     *
     * So: TORIRSSERVER_NPC_MAX is a memory decision (336 bytes per npc, statically
     * allocated in the world), TORIRSSERVER_TRACKED_NPC_MAX is the wire's.
     *
     * What made the world cap load-bearing was the encoder scanning every slot
     * in the world for every client every tick; NPC_INFO asks the ZoneMap for
     * the npcs within 15 tiles now (ToriRSServer_ZoneNpcsNear), so the two numbers
     * are free to be different sizes.
     *
     * 4096 is sized against TORIRSSERVER_STATIC_SPAWN_OUT below, not against the
     * roster: the world roster is 23,139 spawns (docs/archive/2026-08/ITEM_AND_NPCS.md) and
     * what has to fit is the densest *window*, 2,250 spawns (Varrock, near
     * 3392,3328). The rest is headroom for everything content npc_adds.
     *
     * **This is a memory decision and not a wire one**, and an earlier version
     * of this comment had that wrong:
     *
     *   classic (230)  14-bit client-local instance index
     *   v5 (239)       16-bit client-local index; 14-bit initial type, with a
     *                   same-packet mask-0x1 unsigned-16-bit replacement for
     *                   a type above 0x3fff
     *
     * The slot namespace belongs to each client, not to the cache and not to
     * the world roster. What a *client* is told comes out of that client's
     * `ToriRSServerPlayerArea`, and a 7x7 zone window cannot hold more npcs than the
     * stream's own TORIRSSERVER_TRACKED_NPC_MAX.
     */
    TORIRSSERVER_NPC_MAX = 4096,
    /* Spawn keys `npc_seed_lives` remembers. A full probe window recycles its
     * home entry, so a key that ages out seeds as a first life again: a
     * repeated stream, never a crash. */
    TORIRSSERVER_NPC_SEED_LIVES = 1024,
    TORIRSSERVER_TRACKED_NPC_MAX = 255,
    /** Other players one client tracks in the legacy PLAYER_INFO list: its
     *  count is an 8-bit field, so this is the wire's ceiling. */
    TORIRSSERVER_TRACKED_PLAYER_MAX = 255,

    /*
     * How many distinct npc names one client can have outstanding.
     *
     * A client never holds more than TORIRSSERVER_TRACKED_NPC_MAX npcs, so 255 names
     * would do. The headroom is for the one case that would otherwise bite: a
     * name released this tick and handed to a different npc in the same packet.
     * With 1024 and rotating allocation that cannot happen in any realistic
     * churn, and the cost is 2KB per client.
     *
     * It must also fit the wire's index field, which is 16 bits on v5 and 14 on
     * classic — see the static assertion in torirs_server_encode.c.
     */
    TORIRSSERVER_CLIENT_NPC_SLOTS = 1024,

    /*
     * How much of the world roster is standing up at any moment.
     *
     * The content tree states where every npc in OldSchool lives — 23,139 of
     * them. Creating all of them was what the roster loop used to do, and it
     * worked while the roster was Lumbridge's 63. It cannot scale as an eager
     * in-memory strategy, but the wire is not the reason: the client-local
     * instance index (16 bits on OSRS239 v5, 14 on classic) is not the world or
     * cache namespace.
     *
     * So the roster is a statement about the world and the pool is a window on
     * to it. A spawn is realised when its home tile comes within
     * TORIRSSERVER_STATIC_SPAWN_IN of the scene centre and retired when it passes
     * TORIRSSERVER_STATIC_SPAWN_OUT; the gap between them is hysteresis, and it is
     * the whole reason there are two numbers. With one, a player pacing across
     * the boundary would create and destroy the same npcs every rebuild, and
     * each cycle resets their hitpoints, their aggression and their `[ai_spawn]`.
     *
     * IN is well past what anyone can see. The client is told about npcs within
     * 15 tiles and the scene itself is TORIRSSERVER_SCENE_TILES (104), so at 160 an
     * npc has existed for a hundred tiles' walking before it can be looked at —
     * which is the property the old create-everything loop was defending, and
     * the reason it is stated as a distance rather than tuned down to the
     * visible radius.
     */
    TORIRSSERVER_STATIC_SPAWN_IN = 160,
    TORIRSSERVER_STATIC_SPAWN_OUT = 224,
    /* The client sends at most 25 waypoints per move request; the server stores
     * the same bound and walks greedily toward the current one (LostCity
     * PathingEntity.waypoints). Scratch buffers for a full expanded route —
     * NPC one-step routing, selftests — still use TORIRSSERVER_STEP_MAX. */
    TORIRSSERVER_WAYPOINT_MAX = 25,
    TORIRSSERVER_STEP_MAX = 256,
    TORIRSSERVER_INV_SLOTS = 28,
    TORIRSSERVER_WORN_SLOTS = 14,
    /*
     * The appearance array's own two sizes, which are NOT the worn ones.
     *
     * Twelve, not fourteen: ring and quiver are worn but never drawn, so the
     * wire's slot array stops at 11 (`APPEARANCE_SLOT_COUNT` in
     * net/rev/packets/pkt_player_appearance.h, which this must agree with and
     * cannot include -- torirsserver.h is read by translation units that have
     * no net headers). Five is the design recolour count.
     */
    TORIRSSERVER_APPEARANCE_SLOTS = 12,
    TORIRSSERVER_APPEARANCE_COLOURS = 5,

    /*
     * Rows in a container registry table — see torirs_server_container.h.
     *
     * A storage ceiling, not a container count: the cache names 1026 invs and
     * every one of them is registrable, so this bounds how many a single player
     * (or the world) can hold *at once*. The reference has no equivalent because
     * `Player.invs` is a Map; a fixed table is what a fixed player struct can
     * carry, and overflowing it is reported rather than absorbed.
     *
     * Rows are never released and a save brings every non-empty one back, so an
     * account's count only grows. 16 was reached by a played account (14 saved
     * invs plus inv and worn, 2026-10-24): the Colosseum's
     * `inv_clear(colosseum_rewards_future)` found no free row and aborted
     * `colo_enter` after its state varps, leaving the player at the gate. A row
     * is metadata only (its items are allocated apart), and players are few.
     */
    TORIRSSERVER_CONTAINER_MAX = 128,
    /** Shared (world-scoped) rows are created on first use and never evicted
     *  (torirs_server_container.h's header comment), so this has to cover every
     *  distinct shop any player visits over one server lifetime, not just
     *  those open at once. 640 clears the wiki-catalogued shop roster
     *  (docs/SHOPS_PLAN.md §1.3: 593 distinct shops) with headroom for the
     *  handful of non-shop shared containers (party chest, GE offer slots). */
    TORIRSSERVER_WORLD_CONTAINER_MAX = 640,
    /*
     * Players this world can hold: TORIRSSERVER_PLAYER_CAP, above.
     *
     * The wire's own ceiling is 2047 (the 11-bit pid field), so this is a memory
     * decision rather than a protocol one. It stopped being an expensive one
     * when the per-player and per-npc state that scaled with it went sparse
     * (varps: torirs_server_varps.h; npc facts about players:
     * torirs_server_pidset.h). The pool is still statically sized, but a slot
     * nobody has used costs no resident memory.
     *
     * Raising it is not what made multiplayer work and lowering it is not what
     * would break it: the pool was already here at 1. What made it work is that
     * the streams became per-player — see `ToriRSServerPlayer.tracked_*` and
     * `ToriRSServer_SendPlayerInfo`.
     */
    TORIRSSERVER_PLAYER_MAX = TORIRSSERVER_PLAYER_CAP,

    /*
     * One player's client input waiting for the next tick's client-input
     * phase (`ToriRSServerPlayer.input_queue`). Two of the session's largest
     * reads with their record headers: the session stops decoding while a
     * whole read would not fit, so the bytes wait in the socket buffer, as
     * they do on a server that only reads its clients inside the tick.
     */
    TORIRSSERVER_INPUT_QUEUE_BYTES = 2 * 16384 + 64,

    /*
     * Credited ground drops one death may record for the collection log
     * (`ToriRSServer.loot_credit_drops`). A boss table with its tertiaries is
     * under twenty; overflowing this is a drop script gone wrong, and it is
     * asserted rather than truncated, because a truncated list is a log that
     * silently misses the rare at the end of it.
     */
    TORIRSSERVER_LOOT_CREDIT_DROP_MAX = 256,

    /** Kills whose source a player's loot tracker is remembered to have been told. */
    TORIRSSERVER_LOOT_EVENTS_TOLD = 8,

    /*
     * Container ids, interface ids and component uids are NOT here. They are
     * the cache's numbers, not this server's, so they come from the content
     * tree by name — see torirs_server_ids.h. What stays in this file is what sizes
     * an array or what the protocol means.
     */

    /* Scene is 104x104 tiles based at (zone - 6) * 8. Rebuild once the player
     * comes within 16 tiles of an edge, the same margin the reference uses. */
    TORIRSSERVER_SCENE_TILES = 104,
    TORIRSSERVER_REBUILD_MARGIN = 16,

    /*
     * How far NPC_INFO reaches — the radius the low-resolution adds use and the
     * range the high-resolution loop keeps at. The 6-bit delta on the v5 wire
     * could carry ±31, and using it would be wrong: an npc added at 20 tiles is
     * out of range on the very next tick, so it is removed, re-added, removed,
     * and never renders. The wire's capacity is not the view distance.
     *
     * It is measured to the npc's FOOTPRINT, not to its south-west origin —
     * `ToriRSServer_NpcViewDeltas`. The distinction is the whole difference
     * between a size-1 npc and a boss: TzKal-Zuk is 7x7 with his origin on his
     * west edge, so a corner measure removed him from the client 16 tiles east
     * of that origin while his nearest tile was 10 tiles away and his model
     * filled the screen. That looked like a painter bug for as long as nobody
     * checked whether the entity was still in the client's pool.
     *
     * Two bounds hold the reach in:
     *
     *   - The wire. The v5 add carries 6-bit signed deltas from the ORIGIN, so
     *     origins may reach 15 + (TORIRSSERVER_NPC_SIZE_MAX - 1) = 22 and 31 is the
     *     ceiling. The classic add carries 5 bits (-16..15) and cannot express
     *     even 16, so that encoder keeps the corner box — see there.
     *   - The scene. It used to be argued from this constant sitting one tile
     *     inside TORIRSSERVER_REBUILD_MARGIN; that argument is gone now that a
     *     footprint reaches past the margin, and it was never the real one.
     *     `window_holds` clips the client's zone window to the build area, so
     *     the candidate set cannot contain an npc the client has no scene for
     *     however far this reaches. The NPC_INFO selftest in
     *     torirs_server_world_selftest.c builds that edge rather than walking
     *     to it precisely because the margin coincidence used to hide the
     *     structural clip.
     */
    TORIRSSERVER_NPC_VIEW_TILES = 15,

    /*
     * ...AND HOW FAR IT GROWS WHEN THE ROOM IS EMPTY.
     *
     * 15 is the reference's RESTING radius, not a fixed one. OSRS' npc stream
     * carries a per-observer view distance that starts at 15 and expands a tile
     * per tick while the client is holding few npcs, snapping back to 15 the
     * moment it is holding many — cheap in a crowded city, and the reason a
     * boss at the far end of an otherwise empty room is drawn at all.
     *
     * Without it this server's radius was flat, and the failure is silent in a
     * way worth spelling out: an npc outside the radius is not merely undrawn,
     * it is not in the client's list, so a `npc_anim` played on the tick it
     * dies is written to nobody and CLEARED in phase 12. There is no retry. A
     * ToB Nylocas Matomenos walking from its spawn to the Maiden crosses 15
     * tiles from a player standing where that room is fought from, so half of
     * every wave died off-list — measured 7 of 14 death animations lost, and
     * from the player's side a crab that simply vanishes instead of dying.
     *
     * The ceiling is the wire's, not a preference: the v5 add writes 6-bit
     * signed deltas from the ORIGIN, so the furthest expressible origin is 31
     * and a footprint at `view` puts its origin at `view + TORIRSSERVER_NPC_SIZE_MAX
     * - 1`. 24 + 7 = 31 exactly.
     */
    TORIRSSERVER_NPC_VIEW_TILES_MAX = 24,

    /*
     * The crowd that stops the growth. The reference compares against its
     * preferred npc count and this list is 255 long, so a quarter of it is the
     * same shape of rule: below this the radius grows, at or above it the
     * radius returns to its resting 15 rather than decaying, because a client
     * that has just walked into a crowd wants the cheap radius THIS tick.
     */
    TORIRSSERVER_NPC_VIEW_CROWD = 64,

    /*
     * The biggest npc footprint the view test reaches out for, and a real
     * limit rather than a description: the zone pre-reject in `area_entities`
     * pads by it, so an npc bigger than this can be dropped from the candidate
     * set with its body in plain view. `ToriRSServer_WorldNpcSpawn` warns when
     * the cache hands it one, which is the only way that stays loud.
     *
     * 8 covers everything in the OSRS239 roster (Zuk is the largest at 7) with
     * a tile to spare, and 15 + (8 - 1) = 22 is inside both the v5 delta's ±31
     * and the zone window's guaranteed 24 tiles (TORIRSSERVER_ZONE_VIEW_RADIUS * 8).
     */
    TORIRSSERVER_NPC_SIZE_MAX = 8,

    /*
     * The same distance for players, and a separate constant because it is a
     * separate wire fact: a new-player record carries 5-bit signed deltas, so
     * it reaches -16..15 and 15 is the most that can be added without the
     * coordinate wrapping and putting the player on the wrong side of the
     * observer. The npc figure is a choice about churn; this one is arithmetic.
     */
    TORIRSSERVER_PLAYER_VIEW_TILES = 15,


    /*
     * Player variables the scripts can read and write.
     *
     * This used to be 256, which covered everything the mock's own content
     * wrote. The bank broke that: its settings are *varbits*, and a varbit is a
     * bit range inside whichever varplayer the cache happens to have put it in
     * — the nine tab counters alone live in varps 867, 1052, 1053, 1793 and
     * 3750, and the side panel's slot locks are varp 4611. None of those are
     * ids content picked; they are the client's, so the array has to reach
     * them. rev 230 has about 5,000 varps.
     */
    /* Sized off the cache, plus room for the server's own.
     *
     * This was 5000 and the cache's highest varp id is 5704, so every varp from
     * 5000 up was silently dropped: ToriRSServer_WorldSetVarp bounds-checks and
     * returns, so a write to one looked like it worked and transmitted nothing.
     *
     * The tail above the cache maximum is where `ids = server` varps land —
     * content's own state, like the %com_* combat set, which the engine reads
     * and never transmits. Those must be declared `transmit=no`: a real rev-230
     * client has no varp of that id and would be told about a variable it
     * cannot have.
     *
     * Still a flat per-player array (docs/archive/2026-07/osrs230_mockserver.md §6.1 wants it
     * sparse); this makes it correct before it makes it small. */
    /*
     * How far the cache's own varps reach — 5725, meaning ids 0..5724.
     *
     * Not the varp group's file count, which is 5705. A varbit names a varp id
     * whether or not the varp group carries a record for it, and this cache has
     * varbits based as high as 5724. Sizing this off the group put twenty
     * server varps (`%com_*`, `%damagestyle`, `%prayer_drain_*`,
     * `%newplayer_seeded`, `%mock_mapzone_log`) directly on top of packed
     * varbits. `ToriRSServer_VarbitLoad` reports the real ceiling at boot and
     * complains if a cache ever reaches past this.
     *
     * 6400 since rev 241 (2026-10-20): that cache states varps to 5995 and
     * varbits on base varps to 5992, right through the 5725.. block this tree
     * had allocated. The tree's varps moved to 6400.. (map:
     * osrs-content/port/alloc_rebase_241.map), leaving room for the next
     * few revisions' varps before the same collision comes round again.
     */
    TORIRSSERVER_VARP_CACHE_MAX = 6400,
    /*
     * Room above the cache for the tree's own varps, and it is a MEASUREMENT.
     *
     * 512 was a guess and the tree outgrew it: `pack/osrs243/varp.pack` now
     * reaches 6223 where the array reached 6216, and the seven ids over the end
     * were the `%com_*` block the combat stats are computed into. The symptom
     * was not "combat is slightly wrong" — `[proc,player_combat_stat]` aborted
     * on `POP_VARP` every time an npc swung, so `[ai_opplayer2,_]` never
     * finished, the goblin never hit back, and the fight ran to the selftest's
     * 200-tick cap. A varp allocation is content's to make (PORTING_GUIDE
     * §2.4 item 4) and this array is the engine's floor beneath it, so the
     * floor is now checked rather than assumed: `ToriRSServer_ContentLoad` refuses
     * to boot when the tree declares a varp this cannot hold, and says by how
     * much.
     *
     * Raised 1024 -> 2048 when Chambers of Xeric was added. The tree's highest
     * allocated varp reached 6774 against a ceiling of 6749, and the symptom
     * was exactly the one described above: `[proc,cox_selftest_olm_spec_order]`
     * aborted on PUSH_VARP, so the whole `::coxrun` fixture died before it
     * could report, and its result varp read back as the harness's own seed
     * rather than as a failure count. The abort message names the varp, which
     * is what made it findable at all.
     *
     * Raised 2048 -> 3072 with rev 241: the tree's block moved to 6400..8235
     * and the then-lanes' own varps that 241 reached were re-minted from 9000
     * (the since-removed tools/alloc_rebase.py), clear of the main block's growth.
     *
     * Raised 3072 -> 3200 when the world grave (player/osrs243/gravestone.varp,
     * 9472..9474) followed the Colosseum's 9454..9471 to the old ceiling.
     *
     * Raised 3200 -> 3328 when Forestry's tree timer
     * (skill_woodcutting/osrs243/tree_timer.varp, 9599..9601) reached it.
     *
     * Raised 3328 -> 3456 when the farming patches' flags words
     * (skill_farming/osrs243/farming_state.varp, 9720..9752) passed 9728: the
     * special trees' disease rolls and the cactus, mushroom and belladonna
     * patches aborted on PUSH_VARP ("varp 9742 is outside the mock's range").
     *
     * Raised 3456 -> 3584 when the quest-XP ledger took 9855, the last id
     * below the old ceiling, and the thieving stun's movement clock
     * (skill_thieving/osrs243/thieving_stunned.varp) was allocated 9856.
     */
    TORIRSSERVER_VARP_SERVER_HEADROOM = 3584,
    TORIRSSERVER_VARP_COUNT = TORIRSSERVER_VARP_CACHE_MAX + TORIRSSERVER_VARP_SERVER_HEADROOM,
    /*
     * Room for SERVER-ONLY varps, ids `0x01000000 + n` (docs/PACK_REVCONFIG.md,
     * "How unpinned names get ids"). They map onto the slots past the pack's
     * client-range varps (torirs_server_idslot.h), so a table indexed by varp
     * is sized TORIRSSERVER_VARP_SLOTS and indexed by ToriRSServer_VarpSlot.
     *
     * TORIRSSERVER_VARP_COUNT stays the ceiling on a client-range id, exactly
     * as before; this is added on top so the server-only range has room even
     * while the client range fills the old array to its last slot (as the
     * tree's own varps did on 2026-12-10: 9983 of 9984).
     */
    TORIRSSERVER_VARP_SERVER_ONLY_MAX = 4096,
    TORIRSSERVER_VARP_SLOTS = TORIRSSERVER_VARP_COUNT + TORIRSSERVER_VARP_SERVER_ONLY_MAX,
    /*
     * World-shared variables — `%name` resolving to SSC_SYM_VARS, one value per
     * world rather than one per player.
     *
     * The cache names none of these: `vars` is an authored namespace, every
     * line of `pack/<world>/vars.pack` bare (server-only), and each id is given
     * a slot at boot (torirs_server_idslot.h). So 256 is a ceiling on how many
     * facts a world can hold, not an echo of anything in the cache. It is
     * checked at boot rather than trusted: a `vars` with no slot would
     * otherwise abort the first script that touched it.
     *
     * What wants this is state that is the *world's* and not a player's, which
     * before now had nowhere to live and so was written per-player and silently
     * diverged between two players standing in the same room — Pyramid Plunder's
     * correct entrance (one door for everyone, rerolled every 25 minutes) and its
     * per-room correct tomb door are the first two.
     */
    TORIRSSERVER_VARS_COUNT = 256,
    /* Ground items. The world roster is 2,256 obj spawns
     * (docs/archive/2026-08/ITEM_AND_NPCS.md); a busy fight adds a handful per kill, and those
     * expire.
     *
     * Unlike the npc pool this holds the *whole* roster rather than a window on
     * it, and the difference is the wire: a ground obj has no slot on it —
     * OBJ_ADD is zone state and the client is told about a zone when it enters
     * one — so nothing above bounds this but memory, and 4096 entries is a
     * rounding error next to a map square. Windowing it would buy nothing and
     * cost the same hysteresis problem the npcs have. */
    TORIRSSERVER_GROUND_MAX = 4096,
    /**
     * Pending `[ai_queue<n>]` entries per npc.
     *
     * The reference's is a linked list with no cap at all, and `npc_queue`
     * *aborts* the script when this one is full — so the number has to have
     * room for every entry a single exchange can leave in flight, not for the
     * typical one. A ranged swing arms two (`[ai_queue1]` retaliation and
     * `[ai_queue2]` damage, both at the tick the projectile lands), and a rapid
     * shortbow's three-tick cadence fires again before a shot from ten tiles
     * away has arrived: four is exactly the point where a second shot in flight
     * kills the swing script. Eight leaves the same headroom for a fight where
     * an npc is being hit by more than one thing.
     *
     * Thirty-two since 2026-10-07 (content_bugs): a Normal trio on Bloat -- three
     * scythes queueing three hits a swing, a Dragon claws special queueing four --
     * filled eight in one tick and aborted the special ("npc 8359's queue is
     * full", pvm_dragon_claws.rs2:52/:60, three to four times a room). The
     * reference has no cap at all: Engine-TS Npc.ts:59 `queue:
     * LinkList<NpcQueueRequest> = new LinkList()`, :240-243 `enqueueScript` ->
     * `this.queue.addTail(request)`. 32 is headroom for five raiders' multi-hit
     * weapons in one tick; overflow still aborts loudly.
     */
    TORIRSSERVER_NPC_QUEUE_MAX = 32,
    /** Script-owned integer state slots carried by each live npc instance. */
    /* Slots 0..15 are established runtime state; slot 16 is the
     * GiantChinchompa post-special dismissal latch, slot 17 retains the Spirit
     * Graahk's generation-safe normal-combat target, and 62 is npc-side poison
     * severity (`^npc_poison_var_slot`, skill_combat/osrs243/combat.constant).
     *
     * 64 rather than one past the highest slot in use, because content picks
     * these numbers and nothing checks them at compile time: `npc_var_get`
     * aborts the running script past the end, and content reasonably assumes a
     * slot chosen far from the crowded low range is free. Poison did exactly
     * that at 62, and since `[ai_opplayer2,_]` — the shared default melee AI —
     * ticks poison one line above auto-retaliate, the abort took retaliation
     * with it and every default-AI npc stopped hitting back. Headroom here is
     * 46 words × TORIRSSERVER_NPC_MAX, under a megabyte, and it buys back a class of
     *
     * Note on cost: `struct ToriRSServer` is a stack local in the selftest
     * (torirs_server_world.c), so each slot is TORIRSSERVER_NPC_MAX * 4 bytes of frame.
     * At 64 that frame needs a raised stack or a static/heap `srv`; growing
     * this further without checking segfaults the suite before its first
     * check.
     *
     * Raised 64 -> 96 (owner, 2026-11-16) when the varn ledger had handed out
     * every id under 64 and new content (Forestry) needed more. Every `srv`
     * now lives in static storage (main's) or inside ToriRSServerEmbed, so
     * no stack frame holds the array. */
    TORIRSSERVER_NPC_VAR_MAX = 96,

    /**
     * Where an npc is in the death sequence — `ToriRSServerNpc.death_stage`.
     *
     * LostCity spends a death across four ticks and three suspensions, and the
     * stages here are those suspensions. See `ToriRSServer_CombatNpcTick` for the
     * tick-by-tick ledger and `[proc,npc_death]`
     * (LostCity_Server/content/scripts/skill_combat/scripts/npc/npc_death.rs2)
     * for the script this reproduces.
     */
    /** Alive. Also the value while `death_tick` is -1, which is the real gate. */
    TORIRSSERVER_DEATH_NONE = 0,
    /** Hitpoints reached zero; `[ai_queue3]` is due next npc phase.
     *  The reference is `npc_queue(3, 0, 0)` in `[proc,npc_default_damage]`. */
    TORIRSSERVER_DEATH_QUEUED = 1,
    /** The death script is parked in `npc_arrivedelay`, letting the step it was
     *  mid-way through finish before it falls over. */
    TORIRSSERVER_DEATH_ARRIVE = 2,
    /** The death animation is playing; the corpse is waiting out `npc_delay(1)`
     *  before the drop table runs and `npc_del` removes it. */
    TORIRSSERVER_DEATH_CORPSE = 3,
    /** The drop table has run — exactly once, which is what this stage exists to
     *  guarantee — and the npc is waiting to be removed. It stays here while a
     *  suspended `[ai_queue3]` still owns it, and leaves without being removed
     *  at all if that script put its hitpoints back. */
    TORIRSSERVER_DEATH_REAP = 4,
    /**
     * Loc mutations that can be waiting to revert at once. A busy mining site
     * is a dozen; the sizing case is a whole floor pattern armed on one tick.
     * The Hunllef's damaging-floor patterns are rectangles over its 12x12
     * arena, and the largest — the paired full-length bands — covers 96 tiles,
     * every one of them a `loc_add` with a duration. At 128 that single pattern
     * left 32 slots for the rest of the world, and an overflow here does not
     * fail loudly: `ToriRSServer_WorldLocRevertQueue` warns on stderr and the loc
     * stays put forever, which for that pattern means a permanently damaging
     * floor tile. The cost is 40 bytes each, so headroom is cheap.
     */
    TORIRSSERVER_LOC_REVERT_MAX = 512,
    /**
     * Drops waiting for their delay to run out (`inv_dropitem_delayed`).
     *
     * Smaller than the revert table because the delays are short — the one
     * caller is ranged ammo landing a tick or two after the shot, so an entry
     * lives about as long as an arrow is in the air. A stray-arrow volley is a
     * handful in flight at once, not a mining site's worth.
     */
    TORIRSSERVER_OBJ_DELAYED_MAX = 32,
    /* `TORIRSSERVER_LOOT_TICKS` was here — 200 ticks on the floor, annotated
     * "LostCity's ^lootdrop_duration", beside a content tree already stating
     * `^lootdrop_duration = 200`. Naming the constant you are duplicating does
     * not stop it being a duplicate: the engine reads the real one now, through
     * `ToriRSServer_Ids()->lootdrop_duration`. */

    /* Parked script bookkeeping. */
    /*
     * 64, up from 32, which was up from 16: the reference's queue is an
     * UNCAPPED linked list, so every number here is ours and every overflow is
     * an SSVM abort content cannot see coming — it does not drop the entry, it
     * kills the rest of the script that queued it.
     *
     * 32 came from the QBD's worst case (three wall waves + their steppers,
     * four soul shadows, Royal-crossbow bleed splats, the platform hazard,
     * siphon and worm chains). The Theatre's Nylocas room beats it by a wide
     * margin and does so as a matter of routine: the room's own cap is 24
     * nylocas alive, every one of them swings at a player every three ticks
     * through `queue*(combat_damage_player, ...)`, and a wave that ages out
     * detonates into everyone within two tiles at once. A tank taking the room
     * is the case, and 32 was not enough for it.
     *
     * What that cost was not a missed hit. The overflow aborted whatever proc
     * was mid-queue, and the one that noticed was the SUPPORT COLLAPSE: its
     * damage sweep is a `huntall` loop of `queue*`s, and the abort took the
     * retarget that follows it with it — so a pillar fell, hurt nobody past the
     * cap, and left its attackers chewing on a support that was no longer
     * there.
     */
    TORIRSSERVER_QUEUE_MAX = 64,
    /** Arguments one queued script can carry. The reference's list is
     *  unbounded; five are used by the GWD barrage landing queues, and eight
     *  leaves fixed-size headroom for the next content-owned effect. Overflow
     *  is reported, never truncated silently. */
    TORIRSSERVER_QUEUE_ARG_MAX = 8,
    /*
     * The engine queue is its own array because the reference's is its own list:
     * `unlinkQueuedScript`'s default branch walks `queue` and `weakQueue` and
     * never `engineQueue`, so `clearqueue` cannot cancel a zone trigger. Sharing
     * one array would have made that a filter somebody could forget.
     *
     * What one tick can add: four zone crossings (mapzoneexit, mapzone,
     * zoneexit, zone) and one `advancestat` per stat that levels (a reward that
     * raises every stat at once is all 24). Entries only accumulate while the
     * player is busy -- which is also when the reference refuses to walk them
     * anywhere new. Thirty-two covers both at once; an overflow is reported
     * for the same reason `ToriRSServer_ScriptsQueueHook`'s is. Quest-progress
     * changes have their own list (`quest_pending`), bounded by the quest
     * table rather than by a guess.
     */
    TORIRSSERVER_ENGINE_QUEUE_MAX = 32,
    /*
     * One entry per quest-progress var written and not yet reported to
     * `[proc,quest_progress_changed]`. A var written twice keeps one entry, so
     * the list can never hold more than the quest table has vars (~220); the
     * write asserts the table fits.
     */
    TORIRSSERVER_QUEST_PENDING_MAX = 512,
    /*
     * What `inv_add` could not fit, on the floor at the player's feet: the
     * reference's `World.addObj(obj, player.hash64, 200)` (InvOps.ts INV_ADD),
     * his alone for the first hundred ticks like any other drop.
     */
    /*
     * Messages one script run can ask for from inside its commands before it
     * returns (`say_deferred`): one per bank move or decline, and a script
     * does one or two of those. Asserted, not dropped.
     */
    TORIRSSERVER_SAY_DEFERRED_MAX = 16,
    TORIRSSERVER_INV_OVERFLOW_TICKS = 200,
    TORIRSSERVER_INV_OVERFLOW_PRIVATE_TICKS = 100,
    /*
     * Player timers, and the one number here that was never sized against the
     * content tree.
     *
     * The reference has no ceiling at all — `Player.timers` is a Map — so any
     * figure here is this engine's invention, and 8 was small enough to be hit
     * on a quiet login. Measured on a fresh session (TORIRSSERVER_TIMER_TRACE, since
     * removed): `teleport_cooldown_clock`, `health_regen`, `stat_restore`,
     * `playtime_tick`, `poison`, `fermenting_wine` and `puro_circle_tick` are
     * armed before the player has done anything, which is 7 of 8. The tree
     * declares about forty distinct player timers, and prayer/curse drain,
     * `summoning_tick`, `farming_growth`, `sa_regen`, `stamina_expire` and the
     * antifire pair are all ordinary things to hold at once.
     *
     * What a full table cost is worth stating, because it does not look like a
     * timer bug from the screen. `settimer` aborts the running script, and
     * `~curse_toggle` calls it from `~curse_switched` *after* it has already set
     * the mask and the headicon and *before* `~curse_activate_anim` — so the
     * first click on Turmoil lit the button, printed nothing, played nothing,
     * and drained nothing. The second click read the mask as on and turned it
     * back off; the third re-armed into whatever slot had since expired and
     * worked. Reported as "I have to click Turmoil three times". `~prayer_toggle`
     * has the same shape via `~prayer_switched`.
     *
     * 32 is four times the measured login load and costs 480 bytes per player.
     * Timers are session state and are not persisted, so this is not a save
     * format number.
     */
    TORIRSSERVER_TIMER_MAX = 32,
    /* Scripts parked by `world_delay`. Every lit fire holds one until its ashes
     * drop (100..199 ticks) and every Forester's Campfire one for its whole life
     * (its smoke, then its ashes), so 16 dropped scripts as soon as a few
     * players burned logs side by side. An entry is three words. */
    TORIRSSERVER_WORLD_QUEUE_MAX = 256,
    /* World events switched on at once (`srv->world_events`), and the longest
     * name, terminator included. A holiday or two at a time, not a registry. */
    TORIRSSERVER_WORLD_EVENT_MAX = 16,
    TORIRSSERVER_WORLD_EVENT_NAME = 32,
    /*
     * Distinct components one parked script may be resumed by.
     *
     * The chat dialogues need one (the container, or the continue prompt), and
     * 8 was chosen for those. `skillmulti` (interface 270, the make-menu) needs
     * eighteen: its product rows are eighteen *separate* static components
     * `a`..`r`, not sub-ids of one container, so `~skill_multi` registers a
     * resume button per row and which one came back is `last_com`. A table that
     * silently stopped at 8 would leave rows `i`..`r` looking live and doing
     * nothing — `if_addresumebutton` drops the overflow rather than failing.
     *
     * Construction's add-room panel is larger again: 27 visible room rows are
     * separate static components. 32 covers that cache-shaped menu plus a few
     * controls, at 4 bytes each.
     */
    TORIRSSERVER_RESUME_BUTTON_MAX = 32,
    /*
     * Typed int values one IF_SCRIPT_TRIGGER can hand a script through
     * `last_trigger_int(n)`. The wire allows 32 (WIRE_IF_SCRIPT_VALUE_MAX);
     * the routes the server decodes carry at most four (the jigsaw's piece, x,
     * y, rotation), and a route wider than this is refused at the decode.
     */
    TORIRSSERVER_TRIGGER_INT_MAX = 8,
    /*
     * Highest sub-id `if_addresumebutton` arms on the component it registers.
     *
     * A resume button on a *container* is the multi-choice dialogue: its rows
     * are `cc_create`d children with sub-ids 1..5, and arming only slot 0 arms
     * the empty container.
     *
     * 28 is `skillmulti`'s number and it is exact on both sides, which is why
     * it is not rounded up. On the low side, `skillmulti_itembutton_triggered`
     * (clientscript 2052) resumes with `cc_find($row, %varcint200)` — **the
     * resume sub-id IS the chosen quantity** — and `skillmulti_itembutton_draw`
     * creates hidden children 0..28 for exactly that lookup, 28 being the cap
     * `skillmulti_quantitybutton_x_receive` clamps a typed amount to. On the
     * high side, the *visible* children of a row (the beige button faces and
     * the item model) are created at sub-ids 29 and up: arming those would make
     * them interactive, and since they carry no op and no CS2 hook they would
     * win the topmost hit and answer with a bare EVENT_CLICK resume — the row's
     * "Make" op, and with it the quantity, would never run. The range must
     * cover the quantity slots and stop before the decoration.
     */
    TORIRSSERVER_RESUME_SUB_MAX = 28,

    /*
     * Arguments `runclientscript*` will carry.
     *
     * Three numbers bound this and they are not the same number: the compiler
     * builds at most SSC_MAX_VARARG_TYPES of them, the wire reader stops at
     * PKT_RUNCLIENTSCRIPT_ARG_MAX (`src/net/rev/revpacket.h`), and this is the
     * one in the middle. All three are 28 so `ge_pricechecker_prices` (28 ints)
     * compiles and arrives intact. The host case *aborts* on a longer type
     * string rather than truncating, because a clientscript run with three of
     * its four arguments does not fail, it draws the wrong panel.
     */
    TORIRSSERVER_RUNCLIENTSCRIPT_ARG_MAX = 28,

    /*
     * Combat: the unarmed attack interval, and nothing else.
     *
     * Four ticks, which is what a weapon with no `attackrate` param and a player
     * with no weapon swing at. Everything an *npc* does is on its record instead
     * — the attack rate, the reach, how long its corpse lies there and how long
     * until it comes back — because those are per-npc and a content author owns
     * them. `TORIRSSERVER_DEATH_TICKS`, `TORIRSSERVER_RESPAWN_TICKS` and
     * `TORIRSSERVER_ATTACK_RANGE` used to sit here saying otherwise; they are
     * `death_delay`, `respawnrate` and `attackrange` on `struct ToriRSServerNpcDef`,
     * and the engine reads them through `ToriRSServer_ContentNpcDefault()`.
     *
     * `TORIRSSERVER_PLAYER_MAX_HP` was here too and had no readers at all: the
     * player's maximum is `stat_level[hitpoints]`, which the levels decide.
     */
    TORIRSSERVER_ATTACK_SPEED = 4,

    /*
     * Run energy is kept in hundredths of a percent, which is the unit
     * OldSchool's own drain formula is written in: one running step off an
     * unencumbered player costs 67 of these, so a percent is not a fine enough
     * grain to hold the remainder. The wire and the orb carry the percent.
     */
    TORIRSSERVER_RUN_ENERGY_MAX = 10000,

    /* IF_SETEVENTS bit 0: the component accepts a plain click, answered with
     * IF_BUTTON. Mirrors RS_MINIMENU_EVENT_CLICK on the client. */
    TORIRSSERVER_EVENT_CLICK = 0x1,

    /* Wire sentinels in the classic info streams. */
    TORIRSSERVER_PLAYER_TERMINATOR = 2047,
    TORIRSSERVER_NPC_TERMINATOR = 16383,

    /*
     * FACE_ENTITY's id space is two ranges, not one.
     *
     * The client reads a face target below 32768 as an *npc slot* and one at or
     * above it as `32768 + player index` (world_cycle.c, WORLD_FACING_*), and
     * resolves that index by searching the player pool for a matching
     * `server_pid` (world.c, World_PlayerGetByServerPid). The number is
     * therefore *absolute*: it names the same player on every client's stream,
     * which is what lets one shared NPC_INFO encode serve every observer. The
     * reference does exactly this — `PathingEntity.setFaceEntity()` stores
     * `this.target.slot + 32768`, the world-global pool slot, and computes the
     * block once per npc per tick (`World.cycle` -> `rsbuf.computeNpc`).
     *
     * Writing a bare 2047 asks the client to face npc slot 2047, which never
     * exists: the lookup returns NULL, the branch falls through, and the npc
     * keeps whatever yaw it had. Nothing reports it. Every npc in a fight stood
     * facing wherever it happened to be walking.
     *
     * There is deliberately no `TORIRSSERVER_FACE_LOCAL_PLAYER` constant. There used
     * to be — `TORIRSSERVER_FACE_PLAYER_BASE + 2047`, "the local player" — and it is
     * a *self-alias*: a value whose meaning depends on who is reading it,
     * written into a field every observer reads. With one client that was
     * invisible; with two it made a goblin fighting alice turn to face bob on
     * bob's screen. The face id is `TORIRSSERVER_FACE_PLAYER_BASE + player->pid`
     * now, through `ToriRSServer_NpcFacePlayer()` (below the npc struct), and the
     * constant is deleted so no site can reach for "whoever happens to be
     * watching" again.
     */
    TORIRSSERVER_FACE_PLAYER_BASE = 32768,

    /* New-npc record field widths. These MUST match what the rev-230 table
     * reads (k_npc_info_osrs230, net/rev/osrs230/gameproto_rev_osrs230.c) —
     * the two ends of the same bitstream. A mismatch does not fail the decode, it
     * shifts every field after the offending one. */
    TORIRSSERVER_NPC_SLOT_BITS = 14,
    TORIRSSERVER_NPC_TYPE_BITS = 14,
    TORIRSSERVER_NPC_TYPE_MAX = (1 << TORIRSSERVER_NPC_TYPE_BITS) - 1,
    /*
     * Revision 239 also has a 14-bit initial type. A config above that range
     * is installed in the same NPC_INFO packet through its 0x1 transformation
     * update, whose transformed unsigned-short operand carries 0..65535.
     * 0xffff is the block's "none" sentinel.
     */
    TORIRSSERVER_NPC_CONFIG_MAX = 65534,
};

#include "torirs_server_pidset.h"

/** One npc's death handed to one player's queue entries (`ToriRSServer.death_handoffs`). */
struct ToriRSServerDeathHandoff
{
    /** Bit i = the player's `queue[i]` (TORIRSSERVER_QUEUE_MAX <= 64). */
    uint64_t queues;
    int slot;
    int pid;
};

/*
 * Extended-info mask bits, mirroring the client's readers exactly
 * (3rd/rsprot/streams/info_rs.h, RS_PLAYER_MASK_* / RS_NPC_MASK_*). The writers must
 * emit fields in ascending bit order, because that is the order the reader
 * tests them in — the mask says which fields are present, never where.
 */
enum
{
    TORIRSSERVER_PMASK_APPEARANCE = 0x001,
    TORIRSSERVER_PMASK_SEQUENCE = 0x002,
    TORIRSSERVER_PMASK_FACE_ENTITY = 0x004,
    TORIRSSERVER_PMASK_SAY = 0x008,
    TORIRSSERVER_PMASK_DAMAGE = 0x010,
    TORIRSSERVER_PMASK_FACE_COORD = 0x020,
    TORIRSSERVER_PMASK_CHAT = 0x040,
    /* Not a field: it says the mask itself is two bytes. See put_player_mask. */
    TORIRSSERVER_PMASK_BIG_UPDATE = 0x080,
    TORIRSSERVER_PMASK_SPOTANIM = 0x100,
    TORIRSSERVER_PMASK_EXACT_MOVE = 0x200,
    TORIRSSERVER_PMASK_DAMAGE2 = 0x400,
    /*
     * `p_tint`: the rev-239 TINTING block (player flag 0x200 on that wire).
     * Revision 239's writer only. The classic stream has no tinting field, so
     * TORIRSSERVER_PMASK_CLASSIC strips it before the classic mask word is
     * written: a bit there with no body would eat the next block.
     */
    TORIRSSERVER_PMASK_TINT = 0x800,
    /*
     * `p_faceangle`: the FACING block's angle kind, rev-241's writer only
     * (deob class64.method1691, kind 2: one smart, the angle). Like TINT it
     * has no classic field, so PMASK_CLASSIC strips it.
     */
    TORIRSSERVER_PMASK_FACE_ANGLE = 0x1000,
    /*
     * `p_transparency`: the rev-241 TRANSPARENCY block (deob class81, player
     * flag 0x10000). Rev 241's writer only; older revisions send nothing.
     */
    TORIRSSERVER_PMASK_TRANSPARENCY = 0x2000,
    /*
     * `p_headbar_clear`: a HEADBARS entry that removes the bar (end time
     * 0x7FFF, nothing after it; RSProx `[headbar] id=0, removed=true`).
     * Jagex sends it on every death respawn and a cutscene's lock. A tick
     * the player is also hit sends the hit's bar instead. Rev 239/241's
     * writers only.
     */
    TORIRSSERVER_PMASK_HEADBAR_CLEAR = 0x4000,
    /*
     * MOVE_SPEED, the player's own (permanent) traversal changed: the run orb
     * with energy left (2) or not (1). Jagex sends it on the change and the
     * client keeps it; a step at that speed then carries no TEMP_MOVE_SPEED
     * (RSProx index 4378: `move_speed=run` at login, [run] steps bare).
     */
    TORIRSSERVER_PMASK_MOVE_SPEED = 0x8000,
};

/** The masks the classic (rev-230) PLAYER_INFO writer can express. */
#define TORIRSSERVER_PMASK_CLASSIC 0x7ffu

/** What face a player's client still holds (`face_hold`, player_face_hold). */
enum
{
    TORIRSSERVER_FACE_HOLD_NONE = 0,
    TORIRSSERVER_FACE_HOLD_SQUARE = 1,
    TORIRSSERVER_FACE_HOLD_ANGLE = 2,
};

/*
 * Every hitsplat one entity takes in one tick.
 *
 * This used to be a single `damage`/`damage_type` pair, and a second hit on the
 * same entity in the same tick simply overwrote the first — one splat reached
 * the client where two were dealt. It is not a rare corner: anything with more
 * than one attacker coalesces (measured in the Inferno's Zuk phase, where the
 * ranger and the mager land on the Ancestral Glyph together: 38 hits produced
 * 27 splats, and all 11 that vanished were same-tick pairs). From in front of
 * the game it reads as hitsplats rendering "only sometimes", which is how it
 * was reported.
 *
 * Neither the wire nor the client was ever the limit. Both hitmark encoders are
 * LISTS — a count followed by that many (type, value, delay, slot-limit)
 * quadruples — and the rev-239 actor keeps four concurrent hitmark slots, which
 * is what the fourth field of each quadruple states and what
 * `WORLD_ENTITY_DAMAGE_SLOTS` is on the client. Only the mock's own per-tick
 * state was scalar, so it could never say more than one.
 *
 * Four, to match the client's slot count: a fifth splat in one tick has nowhere
 * to be drawn, so dropping it here and dropping it there are the same thing.
 */
enum
{
    TORIRSSERVER_HITMARK_MAX = 4
};

/*
 * Rev-239 npc graphics, overhead icons and body overrides.
 *
 * SPOTANIM is a LIST of (slot, graphic) at this revision: an npc wears several
 * graphics at once and a new one replaces only its own slot. A Tormented
 * Demon's shield loop sits in slot 4 under its attack graphics in slot 2 and
 * its accuracy debuff in slot 5 (docs/rsprox-analysis/tormented_demons).
 * HEADICON customisation replaces the type's eight overhead slots with the
 * server's (sprite group, index) pairs; BODY customisation replaces its
 * models. Both persist until reset, as the reference's NpcAvatar keeps them.
 */
enum
{
    TORIRSSERVER_NPC_SPOTANIM_MAX = 8,
    TORIRSSERVER_NPC_HEADICON_SLOTS = 8,
};

struct ToriRSServerNpcSpotanim
{
    int slot;
    int id;
    /** height << 16 | delay, as the wire carries it. */
    int height_delay;
    /** Rev 241's loop byte: the client replays the graphic until the slot is
     *  sent again (`spotanim_npc_slot_loop`; Moia's binders' empower glow,
     *  RSProx 4314/4315 `loop=true`). Older revisions carry no such byte. */
    int loop;
};

struct ToriRSServerHitmark
{
    int damage;
    /**
     * A hitsplat *config* id (group 32) — 28 damage, 26 block. Not a style.
     *
     * What content states, and NOT necessarily what goes on the wire: the
     * encoder promotes a leaf to the wrapper that carries the viewer's own
     * settings. See `ToriRSServer_HitsplatForViewer`.
     */
    int type;
    /**
     * Which player slot dealt this, or -1 for damage nobody owns (poison, a
     * trap, an npc hitting an npc).
     *
     * The splat list lives on the entity and is encoded once per VIEWER, and
     * "was this my damage" is a fact about the pair, not about the hit. Without
     * it every hitsplat in the game is somebody's own — which is precisely the
     * state that made setting 5 ("hitsplats caused by damage that you did not
     * deal are tinted") impossible to honour.
     */
    int dealer_slot;
    /**
     * Client cycles the splat waits before it is drawn -- the hitmark block's
     * own delay field. Non-zero only for a hit whose projectile is still in
     * the air when the hit lands (see `hit_land_cycle` on the server).
     */
    int delay;
    /**
     * 1 when this hit is the dealer's roll coming up on its own maximum -- the
     * max of THAT roll (the spell's, the staff's, the special's, the bow's
     * scaled one), as content's damage roll stated it through
     * `npc_maxhit_rolled`. See `struct ToriRSServerMaxRoll`.
     *
     * A flag on the hit rather than a comparison at the encoder, because the
     * encoder only has the number: comparing it to the dealer's
     * `%com_maxhit` -- the melee/ranged max -- sent the max-hit splat for any
     * hit that happened to equal that number (a trident hit, a recoil, a spec
     * that rolled under its own boosted max) and withheld it from every true
     * max hit whose roll was not the plain weapon's.
     */
    int max_hit;
    /**
     * The splat every OTHER viewer sees, or <= 0 for the ordinary per-viewer
     * promotion of `type` (`ToriRSServer_HitsplatForViewer`).
     *
     * Set only by `hitmark_bar`: Wintertodt's cold is a pair of unrelated
     * records, not a family -- the victim sees hitsplat 75 (the bright
     * snowflake) and everyone else 76, the darker one the 16 October 2024
     * update added "to more easily identify when you have been hit".
     */
    int other_type;
    /**
     * Hitpoints left once this splat is applied, and the bar it rides with.
     *
     * Jagex sends one HEADBARS entry per splat, each filled to the hitpoints
     * after it: two hits of 1 and 11 on a player bar 29 then 25 of 30, not one
     * bar at 25 (RSProx, every Colosseum session, Leagues and Grid Master
     * alike: 1,621 player ticks with 2 splats carry 2 bars). `bar_type` /
     * `bar_fill` are `hitmark_bar`'s own bar for its splat, -1 for the
     * entity's standard bar at `hp_after`.
     */
    int hp_after;
    int bar_type;
    int bar_fill;
};

/*
 * One damage roll that came up on its own maximum, waiting for its hit to land.
 *
 * The roll and the hit are ticks apart -- a melee hit lands the tick after the
 * swing, a projectile when it arrives, the dual macuahuitl's second hit a tick
 * after the first -- and between them the same player may roll again. So a
 * roll is not a single "last max" slot but a short list, and a landing hit
 * claims the entry for its own npc and its own damage.
 *
 * `npc_generation` keeps a slot reused by a fresh spawn from inheriting an
 * entry; `tick` lets an entry whose hit never came (the npc died first, the
 * damage was capped on the way) age out instead of matching a later hit.
 */
enum
{
    TORIRSSERVER_MAXROLL_MAX = 8,
    /** Longer than any roll-to-landing gap in the game (a projectile across
     *  ten tiles is about four ticks). */
    TORIRSSERVER_MAXROLL_TICKS = 10
};

struct ToriRSServerMaxRoll
{
    int npc_slot;
    int npc_generation;
    int damage;
    int tick;
};

/* The npc mask is a single byte — there is no widening bit. */
enum
{
    TORIRSSERVER_NMASK_DAMAGE2 = 0x01,
    TORIRSSERVER_NMASK_ANIM = 0x02,
    TORIRSSERVER_NMASK_FACE_ENTITY = 0x04,
    TORIRSSERVER_NMASK_SAY = 0x08,
    TORIRSSERVER_NMASK_DAMAGE = 0x10,
    TORIRSSERVER_NMASK_CHANGE_TYPE = 0x20,
    TORIRSSERVER_NMASK_SPOTANIM = 0x40,
    TORIRSSERVER_NMASK_FACE_COORD = 0x80,
    /* Not a legacy wire bit (the legacy encoders read `masks & 0xff`): the
     * npc's hitpoints changed with no hit -- a heal -- and the rev-239
     * encoder sends the headbar alone, as the reference sends a bar update
     * on `npc_statheal` (a Vespula grub's meter, a soldier's heal). */
    TORIRSSERVER_NMASK_HEADBAR = 0x100,
    /* Rev-239 blocks with no legacy bit either. OPS: `ops_hidden` changed --
     * a death hid the menu, `npc_setops` set it, a transform restored it.
     * LEVEL: `level_override` changed, which only a transform does. Both are
     * persistent on the wire (RSProt NpcAvatarExtendedInfo.setVisibleOps,
     * setCombatLevelChange), so an observer the npc enters view of is sent
     * the current value too when it is not the type's own. */
    TORIRSSERVER_NMASK_OPS = 0x200,
    TORIRSSERVER_NMASK_LEVEL = 0x400,
    /* Rev-239 only: `npc_headicon` / `npc_bodymodel` changed the override.
     * Persistent like OPS, so an observer the npc enters view of is sent the
     * current override too. */
    TORIRSSERVER_NMASK_HEADICON = 0x800,
    TORIRSSERVER_NMASK_BODY = 0x1000,
    /* Rev-239 only: `npc_exactmove` set a forced move this tick (NPC_INFO's
     * EXACT_MOVE block). Not persistent: one move, one tick. */
    TORIRSSERVER_NMASK_EXACT_MOVE = 0x2000,
    /* Rev-239 only: `npc_tint` set the tinting block this tick (NPC_INFO's
     * TINTING, flag 0x100). Not persistent: Jagex re-sends a held tint every
     * tick (Akkha's immunity, docs/rsprox-analysis/toa/akkha.md). */
    TORIRSSERVER_NMASK_TINT = 0x4000,
    /* Rev-241 only: `npc_transparency` set the fade this tick (NPC_INFO's
     * TRANSPARENCY, flag 0x8000). Not persistent: the client runs the fade
     * from the cycles it was given and keeps the end value. */
    TORIRSSERVER_NMASK_TRANSPARENCY = 0x8000,
    /* Rev-241 only: `npc_headbar_timed` queued a client-run bar this tick
     * (one HEADBARS entry with an end time). Not persistent. */
    TORIRSSERVER_NMASK_TIMED_BAR = 0x10000,
    /* Rev-239+: `npc_faceangle` turned the npc to an angle this tick (the
     * FACING block's angle kind, `[facing] angle=`). Not persistent: the
     * client holds the angle until the next facing. */
    TORIRSSERVER_NMASK_FACE_ANGLE = 0x20000,
    /* Rev-241 only: `npc_basready` / `npc_basreset` changed the npc's stance
     * set this tick (NPC_INFO's BAS_CHANGE, flag 0x400000). The override is
     * persistent like HEADICON: an observer the npc enters view of is sent
     * it too, while `bas_ready_set`. */
    TORIRSSERVER_NMASK_BAS = 0x40000,
};

/* Appearance/equipment slot numbering. The cache's wearpos fields, the worn
 * container's slots, and the 12-entry appearance blob all index the same
 * space, so one enum serves all three. 6/8/11 hold body kits rather than
 * items; an item claims them through wearpos_2 / wearpos_3 to hide the kit
 * underneath (a full helm hides hair + jaw, a platebody hides arms). */
/*
 * Skills. The index is the protocol's: UPDATE_STAT carries it, the client's own
 * stat table uses it, and content/pack/<rev>/stat.pack names it. Only the six combat
 * skills are used, but the array includes Sailing (23) and feature-flagged
 * Summoning (24) so every stat id the rev-239 client can store stays in range.
 */
enum
{
    TORIRSSERVER_STAT_ATTACK = 0,
    TORIRSSERVER_STAT_DEFENCE = 1,
    TORIRSSERVER_STAT_STRENGTH = 2,
    TORIRSSERVER_STAT_HITPOINTS = 3,
    TORIRSSERVER_STAT_RANGED = 4,
    TORIRSSERVER_STAT_PRAYER = 5,
    TORIRSSERVER_STAT_MAGIC = 6,
    TORIRSSERVER_STAT_AGILITY = 16,
    TORIRSSERVER_STAT_SAILING = 23,
    TORIRSSERVER_STAT_SUMMONING = 24,
    TORIRSSERVER_STAT_COUNT = 25,
};

/*
 * The experience a single skill may hold, in tenths — OldSchool's 200,000,000.
 *
 * A ceiling rather than an assumption: `stat_xp_tenths` is an `int`, and
 * 200,000,000 xp is 2,000,000,000 tenths, which sits within seven percent of
 * INT_MAX. An uncapped total therefore does not merely grow past the game's
 * limit, it wraps negative, and a negative total reads back through
 * `ToriRSServer_CombatLevelForXp` as level 1 — a maxed skill would silently
 * become an unskilled one. Clamped at every mutation, and at 0 on the way down
 * for the same reason from the other side.
 */
#define TORIRSSERVER_XP_MAX_TENTHS 2000000000

/* RESUME_P_STRINGDIALOG text kept for `last_string` (player->resume_string):
 * the client's string box holds 80 characters. */
#define TORIRSSERVER_RESUME_STRING_MAX 81
/** The colours of a public line in a pattern (MESSAGE_PUBLIC colours 13-20). */
#define TORIRSSERVER_CHAT_PATTERN_MAX 8

/* The immunity after a freeze ends, in ticks: wiki_Freeze.wikitext:9 "The
 * immunity window for most freezes (with the exception of Grasp spells) is 5
 * ticks". */
#define TORIRSSERVER_FREEZE_IMMUNITY_TICKS 5

/*
 * The ceiling a script may raise an npc stat to.
 *
 * LostCity's `NpcOps.ts:507` (`NPC_STATADD`) ends `levels[stat] =
 * Math.min(added, 255)`, and 255 is there because a 2004 stat level is one
 * byte on the wire. Old School's are not: its npc config writes each combat
 * level as a u16 (cache opcodes 74-79), bosses stand above 255 in the cache
 * itself (the Corporeal Beast's Defence is 310), and Xarpus's absorbed
 * exhumed raise his 250 Defence by a percentage (owner 2026-10-19, raising it
 * for exactly that). So the ceiling is the u16, the width `npc_basestat`
 * already reads. Named rather than spelled at the two clamps so it cannot be
 * mistaken for a balance number.
 */
#define TORIRSSERVER_NPC_STAT_MAX 65535

/* Entity poison and venom hit "once every 30 game ticks (18 seconds)" (wiki
 * Poison); venom "starts at one hit of 6 per 18 seconds", rising 2 a hit to a
 * cap of 20 (wiki Venom). */
#define TORIRSSERVER_ENTITY_POISON_TICKS 30
#define TORIRSSERVER_NPC_VENOM_FIRST 6
#define TORIRSSERVER_NPC_VENOM_STEP 2
#define TORIRSSERVER_NPC_VENOM_MAX 20

/* The reference's npc stat regeneration period: LostCity `NpcType.regenrate`,
 * default 100, which no record in this tree overrides. "Stats are restored at a
 * rate of 1 per 60 seconds ... Most monsters follow the same rules as players"
 * (wiki Temporary skill drain). */
#define TORIRSSERVER_NPC_REGEN_TICKS 100

/*
 * The most hitpoints `npc_statadd` can raise an npc to. Hitpoints are not a
 * level: a raid boss's pool is in the thousands and a boost takes it above its
 * base (Kephri's shield, overcharged to 115%, is 3001 over a 2610 pool in
 * RSProx 1852). They travel in the boss overlay's `hpbar_hud_hp`, bits 0-15 of
 * `hpbar_hud_info`, so that field's width is the bound, not a level's byte.
 */
#define TORIRSSERVER_NPC_HITPOINTS_MAX 65535

/*
 * How long a player keeps fighting with no input of their own.
 *
 * OldSchool's anti-AFK rule, stated on the wiki's Auto Retaliate page: the
 * character retaliates "for 20 minutes if no player input is given, after which
 * players stop attacking all together even if they are attacked by monsters".
 * 20 minutes is 1200 seconds and a tick is 600 ms, so 2000 ticks.
 *
 * Engine and not content, because the thing being measured is the *connection*:
 * `ToriRSServerPlayer::last_input_tick` is set by the inbound packet router and
 * nothing else can see it. A real click is unaffected — the packet that carries
 * it resets the clock before its own handler runs — so this only ever bites
 * combat that continues without the player, which is the whole point.
 */
#define TORIRSSERVER_AFK_COMBAT_TICKS 2000

/*
 * The logouts the world starts, as World.processLogouts (LostCity) has them and
 * RSProx shows them (docs/rsprox-analysis/logout/README.md s4).
 *
 * The idle logout is the CLIENT's: after `client.field983` cycles (20 ms) with
 * neither mouse nor keyboard -- 15000, five minutes, by default; setIdleTimeout
 * clamps it to 15000..90000 -- it opens its 250-cycle logout window and sends
 * IDLE (deob client.java:9616), and the server answers with a logout once
 * nothing prevents it, reason `kicked` (RSProx: ~500 ticks of no input in index
 * 43xx-47xx, 2500-3000 under RuneLite's longer setting). The server keeps no
 * input clock of its own for it.
 *
 * A player with no connection asks for an idle logout after
 * `srv->logout_no_connection_ticks`, which `p_preventlogout` defers; one the
 * world has heard nothing from for `srv->logout_no_response_ticks` is forced
 * out, a hold or not -- as everyone is on a shutdown. A forced logout still waits
 * for the player's queues and access, as every logout does.
 *
 * Both clocks are the revision's revconfig `[logout]` section
 * (ToriRSServer_LogoutClocksLoad; osrs243 gives a dropped connection and a
 * silent one -- a hidden web tab -- five minutes each). A revision whose
 * revconfig does not state them runs the reference's: TIMEOUT_NO_CONNECTION
 * (30 s) and TIMEOUT_NO_RESPONSE (60 s), below.
 */
#define TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS 50
#define TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS 100

/*
 * The six-hour session: RSProx index 549, 1144, 1748 -- "<col=7f007f>You will be
 * logged out in approximately 30 / 10 / 5 minutes. Make sure you move to a safe
 * area or log out now." on ticks 33000, 35000 and 35500 of the session, every
 * one exact, and then an idle-kind request each tick from 36000 that the holds
 * and the queues defer (1748: in combat, out at 36107; 1144: in a dialogue, out
 * at 36093), answered `kicked`.
 */
#define TORIRSSERVER_SESSION_LIMIT_TICKS 36000

/*
 * How long a swing keeps a player and an npc in combat with each other, for
 * single-way combat: content's `add(%lastcombat, 8) > map_clock`
 * (skill_combat/combat.rs2). The engine needs the number for the reads it
 * shares with the reference's engine -- the hunt's check_notcombat -- and for
 * the quest checkpoint's "is he in combat". Jagex's eight: RSProx index 4523,
 * 4421, 4402 and 17 more sessions (docs/rsprox-analysis/combat/singles.md).
 */
#define TORIRSSERVER_SINGLEWAY_COMBAT_TICKS 8

/*
 * How many npc TYPES one session may hold passive at once — the
 * `::passive <npc_symbol>` test affordance (docs/QUEST_SERVER_CHEATS.md §F).
 *
 * Sixteen, because a quest test names the handful of types standing between
 * its driver and the thing it is actually testing — Shades of Mort'ton names
 * the four Afflicted spawn types on the shade street — and a cap that fills
 * up says so to the caller instead of growing a session-scope table without
 * bound. Nothing in the game reaches this: the cheat ladder is operator and
 * test only, the same way `::god` beside it is.
 */
#define TORIRSSERVER_PASSIVE_NPC_TYPES_MAX 16

/*
 * TORIRSSERVER_FAMILIAR_DEBUG=1 — one stderr line per tick per owned npc (mode,
 * waypoint, both combat targets, tile, face) plus every `npc_setmode` on one.
 *
 * A familiar's pursuit is a handshake between a script timer, a stored mode, an
 * engine combat target and a queued waypoint, and NONE of the four is visible
 * from the client: "my familiar just follows me and never attacks" is the same
 * observation whether the mode never left `playerfollow`, the target never
 * latched, the waypoint was queued into a mode that ignores waypoints, or the
 * facing was cleared every turn. Reading the four side by side is what
 * separated them.
 *
 * Cached rather than re-read: this sits in the per-tick npc loop.
 */
static inline int
ToriRSServer_FamiliarDebug(void)
{
    static int on = -1;

    if( on < 0 )
        on = getenv("TORIRSSERVER_FAMILIAR_DEBUG") != NULL;
    return on;
}

/*
 * How far from its OWNER a summoned familiar may be dragged by a fight before
 * the engine drops the target — the owner-relative replacement for the
 * spawn-anchored `maxrange` leash every world npc uses (`tile_within_maxrange`).
 *
 * Ten tiles because that is already content's number:
 * `~summoning_familiar_assist_allowed` (summoning_combat.rs2) refuses a victim
 * more than ten tiles from the owner. The two have to agree — a familiar the
 * engine still considers engaged while content has given up (or the reverse) is
 * a familiar that stands in a fight doing nothing, which is exactly the failure
 * this constant was added to end.
 */
#define TORIRSSERVER_FAMILIAR_LEASH 10

/** `ToriRSServerPlayer::last_input_tick` for a slot with no client behind it. Not a
 *  time, so it is outside every time: an armed clock may legitimately be a
 *  negative tick early in a world's life. */
#define TORIRSSERVER_INPUT_TICK_NEVER INT32_MIN

/*
 * Attack styles, in the order the combat interface lists them. OldSchool folds
 * the style into the effective level before the roll: accurate is +3 attack,
 * aggressive +3 strength, defensive +3 defence, controlled +1 to all three.
 */
enum ToriRSServerAttackStyle
{
    TORIRSSERVER_STYLE_ACCURATE = 0,
    TORIRSSERVER_STYLE_AGGRESSIVE = 1,
    /* The cache's order, not intuition's: DBTable 78's per-layout style rows
     * put controlled at 2 and defensive at 3 (`combat_interface_hacksword`:
     * 2,Lunge,(Controlled) / 3,Block,(Defensive); unarmed skips 2 entirely,
     * which is why its Block writes com_mode=3). These were transposed once
     * and every Block click trained shared XP. */
    TORIRSSERVER_STYLE_CONTROLLED = 2,
    TORIRSSERVER_STYLE_DEFENSIVE = 3,
};

enum ToriRSServerWearPos
{
    TORIRSSERVER_WEAR_HEAD = 0,
    TORIRSSERVER_WEAR_CAPE = 1,
    TORIRSSERVER_WEAR_AMULET = 2,
    TORIRSSERVER_WEAR_WEAPON = 3,
    TORIRSSERVER_WEAR_BODY = 4,
    TORIRSSERVER_WEAR_SHIELD = 5,
    TORIRSSERVER_WEAR_ARMS = 6,
    TORIRSSERVER_WEAR_LEGS = 7,
    TORIRSSERVER_WEAR_HAIR = 8,
    TORIRSSERVER_WEAR_HANDS = 9,
    TORIRSSERVER_WEAR_FEET = 10,
    TORIRSSERVER_WEAR_JAW = 11,
    TORIRSSERVER_WEAR_RING = 12,
    TORIRSSERVER_WEAR_AMMO = 13,
};

/* ------------------------------------------------------------------ */
/* Obj metadata (torirs_server_objinfo.c)                                    */
/* ------------------------------------------------------------------ */

struct ToriRSServerObjInfo
{
    const char* name;
    /**
     * The examine text — obj config opcode 3, `RSCache_Dat2ConfigObj.examine`,
     * `desc=` in the content tree's export.
     *
     * NULL when the record states none, which is what a placeholder or an
     * unnamed id looks like. It is the only string a rev-230 "Examine" op can
     * print, and it was decoded by the cache and dropped here until `oc_desc`
     * needed it: the config-query note in torirs_server_scripts.c said "the obj
     * record's examine text is read by nothing here", which was true, and is
     * why op 10 did nothing on every panel in the game.
     */
    const char* desc;
    /** Primary equipment slot, or -1 when the item cannot be worn. */
    int wearpos;
    /** Extra slots the item occupies: a 2h weapon's shield slot, the
     *  hair/jaw a full helm covers. -1 when unused. */
    int wearpos_2;
    int wearpos_3;
    int stackable;
    /** Grams, from the obj record's own weight field (config opcode 75). It is
     *  the only input to the run-energy drain rate, so an unarmoured player
     *  with an empty backpack really does run twice as far as a fully kitted
     *  one. Signed: weight-reducing items are negative. */
    int weight;
    /** Store value — obj config opcode 12. `oc_cost` returns this; high alch
     *  is content's `calc(oc_cost($obj) * 60 / 100)`. Default 1 when absent. */
    int cost;
    /** 1 when the item is members-only (config opcode 16). */
    int members;
    /** 1 when players may trade it (config opcode 15 clears; defaults true).
     *  Distinct from GE listing — `oc_tradeable` reads this. */
    int tradeable;
    /*
     * Bank notes ("certificates"), both directions.
     *
     * A *note* record carries `noted_template` — the shared template obj it
     * borrows its model from — and `noted_id`, the item it stands for. A plain
     * item carries neither, and nothing in the cache points from an item to its
     * note. So un-noting reads straight out of the record, and noting needs the
     * reverse index ToriRSServer_ObjInfoLoad builds by walking the whole table.
     *
     * All three are -1 when absent, which is also what "this obj has no note
     * form" means — the case a bank has to report rather than assume.
     */
    int noted_id;
    int noted_template;
    /** The note form of this item, or -1. */
    int cert_id;
    /*
     * Bank placeholders, and they are the note link's twin — opcodes 148/149
     * against 97/98, the same two fields with the same two meanings.
     *
     * A *placeholder* record carries `placeholder_template` (the shared
     * `template_for_placeholder` obj it borrows its shape from) and
     * `placeholder_id`, the item it stands for. A plain item carries only
     * `placeholder_id`, pointing forward at its placeholder. So both directions
     * read straight out of the record and neither needs an index:
     *
     *   1277  Bronze sword   placeholder 14730 / template     -1
     *  14730  "null"         placeholder  1277 / template  14401
     *
     * -1 for both when the cache gives an obj no placeholder, which is most of
     * them — a placeholder exists only for items a bank can hold.
     */
    int placeholder_id;
    int placeholder_template;
    /** 1 when the cache had a record for this id at all. Not the same as
     *  "has a name": every note record is named `null`, because a note takes
     *  its name from the item it stands for. Gating on the name — which is what
     *  this used to do — made every note in the game report as unknown, and an
     *  unknown obj is not stackable, so a stack of 20 notes came out as 1. */
    int known;
    /** Inventory menu ops (config opcodes 35-39) — "Wear", "Wield", "Drop",
     *  "Eat". OPHELD<n> carries the 1-based index into this array, so the
     *  server can act on the verb the player actually clicked. NULL = absent. */
    const char* if_ops[5];

    /*
     * Combat bonuses, straight out of the obj record's own param table.
     *
     * An OldSchool cache really does carry these: param ids 0..11 are the
     * twelve equipment bonuses in the order ToriRSServerCombatParam names them, 14
     * is the attack rate in ticks. Verified against cache.osrs230 — the bronze
     * scimitar (1321) reads slashattack +7, strengthbonus +6, attackrate 4.
     * This is why the mock can compute a real OldSchool max hit without a
     * hand-written bonus table for every item in the game.
     */
    int bonus[12];
    int attackrate;
    /** 0 stab, 1 slash, 2 crush — which bonus a swing with this weapon uses.
     *  Not in the cache; derived from which attack bonus is largest, which is
     *  right for every weapon whose class is unambiguous and harmless for the
     *  rest. A `param=damagetype,N` in a .obj config overrides it. */
    int damagetype;
    /** Weapon/equipment class from the cache record's own `category` field.
     *  It is what the combat interface's `weapon_category` varbit carries, and
     *  therefore what decides which of the ten button layouts the tab builds:
     *  bronze scimitar 21, abyssal whip 150, unarmed 0. */
    int category;
    /** 1 when the record carried any params at all. A tinderbox has none, and
     *  "no params" has to be distinguishable from "all bonuses zero" — the
     *  first is unarmed, the second is a weapon that happens to be bad. */
    int has_params;
};

/** Decode the whole obj config table once. Returns 0 when the cache is absent,
 *  in which case every lookup reports "not wearable" and the mock still runs. */
int
ToriRSServer_ObjInfoLoad(struct RSCache_ServerPack* pack);

struct ToriRSServerKindRecords;
/** The decode half of ToriRSServer_ObjInfoLoad, from records already read
 *  (ids ascending). Returns the records decoded. */
int
ToriRSServer_ObjInfoLoadRecords(const struct ToriRSServerKindRecords* records);

/** The obj table's id-to-slot mapping: its rows are
 *  ToriRSServer_IdSlotsUsed() of it, one per record up to the highest
 *  client-range id plus one per server-only id. */
const struct ToriRSServerIdSlots*
ToriRSServer_ObjInfoSlots(void);

void
ToriRSServer_ObjInfoFree(void);

/** Never NULL: unknown ids report a placeholder name and wearpos -1. */
/**
 * One param off an obj record, as the cache stored it.
 *
 * `sval` is non-NULL exactly when the cache marked the entry a string, and that
 * is not the same question as what the cache's param records *declares* the param's
 * type to be. A caller pushing onto a typed stack must go by the declaration
 * (`ToriRSServer_ContentParamType`), because that is what the script was compiled
 * against; this struct says what is actually there. When they disagree the
 * record is wrong and saying so beats guessing which to believe.
 */
struct ToriRSServerObjParam
{
    int32_t obj_id;
    int32_t key;
    int32_t ival;
    char* sval;
};

/** The param, or NULL when this obj does not carry it. */
const struct ToriRSServerObjParam*
ToriRSServer_ObjParam(int obj_id, int param_id);

/**
 * Overlay one int param onto an obj (rank-1 `.obj` `param=<name>,<value>`).
 * Same contract as `ToriRSServer_LocInfoParamOverlay` — replaces any prior row
 * for (obj_id, param_id) and re-sorts so `oc_param` can find it.
 */
void
ToriRSServer_ObjInfoParamOverlay(int obj_id, int param_id, int value);

/**
 * Overlay an obj's category (rank-1 `.obj` `category=<name>`). Returns 0 when
 * `obj_id` is outside the decoded table, which is a content bug worth reporting.
 *
 * Why an obj needs this and an npc does not: an npc's category can be *stated*
 * in a `.npc` block because that grammar already carries the cache's own fields,
 * while `.obj` accepted `param=` and nothing else — `obj_config_key` answered
 * every other key with "is the cache's to state, ignored". So a grouping the
 * cache does not make was unauthorable, and only that kind: the tool ladders are
 * not the example, because this cache already groups all nine axes under 35 and
 * all eight pickaxes under 67. `gem_necklace` is — no record in cache.osrs239
 * carries a category for it, which is why `pack/<rev>/category.pack` had to allocate
 * one (8212) from the server band, and an allocated id nothing can be assigned
 * to is a name with no members.
 *
 * The id space is `pack/<rev>/category.pack`, shared with npc and loc; 0 is the
 * decoder's "unstated" and is refused rather than stored.
 */
int
ToriRSServer_ObjInfoCategoryOverlay(int obj_id, int category);

const struct ToriRSServerObjInfo*
ToriRSServer_ObjInfo(int obj_id);

/** One past the highest client-range obj id decoded — the exclusive upper
 *  bound on a scan of the client range. Server-only objs (0x01000000 + n) are
 *  past it and reached by id. 0 before `ToriRSServer_ObjInfoLoad`, and 0
 *  without a cache. */
int
ToriRSServer_ObjInfoCount(void);

/**
 * How many obj records carry this category id.
 *
 * The pack's side of the question. `pack/<rev>/category.pack` is a *derived* table —
 * every line is a claim that this cache groups something under that id — and the
 * only way to check a claim like that is to count the group. Zero means a
 * trigger bound to the name can never fire, which is a content bug the tree can
 * see and a runtime cannot.
 */
int
ToriRSServer_ObjCategoryMembers(int category);

/* ------------------------------------------------------------------ */
/* Equipment requirements                                              */
/* ------------------------------------------------------------------ */

/*
 * The levels you need to wear something.
 *
 * A sparse table rather than a field on ToriRSServerObjInfo: about 1,100 of the
 * 33,747 objs have a requirement at all, so eight (stat, level) pairs on every
 * record would cost 2 MB to say "none" 32,000 times.
 *
 * Two sources feed it and neither is sufficient alone — see
 * docs/archive/2026-07/torirs_server_content.md §5:
 *
 *   - cache.osrs239's own params 434/436 and 435/437, read at decode time.
 *     Room for exactly two, and only trustworthy for a *combat* skill: the same
 *     pair states the requirement to *make* a record, so a fire battlestaff
 *     reads Crafting 62 and a wearable obj is not enough to tell the two apart.
 *   - `skill_combat/osrs243/equipment.obj`, which fills in the ~790 the cache is
 *     silent about and can state more than two.
 */
enum
{
    /* Seven is the observed maximum — Void knight gear, and the max capes as
     * Kronos records them. */
    TORIRSSERVER_OBJ_REQUIRE_MAX = 8,
};

struct ToriRSServerObjRequire
{
    int obj_id;
    int count;
    struct
    {
        int stat;
        int level;
    } req[TORIRSSERVER_OBJ_REQUIRE_MAX];
};

/** NULL when the obj has no requirement, which is the overwhelming majority. */
const struct ToriRSServerObjRequire*
ToriRSServer_ObjRequire(int obj_id);

/**
 * Replace an obj's requirements, for the `.obj` config overlay.
 *
 * Replace rather than merge: a config block that names an item is stating the
 * whole requirement for it, the same way an `.npc` block's `hitpoints=` is not
 * added to whatever the cache said. Returns 0 when the table is full or the id
 * is out of range.
 */
int
ToriRSServer_ObjRequireSet(
    int obj_id,
    const int* stats,
    const int* levels,
    int count);

/** How many objs carry a requirement, and how many came from the cache alone.
 *  For ToriRSServer_Pack's report. */
void
ToriRSServer_ObjRequireCounts(
    int* total,
    int* from_cache);

/* ------------------------------------------------------------------ */
/* NPC metadata (torirs_server_npcinfo.c)                                    */
/* ------------------------------------------------------------------ */

struct ToriRSServerNpcInfo
{
    /** Never NULL from ToriRSServer_NpcInfo(); unknown ids report a placeholder. */
    const char* name;
    /** Examine text (config opcode 3, the cache's npc examine text baked into
     *  the record), or NULL: Jagex answers OPNPC6 with it (MESSAGE_GAME 28). */
    const char* desc;
    int combat_level;
    int size;
    /**
     * NpcType.turnspeed (config opcode 103), default 32; 0 = never turns.
     *
     * A client field the server had no reason to read until it turned out the
     * server is what makes turning *happen*: the client only rotates toward a
     * FACE_ENTITY latch, and this end sets that latch every tick an npc is in
     * a player-facing mode. A record that says it does not turn has to be
     * honoured here too, or a fixture npc tracks the player on the wire and
     * only the baked cache stops it on screen.
     */
    int turnspeed;
    /** Menu ops (config opcodes 30-34). "Attack" in one of them is what makes
     *  an npc a valid combat target — the same test the client's minimenu
     *  makes, so the two ends agree without a second attackability list. */
    const char* ops[5];
    /**
     * Config opcode 18 (`dat2_config_npc.c:666`) — the record's own category
     * id, 0 when it states none. The middle rung of the trigger lookup
     * (`SSVM_ProviderGetByTrigger`: exact type, then category, then `_`).
     *
     * A raw cache id, deliberately: content names one through
     * `pack/<rev>/category.pack` and compares, so no name is ever spelled in C.
     * 9,149 of cache.osrs239's 16,292 npc records carry one, 1,585 of those on
     * a record with no name.
     *
     * Two accessors read this field and each is right for its caller.
     * `ToriRSServer_NpcCategory()` states once the -1 that means "no category
     * rung", because 0 is the decoder's "unstated" *and* would be a legal id.
     * `ToriRSServer_NpcInfoRecord()` is the ungated row, for the callers where a
     * nameless multinpc instance still has to answer — `ToriRSServer_NpcInfo()`
     * gates on the record having a name, which is right for player-facing text
     * and wrong here.
     */
    int category;
    /** Same param table as the obj records, same indices. cache.osrs230's
     *  Goblin (3028) reads strengthbonus -15 and five defences of -15. */
    int bonus[12];
    int attackrate;
    int has_params;
    /**
     * NpcType.multiNpc (config opcode 106) — the npc twin of a loc's transform
     * table, decoded into `RSCache_Dat2ConfigNpc.{varbit_id,varp_index,configs}`
     * and thrown away on this side until 2026-09-21.
     *
     * A shell record with `transform_count > 0` is `[reldo]` or
     * `[contact_osman_multi]`: no model, no name and no menu ops of its own,
     * just the switch and the list of variants. `transforms[N]` is the live
     * variant for switch value N and the last entry is the fallback; -1 in a
     * slot means the npc is hidden at that value.
     *
     * Stored above the `name` gate for the same reason `category` is: every
     * record that carries one is nameless, so `ToriRSServer_NpcInfo` hides it.
     * Read it through `ToriRSServer_NpcResolveTransform`.
     */
    int transform_varbit;
    int transform_varp;
    int* transforms;
    int transform_count;
    /** The overhead icons the type carries (config opcode 102, every slot it
     *  states: a sprite group and an index in it, -1 for an empty slot), as
     *  the client reads them (torirs_npctype_from_rscache.c). The headless
     *  client's NPC_HEADICON_SPECIFIC starts from them, as the real client's
     *  does from its NpcType. */
    int head_icon_group[TORIRSSERVER_NPC_HEADICON_SLOTS];
    int head_icon_index[TORIRSSERVER_NPC_HEADICON_SLOTS];
    /** NpcType recolour and retexture source counts (config opcodes 40, 41):
     *  how many colours a typed NPC_INFO customisation block carries for the
     *  type, which the headless client's reader asks. */
    int recolour_count;
    int retexture_count;
};

/**
 * Multinpc resolve for a player's current varp/varbit state — the npc twin of
 * `ToriRSServer_LocResolveTransform`, and the same walk the CLIENT makes in
 * `App_NpctypeResolveMultiId` (`VarPManager_ResolveTransform`, capped at four
 * rungs).
 *
 * Returns the live child id, `base_npc_id` when the record names no shell, and
 * -1 when the selected slot hides the npc. The npc entity in the world keeps
 * the SPAWNED id: this answers only "which record did the CLIENT build its menu
 * from", which is what `p_opnpc` needs to read an op string off a nameless
 * shell (`npc_menu_verb`, torirs_server_scripts.c). It does NOT pick the script
 * a trigger dispatches to — the npc trigger lookup is still keyed on the
 * spawned id, and the child-then-base ladder the loc side has was measured and
 * reverted on 2026-09-21 (see `npc_menu_verb`'s banner for what it cost).
 */
int
ToriRSServer_NpcResolveTransform(
    const struct ToriRSServerPlayer* player,
    int base_npc_id);

/*
 * The category rung for an npc type, or -1 when there is none.
 *
 * Deliberately NOT read off `ToriRSServer_NpcInfo()`. That accessor gates on the
 * record having a *name* — a rule that exists for player-facing text and is
 * right for it — and 1,585 of this cache's 9,149 categorised npc records are
 * nameless (the multinpc instances are all of them). Going through it would
 * answer "no category" for every one of them, silently, which is the exact
 * failure mode the category rung exists to avoid. This reads the decoded row.
 *
 * Zero is the decoder's zeroed-record default and `pack/<rev>/category.pack` never
 * names it, so 0 answers -1 here for the same reason `interaction_category`
 * does it for objs: binding a trigger to "unstated" would match every
 * uncategorised npc in the cache.
 *
 * **Six npc dispatch sites in torirs_server_world.c still pass a literal -1**, and
 * each is this call with the type they already hold. They were left alone
 * because another change owns those lines, not because the rung does not apply
 * to them:
 *
 *   SS_TRIGGER_AI_OPPLAYER1 + op    npc->type
 *   SS_TRIGGER_AI_APPLAYER1 + op    npc->type
 *   SS_TRIGGER_AI_QUEUE1 + n        npc->type
 *   SS_TRIGGER_AI_TIMER             npc->type
 *   SS_TRIGGER_AI_SPAWN             npc->type
 *   SS_TRIGGER_OPNPC1 + n           srv->npcs[slot].type   (the `::talk` cheat)
 *
 * AI_QUEUE3 was the seventh and has been adopted: it is where the reference
 * leans on categories hardest — 16 of `drop tables/`'s 94 `[ai_queue3]` triggers
 * bind to a category — so a -1 there is the difference between those 16 tables
 * existing and never firing. Measured both ways in `ToriRSServer_WorldNpcDied`.
 *
 * `[opnpc*]`/`[apnpc*]` from a real interaction already reach the rung, through
 * `interaction_category()`. Nothing needs to *guard* the remaining six: a
 * category of -1 and a category nothing binds behave identically, so adopting
 * them is additive and cannot change an existing dispatch.
 */
int
ToriRSServer_NpcCategory(int npc_id);

/** How many npc records carry this category id — see
 *  `ToriRSServer_ObjCategoryMembers`, same question one namespace over. */
int
ToriRSServer_NpcCategoryMembers(int category);

/**
 * One param off an npc record, as the cache stored it.
 *
 * Same shape and same rule as `struct ToriRSServerObjParam`: `sval` is non-NULL
 * exactly when the cache marked the entry a string, and that is a different
 * question from what the cache's param records *declares* the param to be. Go by the
 * declaration when choosing a stack, by this when reading the value.
 */
struct ToriRSServerNpcParam
{
    int32_t npc_id;
    int32_t key;
    int32_t ival;
    char* sval;
};

/** The param, or NULL when this npc does not carry it. */
const struct ToriRSServerNpcParam*
ToriRSServer_NpcParam(int npc_id, int param_id);


/** Decode every npc record in the server pack's client-record archives once.
 *  Returns 1, or 0 after a report when the pack holds none or an archive does
 *  not validate — a boot failure (`torirs_server_boot.c`), never a fallback. */
int
ToriRSServer_NpcInfoLoad(struct RSCache_ServerPack* pack);

struct ToriRSServerKindRecords;
/** The decode half of ToriRSServer_NpcInfoLoad, from records already read
 *  (ids ascending). Frees the table first. Returns the records decoded, or -1
 *  when one does not decode. */
int
ToriRSServer_NpcInfoLoadRecords(const struct ToriRSServerKindRecords* records);

/** The npc table's id-to-slot mapping, and the rows it holds: one per id up
 *  to the highest client-range record, plus one per server-only id. */
const struct ToriRSServerIdSlots*
ToriRSServer_NpcInfoSlots(void);
int
ToriRSServer_NpcInfoRows(void);

void
ToriRSServer_NpcInfoFree(void);

const struct ToriRSServerNpcInfo*
ToriRSServer_NpcInfo(int npc_id);

/**
 * 1 when `ToriRSServer_NpcInfo(npc_id)` answers from the decoded table, 0 when it
 * would hand back the "Someone" placeholder.
 *
 * The accessor gates on the record having a *name*, so a nameless record — the
 * multinpc instances are all of them — hides its whole decoded row, params
 * included, from everything seeded through it. The server-band verifier needs
 * that fact out loud: a band value over such a record has nothing on this side
 * to be compared against, which is different from being wrong.
 */
int
ToriRSServer_NpcInfoKnown(int npc_id);

/** How many npc records the cache decoded — the exclusive upper bound on a scan
 *  of the table, the npc side of `ToriRSServer_ObjInfoCount`. 0 before
 *  `ToriRSServer_NpcInfoLoad`, and 0 without a cache. */
int
ToriRSServer_NpcInfoCount(void);

/**
 * The decoded row, or NULL — **without** the name gate `ToriRSServer_NpcInfo` puts
 * in front of it.
 *
 * The gated accessor exists so a name always renders as something, and that is
 * right for the player-facing text it was written for. It is wrong for reading
 * a *field*: 1,585 of the 9,149 cache.osrs239 npc records that carry a category
 * carry no name, and 177 records declare a menu op without one, so a gated read
 * would report "no category" and "no ops" for every one of them — data that is
 * there, hidden by a question nobody asked.
 *
 * Returns NULL when the id is out of range or the cache never loaded, so a
 * caller has one branch rather than a placeholder that looks like a record.
 */
const struct ToriRSServerNpcInfo*
ToriRSServer_NpcInfoRecord(int npc_id);

/* ------------------------------------------------------------------ */
/* loc and struct configs (torirs_server_locinfo.c, torirs_server_structinfo.c)    */
/* ------------------------------------------------------------------ */

/*
 * Two more config tables, for the `lc_*` / `loc_*` reads and `struct_param`.
 *
 * A `struct` record is a param map and nothing else, so struct exposes only
 * params. Loc exposes params plus the three fields the script host asks for by
 * id — name and footprint — because `lc_name`/`lc_width`/`lc_length` name a loc
 * that need not be anywhere near the scene. Everything else about a loc really
 * is the scene's business. The row type is the shared `struct ToriRSServerParamRow`
 * (torirs_server_paramtable.h) rather than a per-table clone of the same four fields.
 */
struct ToriRSServerParamRow;

/** The param, or NULL when this loc does not carry it. */
const struct ToriRSServerParamRow*
ToriRSServer_LocParam(int loc_id, int param_id);

/**
 * Give a loc a param from its server band, and re-sort.
 *
 * `torirs_server_content.c` calls this for every loc band field the register binds
 * to a param (`param = <name>` in `fields/loc.ini`), once, after the pack is read.
 * The record's own params are already in the table by then (`ToriRSServer_LocInfoLoad`
 * runs first in `torirs_server_boot.c`), so a band row overwrites a record row for
 * the same key, which is the direction the server half is defined to win in.
 *
 * The re-sort is here rather than at the call site because the table refuses a
 * lookup while unsorted, and "the overlay left it unsorted" is a failure that
 * would show up as every `loc_param` in the tree reporting "not set".
 */
void
ToriRSServer_LocInfoParamOverlay(int loc_id, int param_id, int value);

/**
 * The loc's display name, or NULL when the record carries none.
 *
 * Borrowed, and valid until `ToriRSServer_LocInfoFree`. `loc_name` / `lc_name` push
 * the reference's `'null'` in the NULL case; 32,161 of cache.osrs239's 62,194
 * records land there.
 */
const char*
ToriRSServer_LocName(int loc_id);

/**
 * The loc's examine text (config opcode 3: the cache's loc examine text,
 * baked into the record), or NULL when it has none. Jagex answers OPLOC6 with
 * it (MESSAGE_GAME 29). Borrowed, valid until `ToriRSServer_LocInfoFree`.
 */
const char*
ToriRSServer_LocDesc(int loc_id);

/**
 * The record's **unrotated** footprint. Writes 1x1 — the decoder's own default
 * — for an id with no override and for an id with no record, so a caller never
 * has to branch on whether the cache loaded.
 *
 * Not the same as `struct ToriRSServerSceneLoc`'s size_x/size_z, which have already
 * been rotated by the placed angle.
 */
void
ToriRSServer_LocFootprint(int loc_id, int* out_width, int* out_length);

/**
 * The loc's category id, or -1.
 *
 * One field, two sources, one accessor, in this order:
 *
 *   1. the record — a `.loc` block's `category=`, resolved through
 *      `pack/<world>/category.pack` (see `ToriRSServerLocDef.category`);
 *   2. the cache's own config opcode 61, on 8,407 of cache.osrs239's 62,194
 *      records;
 *   3. -1.
 *
 * npc needed only source 2 (`ToriRSServer_NpcCategory`) because its categories are
 * 100 % cache-sourced. loc cannot be: **not one of this cache's 776 door records
 * states a category**, and doors are exactly what the reference binds as one
 * (`[oploc1,_door_closed]`). Dropping either source loses half the domain.
 *
 * Ungated on the name for the same reason the npc accessor is: 32,161 of the
 * records carry no name, and those are the ones a group binding exists to reach.
 * 0 is never returned — it is the decoder's "unstated" and `pack/<rev>/category.pack`
 * refuses to name it.
 */
int
ToriRSServer_LocCategory(int loc_id);

/** How many loc records carry this category id, counting the authored overlay
 *  and the cache — see `ToriRSServer_NpcCategoryMembers`, same question one
 *  namespace over, and `ToriRSServer_Pack`'s `validate_categories` is the caller. */
int
ToriRSServer_LocCategoryMembers(int category);

/**
 * Does the config group hold a record for this id? (The reference's
 * `LocTypeValid`.)
 *
 * Reports 0 for everything when the cache is absent, so a caller that wants to
 * degrade rather than abort tests `ToriRSServer_LocInfoCount()` first — see
 * `check_loc_id` in torirs_server_ops_loc.c.
 */
int
ToriRSServer_LocKnown(int loc_id);

/**
 * Does this loc's record state `deferanimchange` (config opcode 90)? 0 for an
 * id with no record, and for everything when the cache is absent.
 *
 * The official client reads it in exactly one place, the zone LOC_ANIM decode
 * (deob Statics, the class250.field3237 branch): when a pending spawn (class69)
 * for the tile and layer holds a loctype with the flag, the sequence is stored
 * on the pending spawn as well as attached to whatever stands there now, so
 * the loc the change is about to place starts on it. Without the flag a loc
 * that stands there takes the sequence and the pending change then replaces
 * it. The zone check `zone_loc_anim_check` (torirs_server_zone.c) asks this.
 */
int
ToriRSServer_LocDefersAnimChange(int loc_id);

/** The param, or NULL when this struct does not carry it. An authored
 *  `.struct` row (ToriRSServer_ContentStructParam) wins over the cache's. */
const struct ToriRSServerParamRow*
ToriRSServer_StructParam(int struct_id, int param_id);

/**
 * The param a `scripts/` `.struct` block states for this struct, or NULL.
 * Owned by torirs_server_content.c (filled by ToriRSServer_ContentLoad, freed by
 * ToriRSServer_ContentFree). Server-only struct ids (bare lines of
 * `pack/<world>/struct.pack`) have no cache record, so this is the ONLY place
 * they exist.
 */
const struct ToriRSServerParamRow*
ToriRSServer_ContentStructParam(int struct_id, int param_id);

/** Decode every loc record in the server pack's client-record archives once.
 *  Returns 1, or 0 after a report when the pack holds none or an archive does
 *  not validate — a boot failure, never a fallback. */
int
ToriRSServer_LocInfoLoad(struct RSCache_ServerPack* pack);

/** Loc `loc_id`'s op `op_num` (1-based) as its pack record states it, a "hidden"
 *  op in its own spelling, or NULL. */
const char*
ToriRSServer_LocInfoOp(
    int loc_id,
    int op_num);

/** How many loc records state at least one op, and the id of the `index`th of
 *  them (ascending) — for the loader that lays them over the scene. */
int
ToriRSServer_LocInfoOpCount(void);

int
ToriRSServer_LocInfoOpLocAt(int index);

void
ToriRSServer_LocInfoFree(void);

int
ToriRSServer_StructInfoLoad(struct RSCache_ServerPack* pack);

void
ToriRSServer_StructInfoFree(void);

/** Records decoded and rows retained, for the tests and the boot line. */
int
ToriRSServer_LocInfoCount(void);

struct ToriRSServerKindRecords;
/** The decode half of ToriRSServer_LocInfoLoad, from records already read
 *  (ids ascending). Frees the tables first. Returns the records decoded, or
 *  -1 when one does not decode. */
int
ToriRSServer_LocInfoLoadRecords(const struct ToriRSServerKindRecords* records);

/** The loc id-to-slot mapping the known/defer bitmaps are indexed by, and the
 *  bits they hold (grown in doubling steps to the highest SLOT, not id). */
const struct ToriRSServerIdSlots*
ToriRSServer_LocInfoSlots(void);
int
ToriRSServer_LocInfoKnownBits(void);

int
ToriRSServer_LocInfoParamCount(void);
/** How many of those rows the band's server-only params added. */
int
ToriRSServer_LocInfoParamOverlaidCount(void);
int
ToriRSServer_LocInfoNameCount(void);
int
ToriRSServer_LocInfoSizeCount(void);
int
ToriRSServer_LocInfoCategoryCount(void);

/** The `index`th (loc id, category) row of the record categories, ascending by
 *  loc id; `index` below `ToriRSServer_LocInfoCategoryCount()`. */
void
ToriRSServer_LocInfoCategoryAt(
    int index,
    int* out_loc_id,
    int* out_category);
int
ToriRSServer_StructInfoCount(void);
int
ToriRSServer_StructInfoParamCount(void);

/* ------------------------------------------------------------------ */
/* Packet capture (selftest only)                                      */
/* ------------------------------------------------------------------ */

/*
 * Records every packet the tick produces, so the selftest can assert on what
 * actually went out rather than only on the state left behind.
 *
 * The hook sits at the top of ToriRSServer_Send, above its `fd < 0` early return —
 * every encoder has already built its payload by then, so all of them become
 * observable without a single encoder changing. Under the selftest there is no
 * cipher either, so the recorded opcode is the plain one.
 */

struct ToriRSServer;
struct SSVM_Provider;
struct SSVM_Env;
struct SSVM_State;
struct ToriRSServerDebug;
struct ToriRSServerDebugHalt;

/*
 * A boolean server flag that is ON unless the environment turns it off —
 * `0`/`no`/`off`/`false` disable; anything else, including unset, leaves it
 * on. Shared by every server-construction site (torirs_server_main.c's two serve
 * loops, torirs_server_embed.c, the selftest's world in
 * torirs_server_world_selftest.c) so a flag like `members_world` defaults the
 * same way regardless of which host built the struct.
 */
int
ToriRSServer_FlagDefaultOn(const char* name);

/*
 * World events (`srv->world_events`): holiday content switched on and off at
 * run time. Whether a holiday is in the build at all is its world's business
 * (a world's script.packsources lists the event's folder; a retired event is a
 * folder left out); this switch is whether an event that is in the build is
 * running. `FromEnv` reads TORIRSSERVER_EVENTS ("halloween2026,
 * xmas2026") into a freshly built server; every construction site calls it
 * beside `members_world`. `Set` switches one name and re-runs the static spawn
 * roster so `.spawn` rows tagged with it stand up or go on this tick; it
 * returns 0 only when the table is full. A name longer than
 * TORIRSSERVER_WORLD_EVENT_NAME - 1 is a caller bug.
 */
void
ToriRSServer_WorldEventsFromEnv(struct ToriRSServer* srv);

int
ToriRSServer_WorldEventOn(
    const struct ToriRSServer* srv,
    const char* name);

int
ToriRSServer_WorldEventSet(
    struct ToriRSServer* srv,
    const char* name,
    int on);

int
ToriRSServer_SplitInit(
    struct SSVM_State* state,
    struct RSCache_Dat2Disk* disk,
    const char* text,
    int max_width,
    int lines_per_page,
    int font_id);
const char*
ToriRSServer_SplitGet(struct SSVM_State* state, int page, int line);
int
ToriRSServer_SplitPagecount(struct SSVM_State* state);
int
ToriRSServer_SplitLinecount(struct SSVM_State* state, int page);
struct SSVM_Script;
struct ToriRSServerNpcDef;

enum
{
    /* 512 was enough while the suite only ran at revision 230; 239 emits more
     * per tick and some stanzas ran the count out. There are ~170 static
     * captures, so this size is paid 170 times over in BSS — raise it for a
     * measured overflow, not on suspicion. */
    TORIRSSERVER_CAPTURE_MAX = 1024,
    TORIRSSERVER_CAPTURE_BYTES = 1024,
};

struct ToriRSServerCapturedPacket
{
    int recipient_pid; /* Allows multi-observer captures to replay one real client stream. */
    int opcode;
    /**
     * Bytes this packet actually carried, which may exceed the `data` this
     * record kept — revision 239's appearance and interface-resync blocks run
     * past 4 KB. `len` is always what is READABLE in `data`; `full_len` is what
     * went on the wire, and `truncated` says the two differ.
     *
     * Recording a cut copy rather than refusing the packet is the point: a
     * refused packet made `overflow` mean "some packet was too big", which
     * invalidated the whole capture and reported as an overflowed buffer
     * holding eighty packets. Absence assertions stay honest because the packet
     * is still in the record; a decoder that runs off the end gets a short read
     * and says so.
     */
    int full_len;
    int truncated;
    /**
     * The packet's CANONICAL name (`PKT_NAME_*`), beside the revision's number
     * for it.
     *
     * `opcode` is what went on the wire and is therefore a different number in
     * every revision this server can speak. The selftest's assertions are
     * written in rev-230 numbers — that is the contract the wire adapter's own
     * note states — so matching on them directly makes every one of them a
     * rev-230-only assertion, and running the suite at revision 239 turned ~190
     * of them red against a server that was behaving correctly.
     *
     * `ToriRSServer_CaptureFind` translates its rev-230 argument through this, so
     * the assertions keep their numbers and stop being about one revision.
     */
    int name;
    /** Nonzero for a control frame (ToriRSServer_SendControl,
     *  net/torirs_control.h): its type. `opcode` is then the escape and `name`
     *  PKT_NAME_NONE -- a control frame has no packet name. */
    int control_type;
    int len;
    uint8_t data[TORIRSSERVER_CAPTURE_BYTES];
};

struct ToriRSServerCapture
{
    struct ToriRSServerCapturedPacket packets[TORIRSSERVER_CAPTURE_MAX];
    int count;
    /** Set when the COUNT ran out and packets were dropped entirely, so a test
     *  cannot silently assert absence against a partial record. An oversized
     *  packet does not set this — it is kept, cut, and flagged per packet. */
    int overflow;
};

void
ToriRSServer_CaptureBegin(
    struct ToriRSServer* srv,
    struct ToriRSServerCapture* capture);
void
ToriRSServer_CaptureEnd(struct ToriRSServer* srv);
void
ToriRSServer_CaptureReset(struct ToriRSServerCapture* capture);

/** Index of the next packet with this opcode at or after `from`, else -1. */
int
ToriRSServer_CaptureFind(
    const struct ToriRSServerCapture* capture,
    int opcode,
    int from);

/** The same search by canonical `PKT_NAME_*`, for an assertion that should mean
 *  the packet rather than one revision's number for it. */
int
ToriRSServer_CaptureFindNamed(
    const struct ToriRSServerCapture* capture,
    int pkt_name,
    int from);

/** True when the canonical `pkt_names` all appear in order — the
 *  revision-independent form of `ToriRSServer_CaptureHasSequence`. */
int
ToriRSServer_CaptureHasSequenceNamed(
    const struct ToriRSServerCapture* capture,
    const int* pkt_names,
    int count);

/** True when `opcodes` all appear in order. Other packets may interleave. */
int
ToriRSServer_CaptureHasSequence(
    const struct ToriRSServerCapture* capture,
    const int* opcodes,
    int count);

/* ------------------------------------------------------------------ */
/* Game state                                                          */
/* ------------------------------------------------------------------ */

/** Per-slot keyed ints for `inv_setvar` / `inv_getvar` (LostCity commented
 *  signatures). Key is an obj id; empty keys are -1. Cleared when the slot is. */
enum
{
    TORIRSSERVER_ITEM_VAR_MAX = 4
};

struct ToriRSServerItem
{
    int obj_id; /* -1 = empty slot */
    int count;
    int32_t var_key[TORIRSSERVER_ITEM_VAR_MAX];
    int32_t var_val[TORIRSSERVER_ITEM_VAR_MAX];
};

/*
 * One registered container. The registry itself is torirs_server_container.h; the
 * struct is here because `struct ToriRSServerPlayer` embeds a table of them and
 * torirs_server_container.h cannot be included ahead of `struct ToriRSServerItem`.
 *
 * A row is what `container_for` used to be a `case` of. Everything that made
 * the three-case version wrong is a *field* here — where the items live, who
 * owns them, how "changed" is recorded, what the container paints into — so a
 * fourth container is a registration rather than a fourth branch.
 */
struct ToriRSServerContainer
{
    /** 0 for a free row. A zeroed player struct is therefore an empty table,
     *  which matters because `ToriRSServer_WorldPlayerInit` memsets one. */
    uint8_t used;
    /** TORIRSSERVER_CONTAINER_PLAYER / _WORLD. The whole reason resolve does not
     *  take `active_player`: a shared container has no player to ask. */
    uint8_t owner_kind;
    /** The registry calloc'd `items` and must free it. 0 for an adopted array
     *  belonging to the player struct or to ToriRSServer_Bank. */
    uint8_t owns_items;
    /** Dirty is a 32-bit per-slot mask rather than a whole-container flag.
     *  Decided at registration from `slots`, because UPDATE_INV_PARTIAL can
     *  only address 32 of them — 304 of the cache's 1026 invs are larger. */
    uint8_t per_slot;
    /** A write to this container changes how its owner looks, so it also sets
     *  TORIRSSERVER_PMASK_APPEARANCE. True of the worn container and nothing else. */
    uint8_t appearance;
    /** How many entries in `listeners` are live, and how many it has room for. */
    uint16_t listener_count;
    uint16_t listener_capacity;

    int32_t inv_id;
    int32_t slots;
    struct ToriRSServerItem* items;

    /** The player this row belongs to, for TORIRSSERVER_CONTAINER_PLAYER rows; NULL
     *  for a world row. Never a copy: `players[]` is a fixed array that is
     *  neither compacted nor moved (see its comment). */
    struct ToriRSServerPlayer* owner;

    /*
     * Dirty state, in one of two places.
     *
     * `*_ref` is set when the flag predates the registry and something outside
     * it still reads the original — `player->inv_dirty` feeds the appearance
     * path and two selftests, `bank.dirty` feeds ToriRSServer_BankFlush. NULL means
     * the row owns its own, which is the case for every container registered
     * from here on. Access goes through the accessors in torirs_server_container.h,
     * so no self-referential pointer is ever stored in the row.
     */
    uint32_t* slot_dirty_ref;
    int* dirty_ref;
    uint32_t slot_dirty_own;
    int dirty_own;

    /*
     * Components listening to this inv — LostCity's `Player.invListeners`,
     * scoped to the row. `inv_transmit` appends; `inv_stoptransmit` removes by
     * component. One inv may paint two panels at once (worn tab + equipment
     * stats); a single `component` field overwrote the login binding and left
     * unequips with no UPDATE_INV after the stats screen closed.
     *
     * `first_seen` is per listener: a new bind gets a full update immediately,
     * without forcing every other listener to re-send.
     *
     * `player` distinguishes viewers because a component id is local to one
     * client: `(300<<16)|16` (shopmain:items) is the same numeric id on every
     * client. That is true for world rows and for a private row exposed
     * read-only to another player, such as a Costume Room collection. The row's
     * `owner` answers who owns the items; this field answers who sees them.
     */
    /*
     * Heap, grown on demand and freed with the row: a player row has one to
     * three listeners, while a shop row has one (component, player) pair per
     * player who has it open, so a fixed array was either 256 bytes on every
     * row or a 17th shopper refused.
     */
    struct ToriRSServerContainerListener
    {
        int32_t component;
        uint8_t first_seen;
        /** An enum ToriRSServerInvCopy. */
        uint8_t other_inventory;
        struct ToriRSServerPlayer* player;
    }* listeners;
};

/*
 * One obj on the floor.
 *
 * A *spawn* (from the content tree's map squares) respawns after it is taken;
 * a drop does not, and expires instead. That is LostCity's distinction between
 * a static obj and a dynamic one, and it is the whole reason both fields exist.
 */
enum ToriRSServerGroundOwner
{
    /** A map spawn, or anything content put down for nobody in particular. */
    TORIRSSERVER_GROUND_OWNER_NONE = 0,
    /** Dropped by, or looted for, one account (`owner_name37`). */
    TORIRSSERVER_GROUND_OWNER_PLAYER,
    /** Loot from an npc more than one player was credited with killing: no
     *  ironman may have it, the killer included. */
    TORIRSSERVER_GROUND_OWNER_CONTESTED
};

struct ToriRSServerGroundObj
{
    int active;
    int obj_id;
    int count;
    int x, z, level;
    /** Tick this obj vanishes; -1 for a spawn, which stays forever. */
    int despawn_tick;
    /** Tick a taken spawn comes back; -1 when not waiting. */
    int respawn_tick;
    /** 1 when this came from a map square rather than from a drop. */
    int is_spawn;
    /*
     * Bumped every time this slot becomes a *different* obj — a fresh drop
     * claiming it, or a taken spawn coming back.
     *
     * One reader: `ToriRSServer_WorldObjHandle`, which is how a running script
     * holds the obj it is acting on. The reference holds a direct `Obj`
     * reference, so an `obj_takeitem` resumed after a `p_delay` cannot take
     * somebody else's drop; here the handle is an index into a 256-slot array
     * that is reused, and an index alone would resolve to whatever landed in
     * the slot meanwhile. See torirs_server_ops_obj.c.
     */
    int generation;
    /** Player id allowed to see/take this drop during its private window, or -1. */
    int receiver_pid;
    /** Tick the private window ends and the drop becomes public, or -1. */
    int public_tick;
    /*
     * Who the obj belongs to, which outlives the private window above: a drop
     * that has gone public to SEE is still somebody's to an ironman, who may
     * take only what is unowned or their own. Keyed on the account name rather
     * than the pid, because a pid is reused by the next login and a relog
     * must not make a player's own drop a stranger's.
     */
    enum ToriRSServerGroundOwner owner_kind;
    /** The owning account when `owner_kind` is TORIRSSERVER_GROUND_OWNER_PLAYER. */
    int64_t owner_name37;
    /* `sent` was here, for the same reason `ToriRSServerNpc.tracked` was: whether a
     * client has been told is a fact about the client. The per-client answer is
     * `ToriRSServerPlayer.loaded_zones` now — see torirs_server_zone.h on why "does this
     * client hold that zone" replaced "has this client seen that obj". */

    /** Packed zone index **plus one** — 0 means "filed nowhere". Maintained by
     *  `ToriRSServer_ZoneSyncObjs`; see `refile` for why it is offset. */
    int zone_index;
};

/**
 * Which queue a `ToriRSServerQueued` belongs to.
 *
 * `PlayerQueueType` in the reference, minus SOFT, which the reference declares
 * and never uses — a kind nothing can put in the queue is a branch no test can
 * reach.
 *
 * NORMAL, LONG, WEAK and STRONG live in one array where the reference keeps
 * `queue` and `weakQueue` as two lists; the kind is what the drain splits on,
 * and the only observable difference between them is *when they are cleared* —
 * see `ToriRSServer_WorldCloseModal` (WEAK) and `ToriRSServer_ScriptsProcessQueues`
 * (STRONG).
 *
 * ENGINE is the exception and lives in `ToriRSServerPlayer.engine_queue`, because
 * the reference keeps it apart too and the separation is load-bearing rather
 * than stylistic: `clearqueue` must not be able to cancel a zone trigger, and
 * an engine entry's delay is forced to 0 rather than taken from content.
 */
enum ToriRSServerQueueKind
{
    TORIRSSERVER_QUEUE_NORMAL = 0,
    /** `longqueue` — like NORMAL, plus a logout action. */
    TORIRSSERVER_QUEUE_LONG,
    /** `weakqueue` — discarded whenever a modal closes. */
    TORIRSSERVER_QUEUE_WEAK,
    /** `strongqueue` — closes whatever modal is up before the drain, so its own
     *  entry passes the access check on the tick it is due. */
    TORIRSSERVER_QUEUE_STRONG,
    /** The zone family. Engine-produced, delay always 0, drained after the
     *  timers from its own array. Content cannot put one here. */
    TORIRSSERVER_QUEUE_ENGINE
};

/** A script waiting for its delay to run out. */
struct ToriRSServerQueued
{
    int active;
    int script_id;
    /** Ticks remaining. Decremented once per tick — unconditionally, as the
     *  reference does, so an entry that came due while the player was busy
     *  fires the moment access returns rather than restarting its wait. */
    int delay;
    /** The script's arguments. `queue` states one; `queue*` states as many as
     *  the target script declares, which is why this is an array — the
     *  reference's QUEUEVARARG passes a whole list and `[queue,combat_damage_player]
     *  (npc_uid $nid, int $damage)` is the shape that needs it. `arg` is
     *  `args[0]`, kept as a name because most callers state exactly one. */
    int32_t args[TORIRSSERVER_QUEUE_ARG_MAX];
    int argc;
    /** Engine queue only: the order it was queued in (`engine_queue_seq`).
     *  The reference's engine queue is a list drained head to tail; the slots
     *  here are reused, so the drain goes by this instead of by index. */
    uint32_t seq;
    /** enum ToriRSServerQueueKind. */
    int kind;
    /** LONG only: `^accelerate` (0) means "run it early when the player logs
     *  out"; `^discard` (1) means a logout may leave it behind. Every other
     *  queued entry holds a logout back (`phase_logouts`). */
    int logout_action;
    /** The client cycle the projectile this entry's hit rides lands on, or 0;
     *  see `ToriRSServer_ProjectileLandCycleFor`. */
    int splat_land_cycle;
    /** 1 when an npc's own turn armed this entry (`[ai_*]`: an npc's swing
     *  delivered through the player's `[queue,combat_damage_player]`), else
     *  0. Its `damage` on the player is then that npc's hit -- the tick log
     *  names the npc and the hit closes the chat box -- although the script
     *  runs as the player's own. A player's own script hurting itself (a
     *  ruby bolt's Blood Forfeit, an overload) leaves it 0. */
    int armed_on_npc_turn;
};

/** Whether a timer runs while the player is busy. */
enum ToriRSServerTimerType
{
    /** `settimer` — needs access, and runs *with* protected access. */
    TORIRSSERVER_TIMER_NORMAL = 0,
    /** `softtimer` — runs while busy, and without protected access. */
    TORIRSSERVER_TIMER_SOFT
};

/** A script that re-runs on an interval. */
struct ToriRSServerTimer
{
    int active;
    int script_id;
    int interval;
    /** The world tick the timer was last armed or fired at — **absolute**, not
     *  a countdown. That is what `gettimer` returns, so a relative counter here
     *  would make the opcode unimplementable rather than merely different. */
    int clock;
    /** enum ToriRSServerTimerType. */
    int type;
};

/** One queued tile of movement, in absolute tile coordinates. */
struct ToriRSServerStep
{
    int16_t x;
    int16_t z;
};

/* ------------------------------------------------------------------ */
/* Interactions                                                        */
/* ------------------------------------------------------------------ */

/*
 * What the player is trying to do to something, and how far away it still is.
 *
 * Before this existed, every op handler walked *and* acted in the same call —
 * `handle_opobj` queued a route to the tile and emptied the ground pile in the
 * same breath, with a comment admitting "the mock has no interaction model, so
 * the player arrives instantly in game terms". That is wrong in a way that is
 * invisible until it matters: a player could take an obj from across Lumbridge,
 * and no `[ap*]` trigger could ever fire, because "at range" was not a state
 * the server could be in.
 *
 * The model is LostCity's. An interaction is latched by the packet handler and
 * resolved in the player's phase, once per tick, until it completes or is
 * replaced:
 *
 *   - within `ap` range  -> run [apnpc<n>] / [aploc<n>] / [apobj<n>]. If content
 *                           bound one, that is the whole interaction and the
 *                           player never closes the distance. This is how
 *                           ranged and magic attacks, and "Talk-to" from two
 *                           tiles away, are expressed.
 *   - adjacent           -> run [opnpc<n>] / [oploc<n>] / [opobj<n>], then —
 *                           only for the kinds that still have one, a list that
 *                           shrinks (§3.18) — the engine's own verb handling if
 *                           nothing was bound. [opobj<n>] has none: a miss is
 *                           `Player.defaultOp`, the message and nothing else.
 *   - otherwise          -> keep walking, try again next tick.
 *
 * Resolution is also attempted immediately by the handler, so clicking a thing
 * you are already standing next to acts on the tick the click arrives rather
 * than the one after — which is both what the reference does and what stops
 * every existing test from having to learn about ticks.
 */
enum ToriRSServerInteractionKind
{
    TORIRSSERVER_INTERACT_NONE = 0,
    TORIRSSERVER_INTERACT_NPC,
    TORIRSSERVER_INTERACT_LOC,
    TORIRSSERVER_INTERACT_OBJ,
    /**
     * Another player — `[applayer<n>]` / `[opplayer<n>]`.
     *
     * Reached from a click on another player (OPPLAYER1..5) and from `p_opplayer`
     * (LostCity `PlayerOps`: `setInteraction(SCRIPT, activePlayer2, APPLAYER1 +
     * op)`). Player-versus-player is the one pairing whose line of sight became
     * **symmetric** in 2019, and this is the kind that selects it
     * (`ToriRSServer_SceneApproachedPvp`).
     *
     * Op 3 is Follow, and it is the engine's: it runs no trigger, and it lasts
     * until the player does something else or the target is gone
     * (`ToriRSServer_WorldInteractionIsFollow`).
     */
    TORIRSSERVER_INTERACT_PLAYER,
};

struct ToriRSServerInteraction
{
    enum ToriRSServerInteractionKind kind;
    /** 1-based op index, as the OP<thing><n> packet numbered it. */
    int op;

    /** Pathing-entity slot: the npc slot for TORIRSSERVER_INTERACT_NPC, the player
     *  slot for TORIRSSERVER_INTERACT_PLAYER. Revalidated every tick — an npc can die
     *  or have its slot reused, and a player can log out, while the mover is
     *  still walking over. */
    int npc_slot;
    /** The npc type / loc id / obj id / target player's pid this interaction was
     *  started against, so a slot that changed underneath is detected rather
     *  than acted on. */
    int target_id;
    /** Life/login/object generation captured with the slot-backed target.
     * Zero is reserved for target kinds without a reusable runtime slot. */
    uint32_t target_generation;

    /** South-west tile of the target, and its footprint. A 3x3 npc is reachable
     *  from further out than a 1x1 one, so the range test is against the
     *  rectangle rather than against a point. */
    int x, z, level;
    int size_x, size_z;

    /** The ap trigger has been tried and nothing was bound, so only the
     *  adjacent form is left. Without this the ap lookup runs every tick of a
     *  long walk. */
    int ap_tried;

    /**
     * How far away the `[ap*]` trigger fires, and whether the script asked.
     *
     * `p_aprange(N)` is content saying "I am not finished — call me again when
     * I am within N", and it is how a ranged action states its own reach: the
     * combat scripts open with it, so an attack from ten tiles resolves at the
     * weapon's range rather than by walking into melee. The reference resets
     * both to (10, false) on every `setInteraction`/`clearInteraction`
     * (`PathingEntity.ts:541`), which is what `TORIRSSERVER_AP_RANGE_DEFAULT` is.
     *
     * `ap_range_called` is what stops the interaction from being cleared after
     * the trigger ran: an ap script that called `p_aprange` did NOT act, so the
     * walk has to continue and the trigger has to be allowed to fire again.
     * Without it the first `p_aprange` looks like a completed interaction and
     * the attack silently never happens.
     */
    int ap_range;
    int ap_range_called;

    /**
     * Latched by a script (`p_opnpc`): a fight's re-arm after a swing, the
     * ranged loop, auto-retaliation. Such an interaction waits while a chat box
     * is up and fires once it closes: index 4555, Torag's hammers swing every 4
     * ticks ([3371], [3375], [3379]), a level-up box [3381], no swing [3383],
     * the next swing [3387] on the tick the box closed; across the 689 boxes
     * recorded none stayed up over a tick the recorder swung on
     * (docs/rsprox-analysis/levelup/README.md, "In a fight"). 0 for a client's
     * own click (ToriRSServer_WorldInteractionSet).
     */
    int scripted;

    /**
     * "Use <this item> on it" rather than "do op <n> to it".
     *
     * A use-on click is an interaction like any other — it latches, it walks,
     * and it acts on arrival — but it resolves to a *different* trigger: the
     * `u` form, `[aplocu]`/`[oplocu]`, which carries no op number at all. So
     * this selects the trigger rather than changing what the walk does, and
     * `op` is meaningless while it is set.
     *
     * The item itself is NOT here. It is `last_useitem`/`last_useslot` on the
     * player, because that is how the script reads it and because the trigger's
     * subject is the *target*, not the item — see the header comment on
     * `ToriRSServer_ScriptsRunOpheldu`.
     */
    int use_on;

    /**
     * "Cast <this spell> at it" — the `t` form, `[apnpct]`/`[opnpct]`. The spell's
     * component uid, or 0 for an interaction that is not a cast.
     *
     * The spell *is* here, where `use_on`'s item deliberately is not, and the
     * difference is which one the trigger is keyed by. A use-on resolves against
     * the target (`[aplocu,door]`), so the item is only ever data the script
     * reads. A cast resolves against the **spell**: the reference writes
     * `[apnpct,magic:wind_strike]`, one script per spell, and never matches on
     * the npc at all. So this is the trigger's subject, and it has to travel with
     * the interaction rather than sit in a `last_*` latch that the walk could
     * outlive.
     *
     * `op` is meaningless while it is set, as with `use_on`.
     */
    int spell;
};

enum
{
    /**
     * How far away `[ap*]` triggers fire.
     *
     * LostCity lets a script declare its own with `.aprange`, which needs a
     * per-script field the compiler does not carry yet; until it does, this is
     * the reference's default for a script that does not say.
     */
    TORIRSSERVER_AP_RANGE_DEFAULT = 10,
    /*
     * LostCity's `npcmode` numbering, which the compiler already seeds as
     * builtin symbols (`SSC_SymbolsSeedBuiltins`). Restated here rather than
     * shared, because the compiler's table is the *language's* and this is the
     * engine's reading of it — the day a mode is added, one of the two moving
     * without the other should be a mismatch somebody notices, not a silent
     * renumber.
     */
    TORIRSSERVER_NPCMODE_NULL = -1,
    TORIRSSERVER_NPCMODE_NONE = 0,
    TORIRSSERVER_NPCMODE_WANDER = 1,
    TORIRSSERVER_NPCMODE_PATROL = 2,
    TORIRSSERVER_NPCMODE_PLAYERESCAPE = 3,
    TORIRSSERVER_NPCMODE_PLAYERFOLLOW = 4,
    TORIRSSERVER_NPCMODE_PLAYERFACE = 5,
    TORIRSSERVER_NPCMODE_PLAYERFACECLOSE = 6,
    TORIRSSERVER_NPCMODE_OPPLAYER1 = 7,
    TORIRSSERVER_NPCMODE_OPPLAYER5 = 11,
    TORIRSSERVER_NPCMODE_APPLAYER1 = 12,
    TORIRSSERVER_NPCMODE_APPLAYER5 = 16,
};

/** Index 6 of the client's turn-angle table {768,1024,1280,512,1536,256,0,1792}:
 *  angle 0, due south, which is the resting facing the game gives an npc. */
#define TORIRSSERVER_FACE_SOUTH 6

/*
 * One entity's own random streams.
 *
 * The world used to have ONE stream (`srv->rng`, plus the script VM's single
 * java.util.Random state), and every npc's wander roll drew from it each tick
 * in processing order. So one more npc anywhere -- a quest's spawn row, an
 * `[ai_timer]` ambience -- consumed draws every tick, and every other npc's
 * walk, every fight and every scripted roll in the world fell differently.
 * Bisected three times in parity3a/3b (seam28 per_entity_random_streams):
 * Death Plateau's soldier ambience sent Bob the cat out of reach in A Tail of
 * Two Cats, the Gnome Exam's archaeological expert turned four other quests'
 * tests and ten goblin-combat selftest rows red, and Temple of Ikov's Lucien
 * spawns did the same to Bob again.
 *
 * Now each npc and each player owns its draws. An npc is seeded from STABLE
 * identity -- its spawn tile, plane and type (and its ordinal among npcs
 * stood up on the same key) -- never from its pool slot, because a slot index
 * shifts when a spawn row is added and would bring the coupling straight
 * back. A player is seeded from its account name (`name37`). The world keeps
 * `ToriRSServer.world_random` only for draws with no entity.
 *
 * Determinism is THIS engine's test affordance, not a parity fact: LostCity
 * draws every one of these from `Math.random` (engine/src/engine/entity/Npc.ts
 * 700-734 for the wander roll, whose SHAPE -- 1/8 per tick, round(u*2r - r)
 * per axis -- is unchanged here). What the streams buy is that a test that
 * reads one npc's walk or one fight reads the same thing however many other
 * npcs the content tree stands up.
 *
 * `engine` is the xorshift32 the C side rolls (wander, roam stagger, a stacked
 * step-off, map_findsquare). `script` is the java.util.Random LCG state the
 * VM's `random`/`randominc` advance: torirs_server_scripts.c swaps it into
 * `SSVM_Env.rng` for exactly as long as a script of this entity runs.
 */
struct ToriRSServerRandomStream
{
    uint32_t engine;
    uint64_t script;
    /** 0 until seeded. A player's streams are seeded lazily, on first use,
     *  because its name arrives after the slot is cleared. */
    uint8_t seeded;
};

struct ToriRSServerNpc
{
    int active;
    /** Set the instant this npc is despawned (`ToriRSServer_WorldNpcFree`);
     *  cleared by `ToriRSServer_WorldNpcReap` once every player's NPC_INFO for
     *  this tick has already reported it gone. `npc_spawn`'s free-slot scan
     *  treats this exactly like `active` — a slot cannot be handed to a new
     *  npc while a client might still resolve it as the old one. See
     *  docs/archive/2026-08/torirs_server_npc_slot_reap.md. It is also why a script's READS
     *  of its bound npc (`npc_coord` ...) still answer after `npc_del` for
     *  the rest of the tick: the slot is still the removed npc's last state
     *  (`active_npc_readable`, torirs_server_scripts.c). */
    uint8_t pending_free;
    /** Bumped whenever this pool slot becomes a different NPC. */
    uint16_t generation;
    int type;
    /**
     * The type this npc was stood up as — the reference's `Npc.origType`, and
     * the form a timed `npc_changetype` goes back to.
     *
     * `type` alone cannot answer that: it is the CURRENT form, so by the time
     * the timer fires the original is gone. Written once, at spawn, and
     * deliberately never by `npc_changetype` — a chain of transformations all
     * unwind to the same record, which is what content expects. The rock crab
     * is the clearest case: `horror_rockcrab_inactive` is a rock, and every
     * activation is "be a crab for 1000 ticks, then be a rock again".
     */
    int spawn_type;
    /**
     * Ticks left before this npc reverts to `spawn_type`, or 0 for "this form
     * is permanent".
     *
     * `npc_changetype(<type>, <duration>)` has always taken the duration —
     * engine.rs2 declares it and every caller passes one — but it used to be
     * popped and dropped, so a transformation the content meant to be temporary
     * lasted for the life of the npc. A shorn sheep never grew its wool back, a
     * rock crab never became a rock again, and a cured Mort'ton local stayed
     * cured. `^max_32bit_int` is content's way of saying "never", and a
     * countdown holds it without the overflow the loc revert table had to
     * learn about (see `loc_reverts`).
     */
    int changetype_delay;
    int x, z, level;
    int spawn_x, spawn_z, spawn_level;
    /*
     * Observation coordinates, exactly as `struct ToriRSServerPlayer` carries
     * them and for exactly the same reason (docs/archive/2026-08/sailing_coverage.csv SAIL-50).
     *
     * An npc standing on a vessel deck stands in the map-instance pool,
     * hundreds of squares off the real map. Before these existed
     * `ToriRSServer_NpcViewDeltas` measured raw x/z against a player's raw x/z,
     * so a deckhand two tiles from a shore player read as a hundred-tile gap
     * and NPC_INFO never mentioned it: the boat sailed past with an empty deck.
     *
     * `obs_*` is the deck tile projected through the hull transform into root
     * coordinates, and it is the frame the entity streams measure in — theirs
     * against the observer's, never one against the other. For every npc not on
     * a deck it is simply x/z/level, which is what keeps a vessel-free world
     * byte-identical to the pre-sailing encoder.
     */
    int obs_x;
    int obs_z;
    int obs_level;
    /** obs - own; all three zero for an npc not standing on a deck. */
    int obs_off_x;
    int obs_off_z;
    int obs_off_level;
    /**
     * Did the projection move independently of this npc's own feet?
     *
     * The v5 high-resolution section describes a tracked npc as WALK STEPS, so
     * the client's copy advances by the steps we send and by nothing else. Three
     * things move a deck npc's projection with no step to describe it: the hull
     * sailing, the hull TURNING (a deck-local step at a non-cardinal heading is
     * not a cardinal root step — the offset changes, so this catches it), and
     * boarding or leaving a deck. All of them are funnelled into the one thing
     * the section can say, the same funnel `tele` already uses: remove, and
     * re-add at the projected tile in the same packet.
     *
     * Costs what the player flag costs — a hull under way re-adds its deck npcs
     * every tick, which reads as a snap rather than a glide from the shore. The
     * real client's answer is to report deck entities inside the BOAT's world
     * view and let its transform carry them; that is a later phase's shape.
     */
    int obs_jumped;
    int wander_radius;
    /** The player this runtime npc belongs to. `owner_gen == 0` is unowned;
     *  the generation makes a reused pid fail closed instead of transferring
     *  a familiar to whoever logged into the vacated slot. */
    int owner_pid;
    uint32_t owner_gen;
    /**
     * The player a player-facing `mode` is being held against — the reference's
     * `PathingEntity.target`, narrowed to the only kind of target this mode
     * field can carry.
     *
     * `mode_target_gen == 0` is unbound, same convention as `owner_gen` and for
     * the same reason: pid 0 is a real player, so the generation is what makes
     * a recycled slot fail closed rather than silently re-aiming a standing
     * mode at whoever logged into it.
     *
     * Without this the mode machine asked `srv->active_player` whose turn it
     * was, in a phase where it is nobody's. With one player that reads
     * correctly by accident; with two, an npc mid-conversation with player A
     * measures its range against player B, decides the conversation partner
     * walked off, and resumes wandering away from the person reading its
     * dialogue.
     */
    int mode_target_pid;
    uint32_t mode_target_gen;
    /** Entity poison state. Source identity is generation-guarded so a
     * recycled player slot cannot receive credit for an old poison timer. */
    int poison_severity;
    int poison_clock;
    int poison_source_pid;
    uint32_t poison_source_gen;
    /** Entity venom: the damage of the NEXT venom hit, 0 when not envenomed.
     * Shares `poison_clock` and the poison source: "Monsters cannot be
     * envenomed and poisoned at the same time" (wiki Venom), so one clock and
     * one attacker describe whichever of the two the npc carries. */
    int venom_damage;
    /** Stat regeneration, the reference's `Npc.processRegen`: every
     * `regen_interval` turns each level steps one toward its base. The
     * interval is 0 on a fresh npc, so its first turn regenerates and loads
     * the type's rate -- LostCity's own order. */
    int regen_clock;
    int regen_interval;
    /** Index into the content roster (`ToriRSServer_ContentNpcSpawns`) when this
     *  npc is the world standing one of its spawns up, and -1 when content
     *  npc_added it. Only the first kind is retired when the window moves; an
     *  npc a script created is that script's to remove. */
    int static_spawn;
    /** The content block this npc was spawned from, or the engine defaults.
     *  Never NULL on an active npc; owned by torirs_server_content.c. */
    const struct ToriRSServerNpcDef* def;
    /** RSMod/xrsps parity: idle NPCs try to roam every 15-30 ticks. */
    int next_roam_tick;
    /** This npc's own draws -- see `struct ToriRSServerRandomStream`. Seeded
     *  by `npc_spawn` from the spawn tile and type, never the slot. */
    struct ToriRSServerRandomStream random;

    /** Packed zone index **plus one** — 0 means "filed nowhere". Maintained by
     *  `ToriRSServer_ZoneSyncNpcs`, which reconciles rather than hooks because an
     *  npc's tile is written from five places. See `refile` in torirs_server_zone.c.
     *
     *  Named `zone_filed` rather than `zone_index` since players joined the map:
     *  a player has both, they mean opposite things, and two fields with one
     *  name across two structs is how the wrong one gets used. */
    int zone_filed;

    /** Filled in by the tick, consumed by the encoder, then cleared. */
    int step_dir; /* -1 when the npc did not move this tick */
    /**
     * The SECOND tile of a two-tile tick — the npc half of the player's
     * `move_dirs[1]`, and `PathingEntity.runDir` in the reference.
     *
     * NPC_INFO's tracked section has always had the op for it (update type 2,
     * two 3-bit directions; `3rd/rsprot/streams/info_rs_blocks.c` decodes it and
     * `World_NpcPathPushStep(WORLD_PATHSTEP_RUN)` applies it), but nothing on
     * this side ever set it, because every npc mover took exactly one step.
     * `playerfollow` needs two: a follower that walks cannot keep up with an
     * owner who runs, and a summoning familiar left behind one tile per tick is
     * across the region by the time its owner stops.
     *
     * -1 when this tick was a single step or none. Only `playerfollow` fills it
     * — combat pursuit deliberately does not, because outrunning a monster is
     * the mechanic.
     */
    int run_dir;
    /**
     * Tiles this npc takes off its queued route per tick: 0 walks, 1 runs.
     *
     * `Npc.defaultMoveSpeed()` in the reference returns `MoveSpeed.WALK` and
     * nothing ever changes it, so every LostCity npc walks. OldSchool bosses
     * do not: the Pestilent Bloat walks above 60% health, RUNS between 40% and
     * 60%, and alternates below 40% on every attack made against it. Which
     * band means which speed is content's business (`tob_bloat.rs2`); this is
     * only the switch, written by `npc_setmovespeed`.
     *
     * Read by the noMode waypoint drain in `advance_npcs`, which is the mover
     * `npc_walk` feeds. The wander and combat movers ignore it deliberately:
     * a roaming npc has no reason to sprint, and outrunning a monster in
     * pursuit is the mechanic (see `run_dir` above).
     *
     * 2 CRAWLS: one tile every second tick, sent as NPC_INFO's crawl step
     * (update type 2, traversal bit 0, one direction) so the client draws it
     * at half pace. Jagex's Crondis crocodiles crawl to the palm a tile every
     * 2 ticks (docs/rsprox-analysis/toa/crondis.md).
     */
    int move_speed;
#define TORIRSSERVER_NPC_SPEED_WALK 0
#define TORIRSSERVER_NPC_SPEED_RUN 1
#define TORIRSSERVER_NPC_SPEED_CRAWL 2
    /** Crawling: ticks to rest before the next tile (0 steps on this tick). */
    int crawl_wait;
    /** This tick's `step_dir` was a crawl step; cleared with `step_dir`. */
    int step_crawl;
    /**
     * Which way the npc is FACING, in the same 0..7 space as `step_dir`
     * (0 NW, 1 N, 2 NE, 3 W, 4 E, 5 SW, 6 S, 7 SE).
     *
     * Separate from `step_dir` because it outlives a tick: `step_dir` is -1
     * whenever the npc stood still, and an npc that stops does not turn back to
     * face where it started. This is the value NPC_INFO's low-resolution add
     * carries, and the client applies it only when the npc is NEW -- so it is
     * the orientation the npc is drawn with from the moment it enters view, and
     * nothing later corrects it.
     *
     * Seeded to TORIRSSERVER_FACE_SOUTH rather than 0, which is not a detail: the
     * client's turn-angle table is {768, 1024, 1280, 512, 1536, 256, 0, 1792},
     * so index 0 is NORTH-WEST and index 6 is the south the game treats as the
     * resting direction. Every npc spawned with 0 faces diagonally away.
     */
    int face_dir;
    /**
     * This tick moved the npc somewhere its steps cannot explain — the npc half
     * of `place_dirty`, and `PathingEntity.tele` in the reference.
     *
     * NPC_INFO's tracked section has four movement ops: nothing, one step, two
     * steps, remove. None of them can say "is now over there", so a teleport
     * *is* a remove, and the entering-view scan re-adds the npc at its new tile
     * in the same packet. Without it every client that already holds the npc
     * keeps drawing it where it was, forever: the server routes clicks to the
     * real tile, so the npc answers from somewhere other than where it is
     * standing. Patrol's stuck-teleport made Hans the usual victim.
     *
     * Set only by `ToriRSServer_WorldNpcTeleport`, read only by the encoder, and
     * cleared in phase 11 beside `masks` — for the same reason `masks` is
     * cleared there rather than in the encoder: every observer's NPC_INFO has to
     * have been written first, or whoever is encoded first consumes it.
     */
    int tele;
    /**
     * This tick's `tele` re-add carries the jump bit CLEAR (`npc_teleslide`):
     * the client moves the npc it has rather than placing it -- a walk to the
     * tile within 8, a snap past that (deob class86.method2949) -- RSProx's
     * `[teleport]` where a set bit is `[telejump]`. Cleared with `tele`.
     */
    int tele_slide;
    /**
     * This tick's two-tile glide (`npc_tele`): `step_dir` and `run_dir` hold
     * its two steps, for a revision whose tracked section is all it has, and
     * the v5 encoders write it as Jagex does -- removed and re-added in one
     * packet, jump bit clear, RSProx's `[teleport]`. Cleared with `tele`, which
     * outranks it. See `npc_teleport`.
     */
    int tele_glide;
    int last_step_x, last_step_z; /* tile before this tick's step attempt; seed (x-1,z) on spawn */
    int follow_x, follow_z;       /* snapshot of target's last_step at top of turn */
    struct ToriRSServerStep waypoints[TORIRSSERVER_WAYPOINT_MAX];
    int waypoint_index; /* -1 idle; counts down like player */
    /**
     * The queued waypoint came from a script's `npc_walk`
     * (`ToriRSServer_WorldNpcQueueWaypoint`), not from a mover of the npc's own
     * (wander's roll, a mode's chase or escape step). Read only by the
     * `playerface` mode, which walks a scripted waypoint while it faces and
     * leaves any other where it is -- see that case in `npc_run_mode`.
     * Cleared by every other writer of the queue (`npc_queue_waypoint`).
     */
    int waypoint_scripted;
    /**
     * The queued waypoints are a route `npc_routeapproach` laid
     * (ToriRSServer_WorldNpcRouteApproach). The npc phase walks such a route at
     * the npc's move speed in every mode, wander included, instead of letting
     * the wander roll re-aim it. Cleared by every other writer of the queue.
     */
    int waypoint_routed;
    int stuck_counter;
    int size;      /* footprint; from npcinfo at spawn, default 1 */
    int turnspeed; /* NpcType.turnspeed; from npcinfo at spawn. 0 = never turns */
    int blockwalk; /* 0 none, 1 npc, 2 all, 3 player — from def */
    int passthru;  /* `npc_setpassthru`: own steps ignore entity occupancy; cleared at spawn */
    int blocksight; /* 0/1 — sets PROJ_BLOCK_ENTITY when moving */

    /** Which extended-info fields this npc has to send. Cleared in phase 11. */
    uint32_t masks;
    /**
     * The right-click options this npc's menu leaves OUT, bit n = op n+1. 0 --
     * the spawn's memset -- is the type's own menu.
     *
     * Jagex hides all five when an npc dies, on the tick its death starts
     * (1,042 of 1,072 recorded deaths, docs/rsprox-analysis/tob/nylocas.md),
     * so a corpse in its last ticks offers no Attack; and restores all five on
     * every transformation. Content sets it with `npc_setops`.
     */
    int ops_hidden;
    /** The server tick + 1 of the last `npc_setops`: a revive on that tick keeps
     *  the menu the script stated instead of reopening all five (0: never). */
    int ops_set_tick_plus1;
    /**
     * The combat level this npc is drawn with, as sent, when
     * `level_override_set`. Jagex sends the new type's own level with every
     * transformation (353 of 370 recorded), so this follows `change_type`.
     */
    int level_override;
    int level_override_set;
    /**
     * `npc_setdeathtype`: the type this npc becomes on the tick its death
     * starts (the killing hit), + 1; 0 is "none", the spawn's memset. Jagex
     * turns the Maiden into her first dying form on the killing hit's own tick
     * (31 of 31 recorded, docs/rsprox-analysis/tob/maiden.md), a tick before
     * any `[ai_queue3]` can run. Consumed by the death it applies to.
     */
    int death_type;
    /**
     * The type the npc was when its death started, + 1, set only when
     * `death_type` changed it. The death keeps that identity: `[ai_queue3]` is
     * dispatched on it, loot is credited to it, and the corpse wait is its
     * record's `death_delay` - the transformation is what the client sees, not
     * a different monster dying.
     */
    int died_as;
    /**
     * `npc_setdeathanimnow`: play the death animation on the killing hit's own
     * tick rather than at the death step a tick later. Jagex's Pestilent Bloat
     * is sent `tob_bloat_death` with the hit that kills her (29 of 30 recorded,
     * docs/rsprox-analysis/tob/bloat.md) where most npcs - the Maiden among
     * them - animate a tick after. Kept for the life; cleared on respawn.
     */
    int death_anim_now;
    /**
     * `npc_exactmove`: the forced move sent with TORIRSSERVER_NMASK_EXACT_MOVE.
     * Both ends are deltas from the npc's tile when it is written (its tile
     * after any `npc_tele` the same tick); the cycles are client cycles from
     * the start of the tick; the direction is a yaw (0..2047). Jagex rolls
     * Zebak's jugs and Ba-Ba's boulders this way, a teleport plus a move from
     * the old tile over 30 cycles (docs/rsprox-analysis/toa/zebak.md).
     */
    int exact_dx1;
    int exact_dz1;
    int exact_dx2;
    int exact_dz2;
    int exact_delay1;
    int exact_delay2;
    int exact_direction;
    /**
     * `npc_tint` -- the NPC_INFO tinting block's six fields, read only while
     * TORIRSSERVER_NMASK_TINT is set. The same block as the player's
     * (`tint_*` on ToriRSServerPlayer): client cycles relative to arrival,
     * the HSL bytes (255 = leave that channel), weight out of 128.
     */
    int tint_start_cycle;
    int tint_end_cycle;
    int tint_hue;
    int tint_saturation;
    int tint_lightness;
    int tint_weight;
    /**
     * `npc_transparency` -- the rev-241 TRANSPARENCY block, read only while
     * TORIRSSERVER_NMASK_TRANSPARENCY is set: client cycles after arrival and
     * the fade's two ends (0 opaque .. 255 invisible).
     */
    int transparency_start_cycle;
    int transparency_end_cycle;
    int transparency_from;
    int transparency_to;
    /**
     * `npc_headbar_timed` -- one client-run HEADBARS entry, read only while
     * TORIRSSERVER_NMASK_TIMED_BAR is set: the healthbar type, its fill at
     * arrival, its fill at `timed_bar_end_cycle`, in the bar's own units.
     */
    int timed_bar_type;
    int timed_bar_start_fill;
    int timed_bar_end_fill;
    int timed_bar_end_cycle;
    /**
     * `npc_faceangle` -- read only while TORIRSSERVER_NMASK_FACE_ANGLE is set:
     * the angle (0 south, 512 west, 1024 north, 1536 east; 0..2047) and
     * whether the client snaps to it instead of turning.
     */
    int face_angle;
    int face_angle_instant;
    /**
     * `npc_facewalktype` -- the walk type every FACING block this npc sends
     * carries (its low three bits): 0 cancel-on-walk (the default), 1
     * turn-on-walk, `walktype=turnonwalk` (the Smorks' cart, RSProx 4308
     * [532..]).
     */
    int face_walktype;
    /** `npc_facesquareinstant` -- the coord FACING block snaps instead of
     *  turning (`instant=true`); a plain `npc_facesquare` clears it. */
    int face_coord_instant;
    /**
     * `npc_basready` -- the stance override the BAS_CHANGE block carries:
     * while `bas_ready_set`, the client's ready anim is `bas_ready` and every
     * other stance the type's own (the block replaces the whole set; deob
     * Statics, NPC_INFO flag 0x400000). `npc_basreset` clears it.
     */
    int bas_ready_set;
    int bas_ready;
    /**
     * `npc_basturn` -- the turn anims the same block carries beside it
     * (`[bas] turnleft=.., turnright=..`), held with it and cleared by
     * `npc_basreset`: Ezekiel's weakened stance is all three
     * `npc_ezekiel_weaken01` (RSProx 4301 [95], 4314 [563]).
     */
    int bas_turn_set;
    int bas_turnleft;
    int bas_turnright;
    /**
     * `npc_baswalk` -- the walk anim of the same block (`[bas] walk=..`),
     * held with it and cleared by `npc_basreset`: the finale's side swords
     * stand on their idle for both (RSProx 4301 [212], 4300 [1076]).
     */
    int bas_walk_set;
    int bas_walk;
    /** `npc_faceplayerinstant` -- this tick's entity FACING block snaps
     *  instead of turning (`instant=true`); cleared with the masks. */
    int face_entity_instant;
    /**
     * `npc_facenpc` -- an npc this one keeps facing with no fight and no mode
     * (Xarth's corpses walking to him, RSProx 4301 [749]): its slot + 1 (0 =
     * none) and generation. `ToriRSServer_NpcFaceClearIfIdle` re-latches it
     * instead of clearing; a mode or `npc_facereset` drops it.
     */
    int face_hold_npc_plus1;
    uint16_t face_hold_npc_gen;
    int face_entity;
    /** The angle (0..2047) to the faced player when FACE_ENTITY last went out:
     *  the block is re-sent whenever it turns (`npc_face_follow`). */
    int face_sent_angle;
    /** `face_entity` and its FACE_ENTITY mask bit as the npc phase began, for
     *  `npc_face_settle`: a turn that sets and clears the latch has not
     *  changed it. */
    int face_turn_start;
    int face_turn_start_masked;
    /** Content asked for a reset this turn (`npc_facereset`), so `npc_face_settle`
     *  sends it even when the entity latch ends where it began: a reset over a
     *  standing coord face is a change on the wire (RSProx 4629, the sarcophagus
     *  mummies' glide: `[facing] type=reset` 5/5). Cleared in phase_cleanup. */
    int face_reset_forced;
    /** A coord face went out and no entity face or reset has since: the state
     *  an `npc_facereset` changes on the client. Folded in phase_cleanup. Not
     *  `face_add_latch`, which an add tick's spawn angle sets to NONE. */
    int face_coord_standing;
    /**
     * The facing an `[add]` restates, beside the entity latch above (an entity
     * held wins): one of TORIRSSERVER_NPCFACEADD_*. Updated once a tick by
     * `ToriRSServer_NpcFaceAddLatch`, cleared with the npc (memset, respawn).
     */
    int face_add_latch;
    char say[80];
    int anim_id;
    int anim_delay;
    /** The last graphic sent this tick, for the classic writers' one slot. */
    int spotanim_id;
    int spotanim_height_delay;
    /** This tick's graphics, one per slot (see TORIRSSERVER_NPC_SPOTANIM_MAX).
     *  Cleared with the mask. */
    struct ToriRSServerNpcSpotanim spotanims[TORIRSSERVER_NPC_SPOTANIM_MAX];
    int spotanim_count;
    /** Overhead-icon override: bit n set = slot n is the server's
     *  (headicon_group[n], headicon_index[n]); 0 = the type's own icons. */
    int headicon_mask;
    int headicon_group[TORIRSSERVER_NPC_HEADICON_SLOTS];
    int headicon_index[TORIRSSERVER_NPC_HEADICON_SLOTS];
    /** Body-model override (`npc_bodymodel`), -1 when body_model_set is 0. */
    int body_model_set;
    int body_model;
    int change_type;
    int face_x;
    int face_z;
    /** Every splat this npc takes this tick; see struct ToriRSServerHitmark. */
    struct ToriRSServerHitmark hitmarks[TORIRSSERVER_HITMARK_MAX];
    int hitmark_count;
    /** The first of them, mirrored for the single-slot classic writer and for
     *  the selftests that assert on one hit. Meaningless when count is 0. */
    int damage;
    int damage_type;
    int hitpoints;
    int max_hitpoints;
    /**
     * Hitpoints held for LATER PHASES, which the overhead bar (NPC_INFO HEADBAR)
     * and the enemy health overlay leave out: they draw
     * (hitpoints - headbar_reserve) / (max_hitpoints - headbar_reserve). Set by
     * `npc_setheadbarreserve`; 0 (the spawn's memset) is "none". Verzik's three
     * phase pools sit end to end on one npc (tob_verzik.rs2), where the game has
     * one npc and one full bar per phase. `npc_changetype` leaves it alone.
     */
    int headbar_reserve;

    /**
     * How much a script has drained each stat below the level the content block
     * authored — `npc_statsub` and `npc_statadd` write it, and nothing else.
     *
     * `npc_statadd` writes it *negative*, which is a boost above the authored
     * level: the reference keeps `baseLevels[]` untouched and lets `levels[]`
     * rise (`NpcOps.ts:507`), so a delta below zero is that same state said the
     * other way round. `npc_basestat` keeps answering the authored level either
     * way.
     *
     * A *delta* rather than a copy of the levels, because the authored level is
     * already the base and duplicating it would give an npc two answers to
     * "what is your defence". Zero for every stat on a fresh npc, which is what
     * the spawn memset makes it and which is why an npc nothing has drained
     * reads exactly as it did before this existed.
     *
     * Hitpoints are **not** in here even though they are a stat: they already
     * have `hitpoints` / `base_hitpoints`, which is where every hit lands, and a
     * second place to record hitpoint loss is a second place to forget. The
     * `npc_stat*` opcodes route the hitpoints index to that pair instead.
     */
    int stat_drain[TORIRSSERVER_STAT_COUNT];

    /**
     * This instance's own base level for each non-hitpoint stat, or 0 for "the
     * type's authored level" — `npc_setbasestat` writes it, `npc_base_stat`
     * reads it, and so `npc_basestat`, `npc_stat` (base less `stat_drain`) and
     * every heal, drain and boost clamp follow it.
     *
     * Raid scaling is what it is for. A Chambers of Xeric monster's levels are
     * a function of the party (size, highest combat, highest hitpoints), set
     * once when the raid starts; a boost would decay back to the authored level
     * one point a tick (`ToriRSServer_CombatNpcRegen`), so the scaled level has
     * to BE the base. Hitpoints have their own pool (`npc_setmaxhp`).
     *
     * Zeroed by the spawn memset, on respawn, and by `npc_changetype`, which
     * re-reads every combat value off the new type the same way it re-reads
     * `base_hitpoints`; content that keeps a scaled level across a transform
     * sets it again.
     */
    int base_level[TORIRSSERVER_STAT_COUNT];

    /**
     * Small, script-owned runtime state belonging to this NPC instance.
     *
     * Player varps cannot represent two demons protecting from different
     * styles, and config params belong to the NPC type rather than to one live
     * instance. These slots fill that gap. They are zeroed by the spawn memset
     * and explicitly on respawn, but deliberately survive `npc_changetype` so
     * a phased boss does not lose its encounter state when its visible form
     * changes. Content assigns meanings with named slot constants.
     */
    int32_t script_vars[TORIRSSERVER_NPC_VAR_MAX];

    /**
     * Whether this npc hunts, as `npc_sethuntmode` last left it — seeded from
     * `def->huntmode` at spawn.
     *
     * Per-npc rather than read off `def` because content turns aggression on and
     * off for one npc at a time: the reference's chompy bird is spawned docile
     * and given a hunt mode when it notices you, and a gnome baller has its
     * cleared so it stops chasing during a match. Both are the same npc type as
     * their calm counterparts, so a def field cannot express it.
     *
     * Seeded *explicitly* at spawn and not left to the memset, because 0 is
     * `TORIRSSERVER_HUNT_NONE`: taking the default would quietly make every
     * aggressive npc in the world passive.
     */
    int huntmode;

    /* `tracked` was here — one flag saying "the client knows about this npc",
     * which with two clients is two different answers. It is
     * `ToriRSServerPlayer.npc_tracked[slot]` now, and the sites that used to clear it
     * on despawn/respawn/death no longer need to: the encoder derives the whole
     * set from `active` and range every tick, per player, so an npc that goes
     * away is removed from each client's list on the tick it goes away and
     * re-added as new when it comes back. */

    /** A script parked on this npc by npc_delay, resumed by phase 4. */
    struct SSVM_State* active_script;
    /** Tick at which the npc stops being delayed. */
    int delayed_until;
    /**
     * Whether this npc was delayed when its turn began, and the tick that
     * turn was. Phase 4 takes it once, after the parked script's resume and
     * before the combat swing -- the reference's single `isValid()` at the
     * top of `Npc.turn()` -- so a swing that ends in `npc_delay` cannot take
     * back the timers and queue of the turn it was made in. `advance_npcs`
     * reads it only when `turn_began_tick` is the current tick.
     */
    int turn_began_tick;
    int turn_began_delayed;

    /**
     * The tick this npc last changed tile, **plus one** — LostCity
     * `PathingEntity.lastMovement`, written by `Npc.processMovement` as
     * `World.currentTick + 1` whenever `lastTickX/Z` differ from `x/z`.
     *
     * The `+ 1` is not a quirk to normalise away: `npc_arrivedelay` reads this
     * against `srv->tick - 1` and `srv->tick`, so removing the offset shifts
     * both of its arms by a tick. Kept in the reference's own units.
     *
     * Written once per tick in `phase_cleanup`, off `step_dir`, rather than at
     * the five `npc_take_step` call sites: the phase sees the tick's final
     * answer no matter which mover produced it (wander, go-home, combat), and
     * `npc_take_step` is handed an npc and not the server — the same reason
     * `frozen_ticks` is a countdown.
     */
    int last_movement;

    /**
     * Tick at which this npc stops being frozen — `npc_freeze(ticks)`.
     *
     * A freeze stops *movement* and nothing else: a frozen npc still attacks
     * anything already in reach, still retaliates and still runs its queues.
     * That is what OldSchool's Ice spells do, and it is why this is not
     * `delayed_until`, which gates the queue drain and would silently make a
     * frozen npc stop fighting too.
     *
     * Gated in `npc_take_step` rather than at each caller: wandering, going
     * home and closing on a target are three call sites of one step, and a
     * freeze that only covered some of them is the bug this field exists to
     * make impossible.
     *
     * A countdown of ticks remaining, not an absolute expiry tick, because
     * `npc_take_step` is handed an npc and not the server — an absolute clock
     * would mean threading `srv` through five call sites to answer "what tick
     * is it". Decremented once per npc phase, next to the delay it sits beside.
     */
    int frozen_ticks;

    /**
     * Ticks left of the immunity that follows a freeze: wiki_Freeze.wikitext:7
     * "followed by a short immunity to the Status after which the target can
     * be frozen again", :9 "The immunity window for most freezes (with the
     * exception of Grasp spells) is 5 ticks". Set when `frozen_ticks` runs
     * out; while either is above zero `npc_freeze` lands nothing.
     */
    int freeze_immune_ticks;

    /**
     * What this npc is *doing*, from `npc_setmode` — LostCity's `npcmode`
     * numbering, which `SSC_SymbolsSeedBuiltins` already knows:
     * -1 null, 0 none, 1 wander, 3 playerescape, 4 playerfollow,
     * 5 playerface, 6 playerfaceclose, 7..11 opplayer1..5,
     * 12..16 applayer1..5.
     *
     * The default is *wander* for an npc with a radius and *none* otherwise,
     * not 0 for everybody. That is what keeps `npc_setmode(none)` meaningful:
     * if roaming were the absence of a mode, "stop" would be indistinguishable
     * from "never had one" and every roster npc would carry on roaming through
     * it.
     */
    int mode;

    /** Tick this npc disappears at, or -1 to stay. Set by `npc_add` with a
     *  duration; map-square spawns never carry one. */
    int despawn_tick;

    /**
     * Whether this npc's death is the end of it — the reference's
     * `EntityLifeCycle`, as a boolean because there are exactly two.
     *
     * 0 is `RESPAWN`: the npc is the *world's*, and the world stands it back up
     * at its spawn tile `respawnrate` ticks after it dies (`Npc.turn` ->
     * `World.addNpc`). Every map-square roster spawn is this, and so is every
     * fixture the engine itself creates, because a fixture stands in for one.
     *
     * 1 is `DESPAWN`: the npc belongs to the script that called `npc_add`, and
     * `World.removeNpc` retires it outright. Set at that one opcode and nowhere
     * else, which is the whole of the distinction — a memset slot is the world's
     * by default and a script has to say otherwise.
     *
     * The engine used to respawn both. That is invisible for the ordinary case
     * (content npc_adds a monster, you kill it, nothing looks at that tile
     * again) and wrong for every encounter that spawns its own roster: in the
     * Inferno each killed add stood back up 25 ticks later — "the waves are
     * spawning too fast" — and stood back up inert, because what points an add
     * at the Ancestral Glyph is the timer armed at the `npc_add` site, and a
     * respawn re-runs `[ai_spawn]`, not the spawner.
     *
     * `npc_setrespawn` outranks it either way: content asking for a respawn is
     * content asking for a respawn.
     */
    int despawns_on_death;

    /**
     * `npc_queue`: an `[ai_queue<n>]` waiting to fire on this npc.
     *
     * Four, not sixteen like the player's: the player's queue absorbs a whole
     * session of interactions, an npc's holds the two or three steps of one
     * behaviour. Overflow is reported rather than dropped silently.
     */
    struct
    {
        int active;
        /** 1..20 — the `n` in `[ai_queue<n>]`. */
        int queue;
        int delay;
        int arg;
        /**
         * THE PLAYER WHO ARMED IT, bound again when it fires. A player's hit
         * on an npc is armed as an npc queue from the attack script
         * (`[ai_queue3,_]` -> `~npc_default_damage` -> `npc_damage`), so it
         * landed in the npc phase under whatever player the server had
         * bound last: the last client pumped on the live lane, another on
         * scriptrun. Retaliation (`combat_target = active_player`), the
         * hitmark's dealer and the tick log's dealer all read that binding,
         * so a red took a different raider on each lane from identical
         * state (2026-10-09). -1 when no player armed it; the generation
         * guards a slot reused by a later login.
         */
        int hero_pid;
        uint32_t hero_gen;
        /**
         * Whether that player DEALT what the entry carries: 1 when a
         * player's own script armed it (their swing's `npc_queue(2, ...)`),
         * 0 when an npc's script did with a player only bound around it --
         * borrowed for the npc phase, or an owned npc's owner. A guard's
         * swing at a follower is the guard's hit, not the owner's: the
         * splat goes out as another's and nobody is credited (DttD's mill
         * cellar, RSProx index 4523 [9656], 13/17 on Zanik).
         */
        int hero_deals;
        /** The client cycle the projectile this entry's hit rides lands on,
         *  or 0; see `ToriRSServer_ProjectileLandCycleFor`. */
        int splat_land_cycle;
    } queue[TORIRSSERVER_NPC_QUEUE_MAX];

    /** [ai_timer]: re-runs every `timer_interval` ticks, 0 = stopped. Armed by
     *  `npc_settimer` and drained in phase 4. The script is *not* stored: the
     *  trigger is resolved by npc type when it fires, so an npc that changed
     *  type picks up the new type's `[ai_timer]`. (There used to be a
     *  `timer_script` here as well, written in exactly one place and only ever
     *  to -1, which made the second drain that read it unreachable.) */
    int timer_interval;
    int timer_clock;
    /** Which waypoint of `def->patrol` this npc is walking to, and how many
     *  ticks it still owes the one it just reached. */
    int patrol_index;
    int patrol_pause;
    /**
     * `[ai_spawn]` has not run for this npc yet.
     *
     * Set at spawn and cleared by phase 3, which is the tick *after* the one
     * that created it — the reference's ordering, and the reason phase 3 exists
     * as a named phase of its own. Running the trigger inline at spawn instead
     * would let an `[ai_spawn]` observe a half-built world: the roster is
     * created in one loop at login, so the second npc would not exist yet when
     * the first one's script asked about it.
     */
    int spawn_pending;

    /* Combat. `hitpoints` / `max_hitpoints` are shared with the DAMAGE mask,
     * which carries the health bar the client draws above the hitsplat. */
    int base_hitpoints;
    /** Pool index (pid) of the player this npc is fighting, -1 when it is not.
     *  It was "0 = the player" while there was one, which is the same number
     *  and a different meaning — read `ToriRSServer_CombatNpcTick` for how a
     *  logged-out target is answered. */
    int combat_target;
    /**
     * The npc this npc is fighting, as a pool slot; -1 when it is not.
     *
     * The other half of a combat target, and the reason it is a second field
     * rather than a tagged one: a player pid and an npc slot are both small
     * non-negative integers, so one field carrying either would read correctly
     * in every expression and mean the wrong entity in half of them. At most one
     * of the two is ever set — `ToriRSServer_CombatStopNpc` clears both, and a
     * player's hit takes the target over from an npc
     * (`ToriRSServer_CombatHitNpc`).
     *
     * `combat_target_npc_gen` is the target's `generation` at the moment it was
     * taken. Slots are recycled, so without it a target that dies and is
     * replaced by an unrelated spawn keeps being attacked by whatever was
     * fighting the first one.
     */
    int combat_target_npc;
    uint16_t combat_target_npc_gen;
    /**
     * How many of this npc's turns in a row its player target (`combat_target`,
     * the pid in `combat_target_away_pid`) has stood on another floor. One turn
     * is held, the second drops the target: `ToriRSServer_CombatNpcTick`, and
     * RSProx index 4433 [1310..1312] for the count. Zero (whatever the pid) is
     * "present", so a zeroed npc needs no setup.
     */
    int combat_target_away_ticks;
    int combat_target_away_pid;
    /**
     * The tick this npc's next swing is due on — a DEADLINE in `srv->tick`,
     * not a countdown of ticks remaining.
     *
     * It is the reference's `%npc_action_delay` and it is spelled the same way:
     * `%npc_action_delay = add(map_clock, npc_param(attackrate))` to arm it and
     * `if (%npc_action_delay > map_clock) return;` to read it (LostCity
     * skill_combat/scripts/npc/npc_combat_melee.rs2 and the ~60 monster scripts
     * that gate on it). So `attack_clock = srv->tick + attackrate` and
     * `if (srv->tick < npc->attack_clock) return;`, which is also how
     * `poison_clock` and `death_tick` are written two fields down.
     *
     * **It was a countdown and it was off by one.** `if (clock > 0) { clock--;
     * return; }` spends `attackrate` whole ticks and only then lets the tick
     * *after* them swing, so every npc in the game attacked every
     * `attackrate + 1` ticks: measured on the Inferno's Jad, a record saying 8
     * produced swings 9 apart and the melee branch's 4 produced 5. The bug is
     * invisible in isolation — nothing looks wrong about a monster hitting you
     * — and it silently made every attack speed in the tree a lie, including
     * the wiki-sourced ones content had just been corrected to.
     *
     * A deadline rather than a fixed countdown because the ±1 has to live in
     * one place or it lives in all of them: `npc_attackdelay`, the flinch and
     * every `= 0` would each need their own correction, and the one that got
     * it wrong would be a second silent off-by-one.
     *
     * Zero means "no deadline pending", i.e. swing at the first opportunity —
     * tick 0 is always in the past, so the existing `= 0` sites
     * (`npc_attackplayer`, `npc_attacknpc`, `maybe_aggress`,
     * `ToriRSServer_CombatStopNpc`, respawn) keep meaning exactly what they meant.
     */
    int attack_clock;
    /**
     * When the next step of the death sequence is due; -1 while alive.
     *
     * `death_tick >= 0` is the engine's "this npc is dying" gate and is read
     * that way everywhere — hitting it again, engaging it, walking it, picking
     * it out of a click, roaming. That meaning is unchanged. What it no longer
     * means is "the death animation started": a death is four ticks and three
     * waits, and `death_stage` says which wait this deadline belongs to.
     *
     * Set once, at the killing blow, so every gate closes on the tick the
     * hitpoints reach zero rather than a tick later.
     */
    int death_tick;
    /** Which step of the death `death_tick` is counting down to —
     *  `TORIRSSERVER_DEATH_*`. Only meaningful while `death_tick >= 0`; the killing
     *  blow writes both, so the sites that end a death by clearing `death_tick`
     *  alone stay correct. */
    int death_stage;
    /**
     * The player queue entries this npc's `[ai_queue3]` handed its death to,
     * one bitmask of `ToriRSServerPlayer.queue` indices per pid.
     *
     * `[ai_queue3,black_knight_titan]` is the shape: it does not decide the
     * death itself, it `queue`s a player script with `npc_uid` and lets that
     * script decide -- heal him (no Excalibur) or let him go. The reference's
     * engine never removes a dead npc on its own (`npc_del`, NpcOps.ts, is the
     * only removal), so the npc is still there when that queue runs and
     * `npc_finduid` finds it. Here the engine owns the reap, so the reap has to
     * wait for the decision: while the npc is still at zero hitpoints, an
     * entry recorded here holds it in TORIRSSERVER_DEATH_REAP until the entry
     * has run and any script it left parked on this npc has finished. Written
     * at CORPSE, read and cleared at REAP.
     *
     * Kept on the world (`ToriRSServer.death_handoffs`, one row per npc and
     * player that has one) rather than here: a per-pid array of masks was
     * 16 KB per npc at a 2000-player cap, for a fact that names one or two
     * players at a time.
     */
    /**
     * Who was fighting this npc when it died, by pool slot.
     *
     * The drop table runs on `npc_del`'s tick, three or more ticks after the
     * blow, and by then `combat_target` has been cleared on both sides — so the
     * killers have to be captured while they are still known. Copied into
     * `ToriRSServer.loot_credit_players` around the `[ai_queue3]` run, which is
     * what makes each `obj_add` name its earner to clientscript 7192.
     *
     * `death_credit_hitter` marks, within it, the one who landed the blow:
     * the CORPSE stage runs `[ai_queue3]` as that player (`death_hero_pid`).
     */
    struct ToriRSServerPidSet death_credit;
    struct ToriRSServerPidSet death_credit_hitter;
    /**
     * This death is nobody's: no player landed the blow, was fighting it, or had
     * ever damaged it (an npc killed by an npc). Set at the blow; read by
     * `npc_findhero`, which must answer false rather than name whatever player
     * the npc phase left bound -- the last pid in the pool, wherever they are.
     * Drops, clues, slayer and kill counts all ask that one question.
     */
    int death_unowned;
    /**
     * Who has damaged this npc AT ALL since it spawned, by pool slot.
     *
     * `death_credit_players` beside it is a different fact and cannot serve:
     * that one is filled at the killing blow and answers "who earns the drop".
     * This accumulates from the first hit and answers "has anybody else touched
     * this", which is what the ironman loot restriction turns on -- a question
     * that has to be answerable WHILE the fight is going on, since the whole
     * point of settings 182 and 183 is to warn before the kill rather than
     * after it.
     *
     * Cleared on spawn and on respawn, not on death: a corpse that another
     * player damaged is still a corpse they damaged.
     */
    struct ToriRSServerPidSet damaged_by;
    /** Who has already been told this npc's loot is restricted to them (setting
     *  183). The row's word is "occasionally"; once per npc per player is what
     *  that has to mean on a path that runs for every landed hit. Cleared with
     *  `damaged_by`. */
    struct ToriRSServerPidSet noloot_warned;
    /** Who has already been SHOWN the restriction icon (setting 182). Separate
     *  from the message latch beside it because 182 and 183 are independent
     *  rows: a player may want the icon and not the chat line. */
    struct ToriRSServerPidSet noloot_iconned;
    /** Stable tracker identity for a death script that parks on npc_delay. */
    int loot_credit_event_id;
    int loot_credit_npc_type;
    /** Tick to respawn at the spawn tile; -1 when not waiting. */
    int respawn_tick;
    /** Resolved from the cache's sequence names at spawn; -1 = play nothing. */
    int attack_seq;
    int block_seq;
    int death_seq;
    /**
     * The end cycle of the last projectile sent at this npc (`projanim_npc`)
     * and the tick it was sent on; -1 when none. `npc_defend` reads it: Jagex
     * sends the defend animation on the attack tick, delayed to the
     * projectile's landing (docs/rsprox-analysis/combat/defend_timing.md).
     */
    int defend_proj_tick;
    int defend_proj_end;
    /**
     * 1 once `death_seq` has been played on this life, by anyone.
     *
     * A death animation goes out ONCE per life. The client does not restart a
     * seq it is already on unless the seq's own replyMode says so (rev-239
     * readExtendedInfo; death seqs are mode 2 by default), so a second send
     * while the corpse is parked on the last frame changes nothing on screen
     * — and a corpse whose pose never moves reads as "it just disappeared".
     * Two senders can collide: a script's `npc_anim(<death>)` (a Matomenos
     * absorbed at the Maiden, a red at Verzik) and `npc_death_step` ARRIVE on
     * a hit that lands inside the scripted death. The engine owns the rule
     * rather than every script remembering it. Cleared with the life.
     */
    int death_seq_sent;
    /**
     * `[proc,slayer_on_npc_kill]` already ran for this death, on the tick of
     * the death animation (`npc_death_step` ARRIVE), so the corpse stage's
     * `ToriRSServer_WorldNpcDied` must not pay it again. Consumed there.
     */
    int slayer_credited;
    /**
     * The tick `death_seq` was played on, or -1. Paired with `death_seq_sent`
     * so a removal can be held until the corpse has actually outlived its own
     * death animation — see `ToriRSServer_WorldNpcFree`.
     */
    int death_seq_tick;
    /**
     * Non-zero while a SCRIPT has just played `death_seq` on an npc that was
     * alive and not dying — see `torirs_server_world.c`'s phase cleanup. Such a
     * script has one tick to make the npc actually dead; still standing on the
     * next tick is the precondition for a double-booked death.
     */
    int scripted_death_pending;
    /**
     * 1 while a removal is being held back for one phase so the animation
     * queued on this npc THIS tick can reach the wire first.
     *
     * `ToriRSServer_WorldNpcFree` clears `active` immediately, and the npc
     * encoders read `active` to decide keep-vs-remove — so a free issued in
     * the npc phase, on the same tick a script played the npc's death
     * animation, sends the client a REMOVE and never the animation. The mask
     * is set, the seq is right, nothing errors, and the player watches the
     * monster blink out instead of die. Deferring to phase cleanup (which runs
     * after every observer's NPC_INFO has gone out) costs one tick of corpse
     * and makes "a death is always seen" a property of the engine rather than
     * of every script's arithmetic.
     */
    int free_deferred_for_anim;
    /** A removal that was asked for and held back (for the animation, or for
     *  the corpse's death-animation window). Phase cleanup retries it every
     *  tick until it goes through, so a held free is never a lost one. */
    int free_wanted;
    /** Set by `world_static_npcs_sync` on a roster npc it retires: one at
     *  least TORIRSSERVER_STATIC_SPAWN_OUT tiles from every window's centre,
     *  far outside any client's npc view. A corpse retired that way was seen
     *  by nobody, so its removal is not a SILENT DEATH. Cleared by the
     *  spawn's memset. */
    int retired_out_of_view;
    /**
     * The sound that goes with each of the three, as a synth id; -1 = silent.
     *
     * Sound rides animation: an npc's flinch noise and its flinch animation are
     * one event, so they are one field pair set from one record and played on
     * one line. Stated in each npc's record (first identified by the retired
     * gen_npc_combat.py; the method is docs/archive/2026-08/DEATH_ATK_DEF_ANIMS.md).
     *
     * -1 and not 0. Sound effect 0 is a real clip, so silence cannot be spelled
     * as zero — the mistake that made all 1,083 weapons play the same noise on
     * every swing (docs/archive/2026-08/WEAPON_FX.md 6.6). Most npcs are legitimately -1: no
     * public source describes npc combat sound for a modern cache.
     */
    int attack_sound;
    int block_sound;
    int death_sound;
    /** The last hit on this npc had no player behind it (an npc's, a
     *  script's `_other` splat). Its hit sound went out as an area sound, and
     *  so does the death it causes. See `hit_has_player_dealer`. */
    int last_hit_unowned;
    /** The pid + 1 of the player who dealt the last hit, 0 when none did: who
     *  hears the death (`npc_death_sound`). */
    int last_hit_dealer;
};

/*
 * The facing an add restates for an npc holding no entity face. Jagex's npc
 * has two facing latches (RSProx, rev 238+; rule and counts in the rsprox-content
 * skill, section 9): the entity one, and this one.
 *
 *   NONE   no block on an add: nothing has turned the npc, or `npc_faceangle`
 *          did, or a reset arrived while nothing but the entity latch was set
 *   COORD  an `npc_facesquare` held: the add restates the coord
 *   RESET  a reset cleared a coord: the add carries `[facing] type=reset`,
 *          and goes on carrying it until a new coord or an angle
 */
enum
{
    TORIRSSERVER_NPCFACEADD_NONE = 0, /* zero: a fresh npc states no facing */
    TORIRSSERVER_NPCFACEADD_COORD,
    TORIRSSERVER_NPCFACEADD_RESET,
};

/*
 * Fold this tick's facing blocks into `face_add_latch`, once per tick while
 * the masks are still set. A block's order on the wire is coord over entity,
 * angle over both -- the order `npc_face_block` writes them.
 */
static inline void
ToriRSServer_NpcFaceAddLatch(struct ToriRSServerNpc* npc)
{
    assert(npc);
    if( npc->masks & TORIRSSERVER_NMASK_FACE_ANGLE )
    {
        npc->face_add_latch = TORIRSSERVER_NPCFACEADD_NONE;
    }
    else if( npc->masks & TORIRSSERVER_NMASK_FACE_COORD )
    {
        npc->face_add_latch = TORIRSSERVER_NPCFACEADD_COORD;
    }
    else if( (npc->masks & TORIRSSERVER_NMASK_FACE_ENTITY) && npc->face_entity < 0 &&
             npc->face_add_latch == TORIRSSERVER_NPCFACEADD_COORD )
    {
        /* A reset with an entity held clears the entity AND resolves the
         * coord (4451/4452: coord, player, reset then adds carry reset);
         * a reset with no coord behind it changes nothing. */
        npc->face_add_latch = TORIRSSERVER_NPCFACEADD_RESET;
    }
}

/*
 * Point an npc's FACE_ENTITY latch at a player, by pid.
 *
 * The single seam every "the npc turns to face somebody" site goes through, and
 * the reason it exists is that all five of them already *had* the pid — from
 * `npc->combat_target`, from a `player` in scope, from `srv->active_player` —
 * and threw it away in favour of a constant that meant "whoever is reading
 * this". NPC_INFO is one encode read by every observer, so a value that depends
 * on the reader is a value that is wrong for all but one of them.
 *
 * Mirrors `PathingEntity.setFaceEntity()`: the absolute pool slot plus 32768,
 * and the mask set only when the latch actually changes — the mask is per-tick,
 * and re-sending an unchanged latch is pure wire noise.
 */
static inline void
ToriRSServer_NpcFacePlayer(
    struct ToriRSServerNpc* npc,
    int pid)
{
    int id = TORIRSSERVER_FACE_PLAYER_BASE + pid;

    /* No target, nothing to face. A `retaliate=no` npc reaches the combat
     * facing site with `combat_target` still -1, and `BASE + -1` is a latch
     * naming a player that does not exist. */
    if( pid < 0 )
        return;

    /* `turnspeed = 0` means the record never turns, so there is nothing for a
     * facing latch to do. Gated at the seam rather than at the five callers:
     * every one of them is some flavour of "a mode is holding this player as a
     * target", which stays true of a fixture npc, and the answer to all five
     * is the same. Without it the latch still goes out every tick and the only
     * thing stopping the rotation is the client's own copy of this field. */
    if( npc->turnspeed == 0 )
        return;
    if( npc->face_entity == id )
        return;
    npc->face_entity = id;
    npc->masks |= TORIRSSERVER_NMASK_FACE_ENTITY;
}

/*
 * Point an npc's FACE_ENTITY latch at another NPC, by slot — or drop it.
 *
 * The other half of the id space `ToriRSServer_NpcFacePlayer` writes: below
 * `TORIRSSERVER_FACE_PLAYER_BASE` the id is an npc's own pool slot, which is how
 * `PathingEntity.setFaceEntity` has always encoded it and what the client
 * already decodes. Nothing here wrote it until npc-versus-npc combat existed,
 * because until then every facing decision in this server named a player.
 *
 * A monster whose target is another monster is the case it exists for — the
 * Inferno's adds and the Ancestral Glyph, which walks its row while they shoot
 * at it. A tile-facing (`npc_facesquare`) can only name where the glyph was
 * when the script ran, so shooter and shot disagreed by however far it had
 * moved since; the latch tracks it for free.
 */
static inline void
ToriRSServer_NpcFaceNpc(
    struct ToriRSServerNpc* npc,
    int slot)
{
    assert(npc);
    if( npc->turnspeed == 0 ) /* see ToriRSServer_NpcFacePlayer */
        return;
    if( slot < 0 )
        slot = -1;
    if( npc->face_entity == slot )
        return;
    npc->face_entity = slot;
    npc->masks |= TORIRSSERVER_NMASK_FACE_ENTITY;
}

/*
 * LostCity setFaceEntity else-branch for npcs: drop the latch when neither
 * combat nor a player-facing mode is holding a target. Talk-to and similar
 * one-shot faces then clear on the next npc turn instead of sticking forever.
 */
static inline void
ToriRSServer_NpcFaceClearIfIdle(struct ToriRSServerNpc* npc)
{
    assert(npc);
    /* Either kind of combat target holds the latch — the npc one for the same
     * reason as the player one, and `ToriRSServer_CombatStopNpc` is what drops it
     * when the fight ends. */
    if( npc->combat_target >= 0 || npc->combat_target_npc >= 0 )
        return;
    if( npc->mode >= TORIRSSERVER_NPCMODE_PLAYERESCAPE )
        return;
    /* An `npc_facenpc` hold: re-latched, as a mode re-latches its player
     * after an `npc_facesquare` drops our copy. */
    if( npc->face_hold_npc_plus1 > 0 )
    {
        ToriRSServer_NpcFaceNpc(npc, npc->face_hold_npc_plus1 - 1);
        return;
    }
    if( npc->face_entity == -1 )
        return;
    npc->face_entity = -1;
    npc->masks |= TORIRSSERVER_NMASK_FACE_ENTITY;
}

/*
 * ── Two zone maps, and the difference between them ───────────────────
 *
 * `ToriRSServerZoneMap` (torirs_server_zone.c) is the WORLD's, and it is the authority:
 * every npc, obj and player in the game is filed in it, keyed by packed zone
 * index. Nothing about it is sized to what one client can see, and nothing
 * should be — a roster of 23,139 npcs is a fact about the world, not about
 * anybody's screen.
 *
 * `ToriRSServerPlayerZoneMap` is one CLIENT's, and it is a *subscription*: the zones
 * that client is being kept up to date on, plus what it has already been told
 * about each. It holds no entities. Asked who is standing nearby, it walks its
 * own zone list against the world map and answers from the authority — so the
 * answer cannot be stale, which a materialised copy maintained by push could
 * be, silently.
 *
 * The split is what makes the two limits independent. The world's size is a
 * memory question; what reaches a client is bounded by a 7x7 zone window and by
 * the stream's own TORIRSSERVER_TRACKED_NPC_MAX, and neither of those grows when the
 * world does.
 *
 * Before this existed there was no per-client structure at all. A client's view
 * was four flat arrays and each of the three area packets re-derived its own
 * candidates — a pool walk, a tile box, a zone window — which disagreed at the
 * build area's edge, where only the zone window is clipped.
 */

/** One zone as a client sees it. */
struct ToriRSServerPlayerZone
{
    /** Packed zone index — the same key the world map is keyed by, so a client
     *  zone and a world zone are always talking about the same 8x8 tiles. */
    int index;
    /**
     * 1 once this client has been sent the zone's full state.
     *
     * On the entry rather than in a second parallel array, which is what it
     * used to be. Two arrays that have to be added to and removed from together
     * are two arrays that can disagree, and the disagreement here is
     * invisible: a zone marked loaded but no longer subscribed is a zone the
     * client is never re-told about and never updated on.
     */
    uint8_t loaded;
};

/*
 * World npc slot <-> this client's npc slot.
 *
 * NPC_INFO's low-resolution ADD names an npc by a 16-bit index, and the client
 * keys a map on it (RuneLite deob rev 239, `Statics.java`: `byte var20 = 16;`
 * … `map.get(var22)`). Nothing in the client requires that index to mean
 * anything globally — it only has to be stable for as long as THIS client is
 * being told about the npc, and unique among the npcs it currently holds.
 *
 * So it is a per-client name, and translating at the wire is what stops the
 * world's pool size from being a protocol question. The server keeps its own
 * slot everywhere — the pool, the ZoneMap, every interaction — and only the two
 * places that write an id on the wire go through here.
 *
 * The alternative, and what this replaces, was reusing the world slot as the
 * client's index. That works and costs nothing right up until the world pool
 * outgrows the field, at which point two npcs share an id and the client draws
 * one of them in both places, silently.
 */
struct ToriRSServerPlayerSlotMap
{
    /** Client slot -> world npc slot, -1 when the client slot is free. */
    int16_t world_of[TORIRSSERVER_CLIENT_NPC_SLOTS];
    /** World npc slot -> client slot, -1 when this client has no name for it. */
    int16_t client_of[TORIRSSERVER_NPC_MAX];
    /** Rotating allocation hint. Rotating rather than lowest-free on purpose:
     *  reusing a just-released slot for a different npc inside one packet is
     *  the one ordering the client cannot absorb, and spreading allocation
     *  makes that vanishingly rare instead of the common case. */
    int next;
};

/*
 * The hint arrow this client is being pointed with, as the SERVER names its
 * subject.
 *
 * It is held rather than sent because the npc form's wire field is a per-client
 * name (struct ToriRSServerPlayerSlotMap) and the script that asks for the arrow
 * runs long before the client has one. `~tut_hint_npc(coord, survival_instructor)`
 * fires while the instructor is twenty tiles away and untracked: translating at
 * the call site gives -1, and sending the world slot raw gives whichever npc
 * happens to answer to that number -- an arrow planted confidently over the
 * wrong creature, which is the symptom this exists to stop.
 *
 * So the subject is kept in world terms and re-stated after every NPC_INFO,
 * where the name is known. `sent_*` is what is actually on this client's wire,
 * so a subject that has not changed its name costs nothing.
 */
struct ToriRSServerPlayerHintArrow
{
    /** TORIRSSERVER_HINT_ARROW_NPC / _COORD.._COORD_NORTH / _PLAYER, or 0 for
     *  no arrow. The coord forms are kept as sent: the type is the position. */
    int type;
    /** _NPC: the WORLD pool slot. Translated per client at send. */
    int world_slot;
    /** _PLAYER: the absolute pid, which is already the same on every stream. */
    int pid;
    /** _COORD: the absolute tile, and the height above it. */
    int x, z, height;

    /** The last tuple written to this client's wire. `sent_type` 0 means
     *  nothing has been sent, which is not the same as having sent a clear. */
    int sent_type, sent_id, sent_z, sent_height;
    /** The script `hint_stop`s this tick: one clear each goes out before the
     *  tick's arrow, even when the arrow ends up the same (a gravestone
     *  re-points its arrow every 3 ticks as `[hint_arrow] type="reset"` then
     *  the npc, 13/13 recorded deaths; Tutorial Island's step frames send two
     *  resets before a new arrow, RSProx index 4289 [534], [540]). */
    int stop_pending;
};

struct ToriRSServerPlayerZoneMap
{
    struct ToriRSServerPlayerZone zones[TORIRSSERVER_ZONE_ACTIVE_MAX];
    int count;

    /**
     * The build-area origin this window was clipped against.
     *
     * The window is a function of TWO things — the player's zone and the build
     * area it is clipped to — and only the first is obvious. Re-centring the
     * scene moves the clip under a standing player, so a move that only watched
     * `zone_index` left the subscription describing a build area that no longer
     * exists. Every path that re-centres happens to call
     * `ToriRSServer_ZonePlayerReset`, which forced a recompute by accident; this
     * makes the dependency the thing that is checked.
     */
    int built_zone_x, built_zone_z;
};

/** `p_dodgezone` windows a player holds at once (Ezekiel's cross: four swords). */
#define TORIRSSERVER_DODGE_ZONE_MAX 8

struct ToriRSServerPlayer
{
    /** Whether a v5 update followed the most recent login init block.
     * Per-slot membership and cycle flags live in v5_gpi; this latch also
     * supports the direct local-only encoder fixtures. */
    int v5_playerinfo_sent;
    struct RsprotPlayerInfoWriter v5_gpi;
    uint32_t v5_player_generation[TORIRSSERVER_PLAYER_MAX];

    /**
     * The position this client was last told, for the v5 stream's DELTA.
     *
     * Seeded by the init block. Kept per player because it is a fact about what
     * one client has been sent, not about where the player is.
     */
    int v5_last_x;
    int v5_last_z;
    int v5_last_level;

    /*
     * WORLDENTITY_INFO_V7 (docs/archive/2026-08/SAILING_PLAN.md S2) — what this client holds.
     *
     * The wire's update records are POSITIONAL: record `i` addresses entry `i`
     * of the client's own per-view list (rs_gameproto_exec.c
     * exec_worldentity_info indexes `Wevs_ViewListAt(view, i)`), and a count
     * shorter than that list despawns the tail. So the server has to mirror the
     * list, in the same order, per observer — an id appended here is an id the
     * client appended, and trimming this array IS the despawn.
     */
    int wev_view_ids[TORIRSSERVER_WEV_VIEW_MAX];
    /** Which HULL each tracked view id was, `struct ToriRSServerVessel::serial`.
     *  View ids are recycled lowest-free, so the id alone cannot tell "the boat
     *  moved" from "that boat sank and another took its number" — see the
     *  serial's own comment for what the client draws when the two are
     *  confused. */
    int wev_serials[TORIRSSERVER_WEV_VIEW_MAX];
    int wev_tracked_count;
    /**
     * Per tracked entity, the transform this client was last TOLD.
     *
     * The op-2 deltas are differences against what went out, not against last
     * tick's vessel state: a tick the packet is not sent (or an entity that
     * entered mid-tick) would otherwise lose the motion in between, and the
     * client's copy would drift from the server's by exactly the missed step.
     */
    int wev_last_fine_x[TORIRSSERVER_WEV_VIEW_MAX];
    int wev_last_fine_z[TORIRSSERVER_WEV_VIEW_MAX];
    int wev_last_angle[TORIRSSERVER_WEV_VIEW_MAX];
    /** Per tracked entity, the vessel seq_stamp this client last heard — the
     *  one-shot wire seq (updateFlags 0x1) goes out once per stamp bump per
     *  observer. A newly tracked hull records the current stamp unsent: the
     *  sink is transient, and a client that spawned the hull mid-anim has no
     *  frame history to play it against. */
    int wev_seq_stamps[TORIRSSERVER_WEV_VIEW_MAX];
    /** Per positional tracked slot, last explicit hull teleport sent. */
    int wev_teleport_stamps[TORIRSSERVER_WEV_VIEW_MAX];

    /** The last kills (`loot_credit_event_id`, never 0) whose clientscript 7191
     *  this client got: it goes out once for a kill, before the first item. */
    int loot_events_told[TORIRSSERVER_LOOT_EVENTS_TOLD];
    int loot_events_told_at;

    /*
     * Observation coordinates: where this player is to be SEEN, which is not
     * where they stand (docs/archive/2026-08/SAILING_PLAN.md S2.4).
     *
     * A player on a vessel deck stands in the map-instance pool, hundreds of
     * squares off the real map; the shore never sees them and they never see
     * the shore. `obs_*` is that tile projected through the vessel transform
     * into root-world coordinates, and it is what `player_in_view` and the
     * PLAYER_INFO/NPC_INFO low-resolution records use. For everyone not on a
     * deck it is simply x/z/level.
     *
     * Recomputed once per tick, before the info streams, so every observer's
     * PLAYER_INFO for this tick agrees about where a player was.
     */
    int obs_x;
    int obs_z;
    int obs_level;
    /** obs - own, i.e. the projection offset the tile carries this tick. All
     *  three are zero for everyone not standing on a deck, which is what makes
     *  a vessel-free world byte-identical to the pre-sailing encoder. */
    int obs_off_x;
    int obs_off_z;
    int obs_off_level;
    /**
     * Did the projection move independently of this player's own feet?
     *
     * The v5 high-resolution section describes a tracked player as WALK STEPS,
     * so the client's copy advances by the steps we send and by nothing else.
     * A boat carrying a standing player moves the observed position with no
     * step to describe it — as does boarding, disembarking and a plane change.
     * Every one of those desynchronises the client's copy silently, so they are
     * all funnelled into the one thing the section CAN say: remove, and re-add
     * at the projected tile in the same packet, exactly as `place_dirty` does
     * for a teleport. This is plan risk R1's answer — the v5 delta state is
     * kept coherent by never letting a projected jump be encoded as a step.
     *
     * What it COSTS, stated because it is visible rather than merely wasteful:
     * a hull under way moves its passengers' projection every tick, so a
     * standing passenger is removed and re-added every tick for as long as the
     * boat sails. Correct — the re-add restates the position absolutely — but
     * it reads as a snap rather than a glide to anyone watching from the shore.
     * The real client's answer is to report deck players inside the BOAT's
     * world view and let its own transform carry them, which needs PLAYER_INFO
     * to be encoded per active world; that is a later phase's shape, not a
     * tweak to this flag.
     */
    int obs_jumped;

    /**
     * Vessel handle this player is NAVIGATING (took the helm), 0 = none.
     *
     * While set, an ordinary ground click stops being a walk request and
     * becomes a STEERING order: handle_move quantizes the clicked tile's
     * bearing from the hull into the 16-point heading and hands it to the
     * vessel — the launch model's "white arrow toward the cursor, click to
     * set the boat's direction" (docs/archive/2026-08/SAILING.md §7), reinterpreted server-
     * side so the wire needs no new packet. Cleared by ::helm again, by
     * stepping/teleporting off the deck, and by the vessel being freed.
     */
    int navigating_vessel;

    /**
     * The navigated vessel's serial (struct ToriRSServerVessel::serial),
     * captured when the helm was taken. Vessel slot handles recycle within a
     * tick, so the handle alone can silently come to name a DIFFERENT hull —
     * every helm consumer must check the serial still matches and drop the
     * helm if it does not, or a stranger's boat steers by this player's
     * clicks. Meaningless while navigating_vessel == 0.
     */
    int navigating_vessel_serial;

    /** Semantic owned boats and a real shore fallback, independent of the
     * reusable deck/uid pools. See torirs_server_vessel_lifecycle.u.h. */
    struct ToriRSServerSailingSave sailing;

    /** Per published view, the vessel serial whose dynamic deck state this
     * observer has received. Shore observers subscribe to visible decks too. */
    int deck_zone_serials[TORIRSSERVER_WEV_VIEW_MAX + 1];

    /*
     * The world this player is in, and where its bytes go.
     *
     * Both used to live on `struct ToriRSServer` — the session as a field, the
     * world implicitly by being the same struct. They are here because a packet
     * is addressed to *a player*: with more than one, "send the inventory" has
     * to know whose. `session` is NULL for a player with no client attached,
     * which is what the selftest runs and what makes every encoder exercisable
     * without a socket.
     */
    struct ToriRSServer* world;
    struct ToriRSServerSession* session;
    /**
     * In the world with no client: its connection went and nothing has logged
     * it out. The reference keeps an x-logged player standing where it was
     * (World.processLogouts) and a GAMERECONNECT re-attaches the new socket
     * to it (World.ts "reconnect a new socket with player in the world");
     * here the same is ToriRSServer_WorldDetachPlayer /
     * ToriRSServer_WorldAttachPlayer. What ends it is the world's logout
     * phase: an idle request after srv->logout_no_connection_ticks,
     * forced after srv->logout_no_response_ticks.
     */
    int detached;
    /** The key of the session last attached: what a GAMERECONNECT must match
     *  to have this player back, connected or not. Written by
     *  ToriRSServer_ClaimKeepKey alone. */
    struct ToriRSServerSessionKey session_key;
    /** The session's end is a logout -- the button's p_logout, the idle
     *  logout, the control link -- and not a lost link: the host removes
     *  the player rather than detaching it. Set by the world's logout phase
     *  once the logout goes ahead, never by a request. */
    int logout_requested;
    /** `[logout]` has run for this session: in the logout phase, on the tick
     *  the logout went ahead (World.processLogouts runs it there, then
     *  removePlayer), or in ToriRSServer_WorldRemovePlayer for a removal that
     *  had no phase (a lost link, the shutdown backstop). Once, either way. */
    int logout_trigger_ran;
    /** `p_logout` ran: the reference's `requestLogout`, resolved by the
     *  world's logout phase (World.processLogouts) on the same tick. */
    int request_logout;
    /** The idle logout's request, the reference's `requestIdleLogout`: the
     *  same deferral, and no refusal message. */
    int request_idle_logout;
    /** The reference's `loggingOut`: a logout that nothing prevents any more
     *  and that waits only for the player's queues. Timers stop, `^accelerate`
     *  long queues come due, and `busy` answers 1. */
    int logging_out;
    /** `p_preventlogout`: no logout before this tick (the reference's
     *  `preventLogoutUntil`), and the line a refused button press shows,
     *  once (`preventLogoutMessage`). */
    int32_t prevent_logout_until;
    int prevent_logout_message_set;
    char prevent_logout_message[256];
    /** What the logout tells the client (enum ToriRSServerLogoutReason): the
     *  button's `requested`; `kicked` for the client's IDLE and the six-hour
     *  limit; `updating` for a shutdown. */
    int logout_reason;
    /** The reference's `lastResponse`: the tick the world last heard any
     *  packet from this player's client, keepalives included. The logout
     *  phase forces out a player silent for srv->logout_no_response_ticks.
     *  TORIRSSERVER_INPUT_TICK_NEVER for a slot with no client (a fixture, a bot). */
    int32_t last_response_tick;
    /** The reference's `lastConnected`: the last tick a session was attached,
     *  stamped by the logout phase. TORIRSSERVER_INPUT_TICK_NEVER: no client. */
    int32_t last_connected_tick;
    /** The tick this session logged in, for TORIRSSERVER_SESSION_LIMIT_TICKS;
     *  a re-attach keeps it. TORIRSSERVER_INPUT_TICK_NEVER: no client. */
    int32_t session_start_tick;
    /** The scene barrier (`login_scene_pending`) is a re-attach's: its
     *  MAP_BUILD_COMPLETE sends the resync, not the login burst. */
    int resume_burst;
    /** The account's session recording, when its record says `record = 1`
     *  (torirs_server_recording.h); NULL otherwise. Set at login after the
     *  init clears the slot, cleared when the player leaves it. */
    struct ToriRSServerRecording* recording;
    /** The bug and abuse reports this account has sent (torirs_server_report.h). */
    struct ToriRSServerReportTally reports;

    /**
     * 1 while this slot holds a player.
     *
     * The pool is never compacted, so this — not `player_count` — is what says
     * whether `players[i]` is anybody. A logout clears it and leaves the hole.
     */
    int active;

    /** Set the instant this pid is freed (`ToriRSServer_WorldPlayerFree`);
     *  cleared by `ToriRSServer_WorldPlayerReap` once every observer's
     *  PLAYER_INFO for this tick has already reported it gone.
     *  `ToriRSServer_WorldAddPlayer`'s free-slot scan treats this exactly like
     *  `active` — a pid cannot be handed to a new login while a client might
     *  still resolve it as the departed player. Same hazard, same fix, as
     *  `ToriRSServerNpc.pending_free` — see docs/archive/2026-08/torirs_server_npc_slot_reap.md. */
    uint8_t pending_free;

    /**
     * Index in the world's pool, and the pid the wire carries.
     *
     * One number, the same on every stream. `UPDATE_PID` carries this — not the
     * 2047 sentinel — because the client uses it to decide which entity in the
     * PLAYER_INFO stream is itself, and every *other* absolute reference to a
     * player (an npc's FACE_ENTITY, most visibly) has to resolve against the
     * same space. Sending 2047 to everybody made each client's self-pid a
     * different player's, so "face pid 34815" meant a different person on each
     * screen. The reference sends the real slot too (`Player.onLogin` ->
     * `new UpdatePid(this.slot, this.members)`).
     *
     * 2047 stays reserved on the wire as the 11-bit add-list terminator, which
     * `TORIRSSERVER_PLAYER_MAX` keeps unreachable rather than the pid allocator
     * having to know.
     */
    int pid;

    /** Bumped whenever this pool slot is assigned to a new login. Never zero,
     *  because zero is the unowned sentinel on ToriRSServerNpc. */
    uint32_t login_generation;

    int x, z, level;
    /** Whether this tick's steps are being run rather than walked. Derived
     *  each tick from `run_toggle` and whether any energy is left. */
    int running;
    /** The player's standing preference: the run orb, and the ctrl-held flag
     *  the client puts on a move request. Mirrored into varp 173 so the orb
     *  draws itself lit. */
    int run_toggle;
    /** The permanent move speed the clients were last told (MOVE_SPEED,
     *  1 walk / 2 run); 1, the client's default, until the first change. */
    int move_speed_sent;
    /** 0..TORIRSSERVER_RUN_ENERGY_MAX. */
    int run_energy;
    /* No prayer state here. The cache's `prayer_<name>` varbits ARE the
     * state — content writes them, and nothing in the engine reads them. There
     * used to be a `prayer_active` mask beside them, and having two copies with
     * the C one authoritative is what kept every prayer rule in C. */
    /** Set the moment hitpoints reach 0 and cleared when they rise again.
     *  Gates everything a corpse must not do; how long that lasts, and what
     *  happens during it, is `[queue,player_death]`. There was a `death_tick`
     *  here, which meant the engine owned the length of a death. */
    int dying;
    /** One-shot: the next `ToriRSServer_CombatHitPlayer` on this player is
     *  self-inflicted — a script that called `damage()` on its own uid, which
     *  is how an overload, a dwarven rock cake and a poison karambwan all hurt
     *  their drinker. The Nightmare Zone's absorption pool must not soak those
     *  (wiki Absorption: "It will not absorb damage the player inflicts on
     *  themselves"), and the damage funnel has no other way to tell a swing
     *  from a sip. Set by the `damage()` opcode, cleared by the funnel. */
    int hit_self_inflicted;
    /** A hit somebody else dealt this player since its last turn: the turn
     *  closes the chat box after its queues (phase_player). Jagex closes a
     *  level-up box on the tick a hit lands, and no chat modal of any kind
     *  stays up across a later tick the recorder is hit on (RSProx: 689
     *  level-up boxes and ~27,000 chat modals; index 4517 [3992], 4555
     *  [3387]). */
    int hit_closes_chat;
    /** Debug invulnerability (`::god`). Gates the one player damage funnel,
     *  `ToriRSServer_CombatHitPlayer`, so every source — npc melee, the Inferno's
     *  queued projectile damage, poison, content's own `damage()` — lands as a
     *  block splat instead of a subtraction.
     *
     *  This is engine rather than content on purpose. A cheat here is normally
     *  a `[debugproc]` (see handle_cheat), but "absorb all damage" is not
     *  something a script can express: content reaches hitpoints only *through*
     *  this funnel, so a content-side flag would still need this same gate and
     *  would only add a second copy of the state. It exists so a profiling run
     *  can move around a live encounter without the death sequence rewriting
     *  the scene mid-measurement. */
    int godmode;
    /** Reject the player's own movement/action packets while leaving the
     *  simulation live. Unlike busy/canAccess this does not pause scripts,
     *  queues, timers, or damage; content owns the duration through
     *  player_lock()/player_unlock(). */
    int action_locked;
    /**
     * Client input waiting for the next tick (ToriRSServer_WorldInput): records
     * of [int name][int len][len bytes] in arrival order, handled and emptied
     * by the tick's client-input phase.
     *
     * Heap, grown on demand up to TORIRSSERVER_INPUT_QUEUE_BYTES: a tick's
     * input is usually a few hundred bytes, and an inline buffer cost every
     * player 32 KB. Released by ToriRSServer_WorldInputFree wherever the slot
     * is cleared (the same places the varp map is).
     */
    uint8_t* input_queue;
    int input_queue_len;
    int input_queue_capacity;
    /**
     * The tick an inbound packet last carried a player INPUT, or
     * TORIRSSERVER_INPUT_TICK_NEVER when this slot has no client to hear from.
     *
     * Not liveness: the client's own keepalives (NO_TIMEOUT, IDLE_TIMER) and
     * its bookkeeping (window status, scene acks) are exactly what this must
     * not count, or it would say "the player is here" about a client left
     * running in an empty room. `ToriRSServer_WorldHandle` sets it for everything
     * else — a click, a walk, a key, a button, a chat line.
     *
     * What reads it is the anti-AFK rule the wiki states on Auto Retaliate:
     * retaliation follows a player for 20 minutes of no input, "after which
     * players stop attacking all together even if they are attacked by
     * monsters". See TORIRSSERVER_AFK_COMBAT_TICKS and ToriRSServer_CombatEngage.
     *
     * The sentinel is for the session-less player an in-process fixture stands
     * up: there is no keyboard for it to fall silent at, and a clock that ran
     * anyway would stop every fixture fight the moment the suite passed 2000
     * ticks. A test that wants the rule writes a tick here and gets the real
     * clock — which is why the sentinel is INT32_MIN and not -1: a fixture
     * arming the clock 2000 ticks back on tick 300 writes a negative number,
     * and that must be a time rather than an opt-out.
     */
    int32_t last_input_tick;
    /** A raid plan's own state for the tick log's raider row (`::tlnote
     *  <text>`, owner_nylocas): the row is the server's, the plan is the
     *  client's, and a member holds no tick log of its own -- so the plan
     *  says its state to the server and the leader's log carries it as
     *  ` state=<text>`. Empty: no note. */
    char ticklog_note[32];
    /** The overhead-icon bits for the appearance block. Content's, through
     *  HEADICONS_GET/SET — the engine neither knows nor asks which prayer put a
     *  bit here, which is exactly the reference's arrangement
     *  (`Player.headicons` + PlayerOps, and no prayer concept anywhere in its
     *  engine). */
    int headicons;
    /** What is mounted in the gameframe's two modal slots (0 = nothing).
     *
     *  CLOSE_MODAL is the client asking to shut whatever modal is up — the X on
     *  a framed interface, and the Escape key. The server is what unmounts, so
     *  without a record of what it opened the request has nowhere to go: it used
     *  to test `bank.open` and return, which made the bank the only interface in
     *  the game that could be closed. Anything a content script opened with
     *  `if_openmain` stayed on screen forever. */
    int mainmodal_group;
    int sidemodal_group;
    /** Has the client been told the shape of the main modal that is about to
     *  mount (TORIRSSERVER_CLIENTSCRIPT_MAINMODAL_BACKGROUND)? The client keeps
     *  the last shape it was told, so a screen that names none would take the
     *  one before it: see ToriRSServer_SendIfOpensub. */
    int mainmodal_shape_told;
    /** What is mounted as a modal in toplevel_display's `displaymodal` (0 =
     *  nothing): the welcome screen, and the fullscreen world map's
     *  floater_blankmodal. Only `busy` reads it: Jagex holds busy = 1 for both
     *  (RSProx 4731/4735 login to Play; 4737 [14]..[18] the map). */
    int displaymodal_group;
    /* Set while ToriRSServer_WorldCloseModalEx runs this player's [if_close]
     * triggers. A trigger that itself calls if_close (the Portal Nexus
     * configuration saves and then closes) re-entered the close, ran the same
     * trigger again and recursed until the stack ran out. */
    int closing_modal;
    /** What is mounted in the chatbox dialogue slot (0 = nothing).
     *
     *  Tracked for the same reason as the two above, and it is the third slot
     *  the reference keeps (`ModalState.CHAT`). Without it a `~chatnpc` was
     *  invisible to the server: the dialogue lived only as a parked script, so
     *  nothing — not Escape, not walking away — could take it off the screen. */
    int chatmodal_group;
    /** Current gameframe root interface id and its modal/floater slots.
     *  Updated by if_opentop; login starts on toplevel_osrs_stretch. */
    int gameframe_iface;
    int gameframe_mainmodal;
    int gameframe_sidemodal;
    int gameframe_floater;
    /** `<top>:helper_content`, where the helper panel mounts. Bound beside the
     *  three above because every gameframe in this cache carries the slot and
     *  the child ids differ between them (12 on the stretch layouts, 39 on
     *  `toplevel`). */
    int gameframe_helper;
    /** Complete root/mount/event authority used to build IF_RESYNC_V2. The
     * gameframe_* fields above are cached aliases for legacy call sites; every
     * interface encoder mutates this registry before writing the packet. */
    struct ToriRSServerInterfaceState interfaces;
    /** Last Display-panel clientMode (0/1/2) from WINDOW_STATUS.
     *  Persisted in the player save; login restores via ~gameframe_set_mode. */
    int client_layout_mode;
    /** The device score this connection's client reported, in tenths
     *  (TORIRS_CONTROL_DEVICE_REPORT); -1 until one arrives. */
    int device_score_x10;
    /** A report arrived and the tick has not applied it yet. */
    int device_report_pending;
    /** The device is locked: fixed mode at TORIRS_DEVICE_LOCK_WIDTH x _HEIGHT,
     *  and WINDOW_STATUS / SETTING_REQUEST changes are refused. */
    int device_locked;
    /** The three chat filter modes as the save recorded them, and nothing
     *  else. The live copy belongs to the friend service, keyed by name37
     *  (torirs_server_friends.h §5.3 decision 4): CHAT_SETMODE writes it there
     *  and `isVisibleTo` reads it there, for names whose player slot is long
     *  gone. These three exist only to carry the modes across a process
     *  restart -- `ToriRSServer_LoadPlayer` fills them and
     *  `ToriRSServer_WorldLogin` spends them on the one `ToriRSServer_FriendsLogin`
     *  call, after which they are not read again.
     *
     *  0 in each encoding is the reference's fresh-character default (public,
     *  private and trade all ON, Player.ts:307-309), so the zeroed slot a new
     *  player is handed and a save written before this key existed both mean
     *  the same thing. Private ON is deliberately NOT
     *  `ToriRSServer_FriendsChatModes`' unknown-name answer, which is OFF
     *  because an unknown name must not be assumed visible. */
    int saved_chat_public_mode;
    int saved_chat_private_mode;
    int saved_chat_trade_mode;
    /** The friends-chat channel this player is talking in: its owner's
     *  base-37 name, 0 for none (torirs_server_friendchat.h). The channel's
     *  member list is the service's; this is the player's side of it, so a
     *  logout knows which channel to leave. */
    int64_t friendchat_owner37;
    /** A FRIENDCHAT_JOIN_LEAVE waiting for its answer: the owner asked for,
     *  and the tick the answer goes out. Jagex answers a join a tick or two
     *  after "Attempting to join chat-channel..." (RSProx index 753 [7..9],
     *  762 [7..8]); 0 owner = nothing pending. */
    int64_t friendchat_join_owner37;
    int friendchat_join_tick;
    /** `[friendchat]` as the save recorded it -- the owner's channel settings
     *  and the channel the player was in at logout -- carried to the one
     *  `ToriRSServer_FriendchatLogin` call like `saved_chat_*` above.
     *  `friendchat_saved` 0 = the save had no section. */
    int friendchat_saved;
    int friendchat_saved_enabled;
    int64_t friendchat_saved_prefix37;
    int friendchat_saved_enter;
    int friendchat_saved_talk;
    int friendchat_saved_kick;
    char friendchat_saved_channel[16];
    /** The login header's clientType / platformType, copied from the session
     *  (see ToriRSServerSession). `ToriRSServer_PlayerIsMobile` reads them:
     *  a mobile client keeps the mobile gameframe (`toplevel_osm`) through
     *  every layout-mode change, and content sees it as %client_mobile. */
    int client_type;
    int platform_type;
    /** Index last chosen in the All Settings panel's shared dropdown list
     *  (settings:dropdown_buttons), or -1. Not a setting on its own: the panel
     *  reuses one list for every row, so the op says which entry was picked
     *  and not which setting it belonged to. handle_window_status is what
     *  gives it a meaning, and consumes it. Session state, never saved. */
    int settings_dropdown_choice;
    /** Energy (hundredths of a percent, 0..TORIRSSERVER_RUN_ENERGY_MAX) and
     *  kilograms last put on the wire, so UPDATE_RUNENERGY and
     *  UPDATE_RUNWEIGHT go out only when the value changed. */
    int run_energy_sent;
    int run_weight_sent;

    /** Absolute destination of the walk in progress, for the arrival check
     *  that clears the client's map flag. -1 when idle. */
    int dest_x, dest_z;

    /**
     * Waypoint queue — LostCity PathingEntity shape.
     *
     * waypoints[waypoint_index] is the tile currently being walked toward;
     * the index counts down to 0 (the final destination). -1 means idle.
     * At most TORIRSSERVER_WAYPOINT_MAX entries; each is a corner (last tile of a
     * straight BFS run), not every tile — advance_player greedily steps toward
     * the current one and re-validates collision each tick.
     */
    struct ToriRSServerStep waypoints[TORIRSSERVER_WAYPOINT_MAX];
    int waypoint_index;
    int last_step_x, last_step_z;
    int follow_x, follow_z;

    /** Steps taken this tick (for "I can't reach that" termination). */
    int steps_taken;

    /** What this walk is *for*, resolved once per tick by phase 5. */
    struct ToriRSServerInteraction interaction;

    /**
     * Bumped by every `ToriRSServer_WorldInteractionSet` / `_clear`, so a caller
     * that ran a script can ask "did it establish an interaction of its own?".
     *
     * This is `Player.nextTarget` in the reference (`Player.tryInteract`), which
     * gets the same answer structurally: it nulls `target` before dispatching
     * and reads back whatever the script left there. That shape is not available
     * here because `ap_range` and `ap_range_called` live *on* the interaction
     * rather than on the player, so clearing it first would throw away the
     * `p_aprange` the ap script is about to call. Comparing a counter is the
     * same question asked from the other side.
     *
     * The field it replaced as a discriminator was `ap_tried`, which happens to
     * work (`interaction_set` zeroes it) and reads as a coincidence.
     */
    unsigned interaction_serial;

    struct ToriRSServerItem inv[TORIRSSERVER_INV_SLOTS];
    struct ToriRSServerItem worn[TORIRSSERVER_WORN_SLOTS];

    /** Per-slot "changed since the last flush" bits, so a tick sends one
     *  UPDATE_INV_PARTIAL with only what moved. Owned by the two registry rows
     *  that adopt them (torirs_server_container.h), not written directly. */
    uint32_t inv_dirty;
    uint32_t worn_dirty;

    /** Every container this player holds, including the backpack, the worn set
     *  and the bank. torirs_server_container.h; freed by
     *  ToriRSServer_ContainerShutdownPlayer before the struct is cleared. */
    struct ToriRSServerContainer containers[TORIRSSERVER_CONTAINER_MAX];

    /** Which extended-info fields to send. Cleared in phase 11. */
    uint32_t masks;
    /** `masks`, `inv_dirty` and `worn_dirty` as the last finished tick shipped
     *  them: the masks copied in phase 11 before it clears them, the dirty bits
     *  before the container flush cleans them. Read-only: client input is
     *  handled inside the tick, so the tick that answers a click has also sent
     *  and dropped what it marked; a test asks here what went out. */
    uint32_t sent_masks;
    uint32_t sent_inv_dirty;
    uint32_t sent_worn_dirty;
    int anim_id;
    int anim_delay;
    /**
     * Appearance idle/walk/run seqs (LostCity PathingEntity readyanim…runanim).
     * Written by READYANIM, TURNANIM, WALKANIM, RUNANIM; put_appearance encodes
     * the seven as p2s. Defaults match the unarmed human_* set the client
     * already assumes at spawn (808/823/819-822/824).
     */
    int readyanim;
    int turnanim;
    int walkanim;
    int walkanim_b;
    int walkanim_l;
    int walkanim_r;
    int runanim;
    /** NPC type used by p_transmogrify; -1 renders the normal player body. */
    int transmog_npc;
    /**
     * `p_animprotect(int)` (LostCity PlayerOps.ts:1236, `animProtect`): while
     * nonzero, `anim()` plays nothing -- not even `anim(null)` -- because the
     * reference's `playAnimation` returns before its priority gate
     * (Player.ts:1923). Content raises it while a stance must not be
     * interrupted (the waxed sled, a greegree) and lowers it on unequip /
     * `~update_all`. Not saved: a fresh login starts at 0, as the reference's
     * new Player does.
     */
    int anim_protect;
    /**
     * `p_temprun` (PlayerOps.ts:1276, `tempRun = 1`): run this route whatever
     * the orb says. Player.ts:674-698 / :720: it holds while the player keeps
     * moving and is cleared by the first movement phase with no route, or by an
     * energy update that leaves under 1% (100 of TORIRSSERVER_RUN_ENERGY_MAX).
     */
    int temp_run;
    /**
     * `p_runblock($ticks, $text)`: until `run_block_until` (a world tick) the
     * player walks whatever the orb or a temporary run says, and the first
     * route that would have run is answered with `run_block_text` once. The
     * Archive Guardian's mushrooms make a raider drowsy this way ("You're too
     * drowsy to run!", RSProx 4297 [455..472]).
     */
    int run_block_until;
    int run_block_told;
    char run_block_text[80];
    int face_entity;
    /**
     * The latch was derived by an immediate interaction
     * (`ToriRSServer_WorldProcessInteraction`, which only the selftests call
     * now -- packet handlers latch and leave it to `phase_player`), not by the
     * turn's own derivation, and the next `phase_player` must not release it.
     *
     * LostCity derives `faceEntity` in processPlayers *before*
     * processInteraction, so a cast already in range faces its target on the
     * tick it fires and lets go on the next. This server resolves that cast
     * inside the packet handler instead, which clears the interaction before
     * any derivation has read it; the next derivation (this tick's, or the
     * next tick's when the packet arrived between ticks) would find nothing,
     * and the mask would ship only the release. One-shot: that derivation
     * consumes it.
     */
    int face_entity_held;
    int face_x;
    int face_z;
    /**
     * Pending loc/obj face point in absolute half-tiles (LostCity targetX/Z).
     * Set by interaction_set for NonPathingEntity targets; consumed by
     * reorient after movement when steps_taken==0. Survives interaction_clear
     * so FACE_COORD can ship on the same tick the op clears the interaction.
     * -1 when idle.
     */
    int face_target_x;
    int face_target_z;
    /**
     * The footprint of `face_x`/`face_z` (and of the pending target): 1 for a
     * square, the loc's rotated size for a loc op. Rev 241 sends a faced loc
     * as its south-west tile plus `sizex`/`sizez` (RSProx, 600 of 601 sized
     * faces over 23 sessions), not as its centre. 0 reads as 1.
     */
    int face_size_x;
    int face_size_z;
    int face_target_size_x;
    int face_target_size_z;
    /**
     * A square or angle face the client still holds (player_face_hold): what
     * the next move has to reset. `face_hold_superseded` is a world op (loc,
     * obj, npc, player) clicked since, whose own face replaces it; the tile is
     * where the player stood when it was last checked.
     */
    int face_hold;
    int face_hold_superseded;
    int face_hold_x;
    int face_hold_z;
    int face_hold_level;
    /** The tick a script last faced a square (`facesquare`), for the release
     *  of an entity face (player_face_release); -1 never. */
    int face_square_tick;
    char say[80];
    /** The last graphic sent this tick, for the classic writers (one graphic,
     *  no slot) and the selftests. */
    int spotanim_id;
    int spotanim_height_delay;
    /** This tick's graphics, one per rev-239 slot: `spotanim_pl` is slot 0,
     *  `spotanim_pl_slot` any. The ToA Kephri dung marker (slot 0) and a
     *  ranged launch graphic (slot 1) land on one tick and both draw;
     *  docs/rsprox-analysis/toa/kephri.md. Read while PMASK_SPOTANIM is set. */
    struct ToriRSServerNpcSpotanim spotanims[TORIRSSERVER_NPC_SPOTANIM_MAX];
    int spotanim_count;
    /**
     * `p_tint` -- the PLAYER_INFO tinting block's six fields, read only while
     * TORIRSSERVER_PMASK_TINT is set (the tick content sent it). Cycles are
     * client cycles relative to arrival; hue/saturation/lightness are the
     * wire's bytes (255 = leave that channel), weight out of 128.
     */
    int tint_start_cycle;
    int tint_end_cycle;
    int tint_hue;
    int tint_saturation;
    int tint_lightness;
    int tint_weight;
    /** `p_faceangle` -- the angle (0 south .. 1536 east) and whether the turn
     *  is instant, read only while TORIRSSERVER_PMASK_FACE_ANGLE is set. */
    int face_angle;
    int face_angle_instant;
    /**
     * Which way the player stands, as the client draws them: 0 south, 512 west,
     * 1024 north, 1536 east. Set by every step taken (to the step's direction)
     * and, on a tick with no step, by the square or angle faced that tick.
     * An entity faced is not stored: `ToriRSServer_PlayerOrientation` answers
     * the way to it. Outlives the tick, unlike the masks it is read from.
     */
    int orientation;
    /**
     * `p_transparency` -- the TRANSPARENCY block's fields, read only while
     * TORIRSSERVER_PMASK_TRANSPARENCY is set: client cycles relative to
     * arrival (signed shorts), the alphas (0 opaque .. 255 gone), and whether
     * the fade starts from `from` rather than the alpha the client shows now.
     */
    int transparency_start_cycle;
    int transparency_end_cycle;
    int transparency_from;
    int transparency_to;
    int transparency_use_start;
    /**
     * `p_exactmove` — the pair `p_locmerge` belongs to. The two tiles the
     * client glides between, in **absolute world** coordinates, plus the cycle
     * window and the reference's 0..3 facing direction
     * (`^exact_north`..`^exact_west`, engine.constant).
     *
     * Stored absolute rather than wire-shaped because the two revisions state
     * the same fact differently and only the encoder knows which one it is
     * writing: the classic block carries scene-local tiles and a direction
     * byte (Client-TS `Client.ts:8202`), the rev-239 block carries signed
     * deltas from the player's own tile and a yaw
     * (`osrs239_entity_info.c` sets `relative` and `facing_is_yaw`).
     * Read only while TORIRSSERVER_PMASK_EXACT_MOVE is set, so phase 11's mask
     * clear is the whole lifetime.
     */
    int exact_start_x;
    int exact_start_z;
    int exact_end_x;
    int exact_end_z;
    int exact_start_cycle;
    int exact_end_cycle;
    int exact_direction;
    /* A yaw (0..2047) the 239+ block sends instead of `exact_direction`'s
     * four, -1 for none: a dodge goes any way its route does (RSProx 4262
     * `angle=663`). `p_exactmove` clears it. */
    int exact_yaw;
    /*
     * `p_dodgewindow(roll, strafe, from, to)`: a move click handled on a tick
     * in [dodge_from_tick, dodge_to_tick] dodges -- up to three steps of its
     * route at once as an exact move with the roll (two or three tiles) or
     * the strafe (one) -- and the rest of the route walks on (RSProx 4262,
     * The Blood Moon Rises; 4300..4315, Ezekiel). The dodge lands when the
     * click is handled, ahead of every hazard judged that tick; `dodge_tick`
     * is the tick the last one landed on (-1 none), the tick's whole move.
     */
    int dodge_from_tick;
    int dodge_to_tick;
    int dodge_seq_roll;
    int dodge_seq_strafe;
    int dodge_tick;
    /**
     * `p_dodgezone(roll, strafe, from, to, sw, ne)`: windows that hold only
     * where the player stands -- a click handled on a tick in [from_tick,
     * to_tick] dodges if the player's tile is inside the rectangle. Ezekiel's
     * swords: only a raider in a flying sword's path dodges on its flight
     * tick (22/22 dodges; 0 of 41 raiders outside every path who moved then).
     * `to_tick` -1 marks a free slot.
     */
    struct
    {
        int from_tick;
        int to_tick;
        int level;
        int x0;
        int z0;
        int x1;
        int z1;
    } dodge_zones[TORIRSSERVER_DODGE_ZONE_MAX];
    /** Every splat this player takes this tick; see struct ToriRSServerHitmark.
     *  The player is the entity that most often takes several at once — in the
     *  Inferno a whole wave lands on them together. */
    struct ToriRSServerHitmark hitmarks[TORIRSSERVER_HITMARK_MAX];
    int hitmark_count;
    /**
     * A healthbar that replaces the hitpoints bar on this tick's splats, set by
     * `hitmark_bar`. Valid only while `bar_override_tick_plus1` is the current
     * tick + 1 (so a zeroed player never has one), and it needs no clearing:
     * next tick's hits fall back to the hitpoints bar.
     *
     * Wintertodt draws Warmth here (healthbar 79), not hitpoints: since the
     * 23 April 2025 update "the Hitpoints bar is no longer shown when being hit
     * by the cold". `bar_override_fill` is already in the bar's own units.
     */
    int bar_override_type;
    int bar_override_fill;
    int bar_override_tick_plus1;
    /** The healthbar `p_headbar_clear` removes, while PMASK_HEADBAR_CLEAR is set. */
    int headbar_clear_type;
    /** This player's damage rolls that hit their own maximum and have not
     *  landed yet; oldest first. See struct ToriRSServerMaxRoll. */
    struct ToriRSServerMaxRoll maxrolls[TORIRSSERVER_MAXROLL_MAX];
    int maxroll_count;
    /** The first of them, mirrored — see the npc's copy of this field. */
    int damage;
    int damage_type;
    int hitpoints;
    int max_hitpoints;
    int chat_colour_effect;
    /** Of a line in a pattern of the speaker's own colours ("pattern04a:"),
     *  colour 12 + n: its n colours, as the client numbers them. */
    uint8_t chat_pattern[TORIRSSERVER_CHAT_PATTERN_MAX];
    int chat_type;
    /** The line the server read, packed again by it: at most
     *  CHAT_HUFFMAN_TEXT_MAX characters, every one of which may take a 22-bit
     *  code, so 80 bytes would refuse an honest line (handle_message_public). */
    uint8_t chat_data[CHAT_HUFFMAN_PACK_CAP(CHAT_HUFFMAN_TEXT_MAX)];
    int chat_len;

    /** Set after a teleport or a rebuild: the next PLAYER_INFO must carry an
     *  absolute placement (move op 3) rather than a step direction. */
    int place_dirty;

    /**
     * The `place_dirty` placement is short enough to animate — clear the *jump*
     * bit and let the client glide there on foot.
     *
     * `PathingEntity.jump` in the reference, inverted so that the default (0)
     * is the snap every other `place_dirty` site wants and only `p_teleport`
     * has to opt out. Ash on the pair: "p_teleport() — a command that
     * 'forcibly' moves the player and enables walk animations if the distance
     * is short ... p_telejump() is an alternative command that forcibly moves
     * the player and never plays walk animations" (docs/archive/2026-08/ASH_MOVEMENT_CORPUS.md
     * §14). The reference reaches the same place from the other side:
     * `teleport()` raises `jump` only on a plane change, and
     * `validateDistanceWalked()` raises it when the tick moved more than two
     * tiles.
     *
     * Firemaking is what this is for. `~push_player` steps you off the fire
     * with `p_teleport(movecoord(coord, -1, 0, 0))`, and with the jump bit
     * nailed to 1 the player blinked one tile sideways instead of walking.
     *
     * Cleared with `place_dirty`, in the same end-of-tick reset — it describes
     * one placement, and a stale glide would animate the next teleport.
     */
    int tele_glide;

    /**
     * The same glide written as the step directions an observer's stream can
     * carry, and how many there are (0, 1 or 2).
     *
     * The local player's section has move op 3 and a jump bit; the tracked
     * section has neither, so a teleport there was a remove plus a re-add and
     * a re-add always snaps. Two tiles or less is one or two steps, so PLAYER_INFO
     * says that instead and never drops the observer's copy — see the note at
     * `SS_OP_P_TELEPORT`, which is also where the reference's own answer
     * (`add(..., other.jump)`) is shown not to port to this client.
     *
     * Zero when the placement is not expressible as steps; observers fall back
     * to the remove/re-add. Cleared with `tele_glide`.
     */
    int tele_glide_steps[2];
    int tele_glide_step_count;

    /*
     * ── What this client has been told about ─────────────────────────
     *
     * Every one of these is a *per-client* view of shared world state, and every
     * one of them lived on the world while the pool held one. The rule they all
     * follow: the world owns the fact, the player owns whether this client knows
     * it yet. Two players standing in different places have different answers,
     * and sharing one set encoded the first player's view to the second.
     */

    /** Ordered list of npc slots this client is tracking — exactly the order
     *  NPC_INFO's tracked section must be written in — plus the membership test
     *  the "entering view" scan needs. Kept as both because the list answers
     *  "in what order" and the flags answer "at all" in O(1). The list is sized
     *  by the wire (an 8-bit count), the flags by the world. */
    int tracked[TORIRSSERVER_TRACKED_NPC_MAX];
    /** `srv->npcs[tracked[i]].generation` as of the tick that npc was last
     *  written into this list. `npc_spawn` can hand the same slot to a
     *  different npc inside one tick (see its own comment on
     *  `ToriRSServer_ZoneNpcRefile`) — the "already tracked" loop below has to
     *  notice that before it treats the new occupant's data as this slot's
     *  continuation, or the new npc's masks (including a same-tick hit) get
     *  spliced onto whatever this client still thinks the slot is. */
    int tracked_generation[TORIRSSERVER_TRACKED_NPC_MAX];
    int tracked_count;
    /**
     * The npc list of each world entity's own world, by view id (deob
     * `World.npcs`): a deck's npcs are told to this client in the deck's
     * NPC_INFO, inside a SET_ACTIVE_WORLD for its view, in the deck's own
     * tiles -- so the hull's motion carries them and no step is needed to say
     * it. The root list above holds no deck npc. `deck_serial` is the hull the
     * list describes; a different hull under the same view id is a new world.
     */
    int deck_tracked[TORIRSSERVER_WEV_VIEW_MAX + 1][TORIRSSERVER_DECK_NPC_MAX];
    int deck_tracked_generation[TORIRSSERVER_WEV_VIEW_MAX + 1][TORIRSSERVER_DECK_NPC_MAX];
    int deck_tracked_count[TORIRSSERVER_WEV_VIEW_MAX + 1];
    int deck_serial[TORIRSSERVER_WEV_VIEW_MAX + 1];
    /* This observer's current npc view radius — see TORIRSSERVER_NPC_VIEW_TILES_MAX.
     * Zero means "not yet initialised"; `npc_view_radius` resolves that to the
     * resting 15 so a player struct that predates this field still works. */
    int npc_view_tiles;
    uint8_t npc_tracked[TORIRSSERVER_NPC_MAX];

    /** The same pair for other players. `tracked_players` holds pool indices
     *  (pids), in the order PLAYER_INFO's tracked section writes them. */
    int tracked_players[TORIRSSERVER_TRACKED_PLAYER_MAX];
    /** `srv->players[tracked_players[i]].login_generation` as of the tick that
     *  pid was last written into this list — the player equivalent of
     *  `tracked_generation`, guarding the same hazard: a pid freed by a
     *  logout and reused by a different login before this client's PLAYER_INFO
     *  caught up would otherwise read as the departed player, still there. */
    uint32_t tracked_player_generation[TORIRSSERVER_TRACKED_PLAYER_MAX];
    int tracked_player_count;
    /** Which pids this client has been told about (either wire's list). */
    struct ToriRSServerPidSet player_tracked;
    /** The options this client shows on other players (SET_PLAYER_OP), bit `slot - 1`.
     *  A click on one it does not show is not the game's client, and is dropped. */
    unsigned player_ops_shown;
    /** An item moved between this player and another this tick (`both_moveinv`): both
     *  are saved when the tick ends, so that a server that dies later cannot find the
     *  item in both saves, or in neither. */
    int save_after_exchange;

    /*
     * ── This client's area ───────────────────────────────────────────
     *
     * `ground_sent[TORIRSSERVER_GROUND_MAX]` was here: one flag per ground slot per
     * client, rescanned flat every tick. It is gone, and what replaced it is
     * not a smaller flag array — it is the area below. "Has this client been
     * told about that obj" turns out to be the wrong question; the right one is
     * "does this client hold that zone", because the answer covers the locs and
     * the replay too, and because it is the question the wire asks.
     */
    struct ToriRSServerPlayerZoneMap zonemap;
    /** What this client calls each npc it is being told about. See the type. */
    struct ToriRSServerPlayerSlotMap npc_slots;
    /** Where this client's hint arrow points, in world terms. See the type. */
    struct ToriRSServerPlayerHintArrow hint_arrow;
    /** Packed zone this client was last in, or -1. */
    int zone_index;
    /**
     * Packed zone index **plus one** of where the ZoneMap has this player
     * filed, 0 for nowhere — the same convention the npcs and objs use.
     *
     * NOT `zone_index` above, and the distinction is load-bearing:
     * `zone_index` is the *window* latch and `ToriRSServer_ZonePlayerReset` sets
     * it to -1 on every scene rebuild so the window is recomputed. Filing off a
     * field that is cleared behind your back would unfile the player on every
     * rebuild and never re-file them, so after 88 tiles of walking nobody could
     * see anybody.
     */
    int zone_filed;

    /** The song this client is currently being played, or -1. Held so entering
     *  a second map square that maps to the same track does not restart it --
     *  a track restarting every 64 tiles is the tell that this is missing. */
    int music_track;
    /** The last MIDI_SONG's envelope (fade-out delay, fade-out speed, fade-in
     *  delay, fade-in speed; a MIDI_SONG_STOP's fade-out and two zeros), for
     *  the tick log's music row. */
    int music_envelope[4];
    /** Region music does not start a track before this tick (`midi_hold`): a
     *  scripted sequence that owns the music -- the Inferno's jump-in is silent
     *  from the landing until its own `midi_song` -- keeps the region's track
     *  from starting under it. -1 when nothing holds it. */
    int music_hold_until;
    /** A square crossed while the player was delayed: its region track waits
     *  for the first tick the delay is over (ToriRSServer_WorldUpdateMap). */
    int music_region_pending;
    /** The music area (k_ToriRSServer_MusicAreas) the player stands in, + 1;
     *  0 for none. Crossing an area's edge inside one square re-picks the
     *  track the way crossing a square does (ToriRSServer_WorldUpdateMap). */
    int music_area_plus1;
    /** The music clock (`ToriRSServer_MusicPlay`): the tick the running track
     *  runs out -- its music-table `duration` + 1 after the row moved to it --
     *  and that row; -1 with no clock. */
    int music_end_tick;
    int music_end_row;
    /** Two ticks after a track ran out: the same row again from the top. */
    int music_replay_tick;
    int music_replay_row;
    /** A jingle's start and end (`ToriRSServer_MusicJingleStarted`): on the
     *  end tick the track the music tab then names comes back, cut; -1 with
     *  no jingle running. */
    int music_jingle_start_tick;
    int music_jingle_end_tick;
    /** An earlier jingle's end still to come when a later one started: each
     *  jingle's end brings the tab's track back (RSProx index 4368 [230] and
     *  [235]; 4646 [5303] and [5311]); -1 with none. */
    int music_jingle_prev_end_tick;
    /** The track the region last chose for the player (music_enter_track,
     *  `midi_song_here`), whatever a script has played over it since; -1
     *  before the first. */
    int music_region_song;
    /** Content's own `%varbit_busy` write, held: `busy` on the wire is this
     *  OR delayed OR a modal open (ToriRSServer_BusyUpdate). */
    int busy_hold;

    /** The ambient soundscape this client is currently running, or -1 for
     *  none. Same latch discipline as `music_track`: the bed is re-sent only
     *  when the id actually changes. */
    int ambient_scape;

    /**
     * The map square whose ambience `ambientsound` was last called for, or -1.
     *
     * A script that owns its square's bed (the QBD arena stops it, because the
     * arena's noise comes from loc emitters) has to survive the map-square
     * latch firing in the *same tick* as the teleport that put the player
     * there. Recording the square the script spoke about makes the latch's
     * "re-establish the world bed" step conditional on the player having
     * actually left that square, so the two cannot fight and the order they
     * run in stops mattering.
     */
    int ambient_script_map_x;
    int ambient_script_map_z;

    /*
     * ── The two coordinate latches `updateMap` holds ─────────────────
     *
     * `lastZone` and `lastMapZone` in `NetworkPlayer.updateMap`, and they are
     * two latches rather than one because the two halves of the zone trigger
     * family are keyed at different granularities: `[zone]`/`[zoneexit]` off the
     * 8-tile zone *including the level*, `[mapzone]`/`[mapzoneexit]` off the
     * 64-tile map square with the level forced to 0. So climbing a ladder
     * re-enters a zone and does not re-enter a map square.
     *
     * **These are deliberately not `zone_index`**, which looks like exactly the
     * right field and is not: `ToriRSServer_ZonePlayerReset` sets it to -1 on every
     * rebuild and on every climb (four call sites), so a trigger latch hung off
     * it would re-fire `[zone,…]` whenever the world's origin moved under a
     * standing player, and swallow the matching `[zoneexit]`. Nothing else may
     * write these two; only `ToriRSServer_WorldUpdateMap` does.
     *
     * Stored as components rather than a packed coord so no unpack is needed to
     * name the zone being *left*. `last_zone_level` and `last_map_x` are -1
     * until the first transition, which is what suppresses the exit at login —
     * the reference gets the same from a fresh `Player` and never resets them,
     * `cleanup()` included.
     */
    int last_zone_level;
    int last_zone_x;
    int last_zone_z;
    int last_map_x;
    int last_map_z;

    /** Origin zone of THIS player's scene window: the scene their client
     *  holds, the collision their movement is judged against, and the origin
     *  every zone-local coordinate sent to them is relative to. Owned by the
     *  per-player rebuild (`maybe_rebuild` / `world_player_scene_build`);
     *  0,0 until the first build. */
    int zone_x, zone_z;

    /** REBUILD_NORMAL owed to this client: it walked out of its window's
     *  margin, its window was rebuilt under it, or it changed level. */
    int rebuild_pending;
    /** A scene build has been attempted at zone_x/zone_z — set even when the
     *  build found no cache, which is the documented cacheless fallback: the
     *  window stays unbuilt (all-walkable collision) but the placement is
     *  decided. maybe_rebuild's skip test keys off THIS, not off the window's
     *  built bit: cacheless, "built" never comes true, and keying off it
     *  re-ran the build — and ZonePlayerReset — for every player every tick,
     *  forever. Cleared with the windows (WorldReset) and by the login
     *  memset. */
    int scene_build_attempted;
    /**
     * The scene-window pool index this player's movement and view are judged
     * against; 0 = none yet. Not `1 + pid`: players whose windows would have
     * the same origin share one (world_player_scene_build), because a window
     * is a pure function of its origin and the windows are kept coherent, and
     * at ~1.5 MB a window that was most of what a player cost. Released with
     * the last player holding it.
     */
    int scene_window;
    /** Which map-instance build this client's scene is a copy of
     *  (`ToriRSServer_MapInstanceGeneration`); 0 = not in an instance. A mismatch
     *  against the instance the player is standing in means the scene it holds
     *  was assembled from a map that no longer exists, and only a fresh
     *  REBUILD_REGION fixes it. See phase_client_out: the allocator reuses
     *  handle AND square, so nothing else distinguishes a re-entry from
     *  staying put. */
    int scene_instance_generation;
    /** Generation of the reservation this player's window was built from, 0
     *  when the window sits on ordinary map (`zone_centre_generation`, stamped
     *  by world_player_scene_build). Distinct from scene_instance_generation:
     *  that one tracks the instance under the player's FEET for the client's
     *  REBUILD paperwork, this one tracks the window's CENTRE so maybe_rebuild
     *  can see a reservation refilled in place under an unmoved window. */
    int scene_built_generation;
    /** Revision-239 login barrier. REBUILD/GPI has gone out, but the client
     *  has not yet reported MAP_BUILD_COMPLETE for that scene. While set, no
     *  player tick state or login/UI burst may advance or be discarded. */
    int login_scene_pending;
    /** Revision-239 barrier for an instance rebuild that moves the local
     *  player to a new absolute placement. REBUILD_REGION has gone out, but
     *  MAP_BUILD_COMPLETE has not returned.
     *  Player scripts, timers, movement and dependent output pause here so an
     *  ephemeral zone event cannot expire while the client is still replacing
     *  its WorldView. */
    int rebuild_scene_pending;
    /** The tick `maybe_rebuild` armed that barrier and sent the rebuild/GPI
     *  prefix: that PLAYER_INFO carried the tick's extended info and the
     *  placement, so phase 11 still clears them on that tick. Left set, the
     *  first PLAYER_INFO after MAP_BUILD_COMPLETE sent them a second time --
     *  every face, fade or splat of an instance move twice, and a zero-length
     *  teleport. */
    int rebuild_prefix_tick;
    /**
     * A temporary, player-scoped normal-world scene shown without moving the
     * authoritative player (Construction scrying). While active, scene-local
     * entity and zone output is withheld because it belongs to the player's
     * real scene. `remote_view_until` is an absolute world tick and guarantees
     * restoration even if the content script that opened the view is aborted.
     */
    int remote_view_active;
    int remote_view_until;
    int remote_view_saved_action_locked;
    /** Set by the login burst, drained by phase 7, so [login] runs inside the
     *  tick rather than ahead of it — per player, so a second login does not
     *  re-run the first player's. */
    int login_pending;
    /** This client's walk ended, so its map flag comes down. */
    int clear_map_flag;

    /** World map overlay state. `worldmap_tile_sent` is the packed coord the
     *  map's varc was last told about, so the refresh only fires when the
     *  player actually moved; `worldmap_opened_tick` is the tick it opened,
     *  which the refresh's three-tick cadence counts from. */
    int worldmap_open;
    int worldmap_tile_sent;
    int worldmap_opened_tick;
    /** The root a phone's map was opened FROM, or 0. A phone does not float
     *  the map over its gameframe: the root switches to toplevel_display for
     *  as long as it is open, and closing it switches back to this. */
    int worldmap_return_top;
    /** This login resumed a dropped session (RECONNECT_OK), which goes
     *  straight back to the game: no welcome screen. */
    int login_reconnect;

    /** This tick's movement, filled in by the tick and consumed by the
     *  PLAYER_INFO encoder: 0 tiles idle, 1 walking, 2 running. */
    int move_dirs[2];
    int move_count;
    /** LostCity `PathingEntity.lastMovement`: the tick after the last one on
     *  which this player took a step (Player.ts processMovement), read by
     *  `p_arrivedelay`. */
    int last_movement;

    /** Player variables. No dirty list beside them: `ToriRSServer_WorldMarkVarp`
     *  encodes the packet at the point of the write, the way the reference's
     *  `Player.setVar` does, so that a script's own ordering against
     *  `if_opensub` survives.
     *
     *  Sparse (torirs_server_varps.h): read and write through
     *  ToriRSServer_Varp / ToriRSServer_VarpPut, never the map directly. Heap
     *  storage, so ToriRSServer_VarpsFree must run before the struct is
     *  cleared, as the bank's shutdown does. */
    struct ToriRSServerVarps varps;

    /** The lines of this player's save the content could not place, written
     *  back by every save (torirs_server_save_kept.h). Heap storage:
     *  ToriRSServer_SaveKeptFree runs wherever ToriRSServer_VarpsFree does. */
    struct ToriRSServerSaveKept save_kept;

    /** Durable POH model. Active instance coordinates and loc handles never
     *  enter this record; Construction content rebuilds those from these room
     *  and decoration rows whenever the owner enters. */
    struct ToriRSServerPohState poh;

    /** Display name of the last house this player entered as a guest, for the
     *  advertisement board's Visit-Last. Session-only. */
    char poh_visit_last[32];

    /** The bank: container 95 plus the settings its interface reads out of
     *  varbits. Heap-allocated, so ToriRSServer_BankShutdown has to run before the
     *  player struct is cleared. See torirs_server_bank.h. */
    struct ToriRSServerBank bank;

    /** The script parked on this player, resumed by phase 5. At most one: a
     *  player is doing one thing at a time, which is also why a new trigger
     *  arriving while one is parked has to be refused rather than queued. */
    struct SSVM_State* active_script;
    /** Tick at which the player stops being delayed. */
    int delayed_until;

    /**
     * Ticks of stun remaining — `p_stun(ticks)`.
     *
     * A stun is not `delayed_until` and not `action_locked`, and the three are
     * deliberately separate:
     *
     *   `delayed_until`  the player's own script is parked. It gates the queue
     *                    drain and the script phases; it does not stop a walk.
     *   `action_locked`  a cutscene-grade time-stop. Everything the player
     *                    could send is refused, interface clicks included.
     *   `stun_ticks`     OldSchool's stun. Movement and every WORLD
     *                    interaction stop; the inventory, the equipment and
     *                    the prayer book keep working.
     *
     * That last distinction is the whole reason this is not just a lock with a
     * timer on it. A stunned player in OldSchool can still eat, drink and flick
     * a protection prayer — it is what makes a stun survivable rather than a
     * death sentence — and `player_action_packet` (which `action_locked` uses)
     * refuses INV_BUTTON and IF_BUTTON along with everything else. Stuns get
     * their own, narrower predicate: `player_stun_blocks_packet`.
     *
     * A countdown rather than an expiry tick, matching `ToriRSServerNpc::frozen_ticks`
     * and for the same reason — the gate is evaluated where the server tick is
     * not always in hand. Decremented once per player phase.
     *
     * The longer stun wins on re-application, exactly as `npc_freeze` does: a
     * second tail swing landing on an already-stunned player must not shorten
     * what the first one bought.
     */
    int stun_ticks;
    /**
     * Script id of the armed `[walktrigger,…]`, or -1.
     * LostCity `PathingEntity.walktrigger` — set by `walktrigger(X)`, cleared
     * when the engine fires it (the script re-arms itself while still frozen).
     */
    int walktrigger;
    /** Candidate tile while an armed walktrigger is executing, packed as a
     *  coord. Zero outside that narrow pre-step window. Encounter controllers
     *  use WALKSTEP_COORD to apply content-owned per-tile traversal rules. */
    int walkstep_coord;

    struct ToriRSServerQueued queue[TORIRSSERVER_QUEUE_MAX];
    /** `Player.engineQueue`. Zone triggers only; see `enum ToriRSServerQueueKind`. */
    struct ToriRSServerQueued engine_queue[TORIRSSERVER_ENGINE_QUEUE_MAX];
    /** The last `seq` handed to an engine-queue entry. */
    uint32_t engine_queue_seq;
    /** Quest-progress vars written since their last report, in the order they
     *  were first written, each with the value it had before that first write.
     *  Drained beside the engine queue: the report runs on the player's own
     *  turn as `[proc,quest_progress_changed](quest, old, now)`. */
    struct ToriRSServerQuestPending
    {
        int32_t row;
        int32_t var;
        int32_t is_varbit;
        int32_t old_value;
    } quest_pending[TORIRSSERVER_QUEST_PENDING_MAX];
    int quest_pending_count;
    /** Interfaces the ENGINE mounted on its own since the last drain -- the
     *  gameframe it builds at login and on a layout switch, the frame's tabs
     *  and the mounts it carries across, `::bank` -- each once, in the order
     *  first mounted. Drained beside the engine queue, one
     *  `[proc,if_opened](interface)` each, so content arms what it did not
     *  open itself. What a SCRIPT opens, the script arms (`~if_opened`
     *  after its `if_opensub`). */
    int32_t if_opened_pending[TORIRSSERVER_IF_MOUNT_MAX];
    int if_opened_pending_count;
    struct ToriRSServerTimer timers[TORIRSSERVER_TIMER_MAX];

    /** Component uids that will release a p_pausebutton wait. Cleared whenever
     *  a script finishes, so a stale button cannot resume the next one. */
    int resume_buttons[TORIRSSERVER_RESUME_BUTTON_MAX];
    int resume_button_count;
    /** The component that released the last wait — what `last_com` returns. */
    int last_com;
    /*
     * The rest of the `last_*` family, which is how a RuneScript interface
     * trigger learns what was clicked: the script is bound to a *component*,
     * and everything about the click that is not the component arrives here.
     *
     * `last_slot` is the grid cell, `last_targetslot` the cell a drag landed
     * on, `last_item` the obj that was in it, `last_verb` the 1-based op index,
     * `last_subop` the rev-239 submenu entry, 1-based as the obj record's
     * `subaction=<op>,<n>,<name>` numbers it (or -1 for a normal op), and
     * `last_int` the number a p_countdialog collected. All -1 / 0 when the
     * last trigger did not carry one, which is the same thing the reference
     * does — a script reading one it was not given gets a sentinel, not a
     * stale value from an unrelated click.
     */
    int last_slot;
    int last_targetslot;
    int last_item;
    int last_verb;
    int last_subop;
    int32_t last_int;
    /*
     * The typed values of the IF_SCRIPT_TRIGGER that entered the current
     * interface trigger (`last_trigger_int(n)`), in the order the clientscript
     * pushed them; the count is 0 for every trigger that did not come from one,
     * so a script reading a value it was not given aborts rather than seeing a
     * stale one. Ints only: a route whose signature carries a string has not
     * been needed, and decoding one into this array would be a guess.
     */
    int32_t last_trigger_ints[TORIRSSERVER_TRIGGER_INT_MAX];
    int last_trigger_int_count;
    /*
     * The other half of a use-on: the item the player was *carrying* when they
     * clicked, as opposed to the thing they clicked on.
     *
     * "Use A on B" has two ids and only one of them is the trigger's subject.
     * The subject is B — the loc, npc, obj or (for `opheldu`) the clicked item;
     * A reaches the script only through these two. Every `*u` handler sets them
     * before the dispatch and nothing clears them afterwards, which is the
     * reference's own behaviour (`Player.clearInteraction` leaves them alone):
     * they mean "the last use-on", not "the current one".
     *
     * `opheldu` additionally *swaps* these with `last_item`/`last_slot` on two
     * of its four lookup rungs, so that a script always finds its own subject
     * in `last_item` whichever of the two items the player picked up first.
     * See `ToriRSServer_ScriptsRunOpheldu`.
     */
    int last_useitem;
    int last_useslot;

    /** The name typed at the login screen: the account. The save file, the
     *  password file, the login claim and the account database are filed
     *  under it, and it never changes. */
    char account_name[32];

    /** The name the world shows: the appearance block, chat, the friend
     *  service (`name37`) and `displayname`. The account name until the
     *  player sets one on Tutorial Island (tutorial_displayname, 558), then
     *  the save's `display_name` (ToriRSServer_WorldChangeDisplayName). */
    char display_name[32];

    /** The last RESUME_P_STRINGDIALOG text no script was waiting for.
     *  Tutorial Island's name box sends its text that way, unprompted, just
     *  before the "Look up name" click that reads it (index 4289 [18]);
     *  `last_string` answers it to a script that has no reply of its own. */
    char resume_string[TORIRSSERVER_RESUME_STRING_MAX];

    /**
     * The staffModLevel this login was given (0 player, 1 player moderator,
     * 2 Jagex moderator): the account's `admin = 1` makes it 2
     * (torirs_server_auth.h), TORIRSSERVER_STAFF_LEVEL can raise it for a
     * harness. It is the crown on the player's chat and private messages and,
     * where passwords are checked, the permission to cheat
     * (ToriRSServer_PlayerMayCheat).
     */
    int staff_level;

    /**
     * 1 for an account with `admin = 1`, whatever the server's settings
     * (`ToriRSServerSession.account_admin`). Unlike `staff_level`, which every
     * scriptrun harness raises to 2 for ::commands, this is the account: it may
     * always cheat (ToriRSServer_PlayerMayCheat), and a new admin character
     * skips Tutorial Island (ToriRSServer_WorldPlaceNewCharacter).
     */
    int account_admin;

    /** 1 for an account with `record = 1`: its sessions are recorded
     *  (ToriRSServer_RecordingLogin). From the login's check
     *  (`ToriRSServerSession.account_record`). */
    int account_record;

    /**
     * The account site's view of this player (torirs_server_hiscoreslog.h),
     * kept only when the world has an `hiscores_log`: the stats and quest
     * points as last queued, which the periodic flush compares against, and
     * the session's start and the experience it started with.
     */
    int hiscores_log_xp_tenths[TORIRSSERVER_STAT_COUNT];
    int hiscores_log_quest_points;
    long long hiscores_log_session_start;
    int hiscores_log_session_xp_tenths[TORIRSSERVER_STAT_COUNT];

    /*
     * `display_name` packed base 37 — the key everything social is filed under.
     *
     * Cached here rather than re-packed at each use because it is the *identity*
     * the friend service knows this player by, and the two must not be able to
     * drift: ToriRSServer_WorldSetDisplayName is the one place that writes both.
     * 0 for a player whose name never arrived (the selftest's, before it is
     * given one), which the service rejects as an invalid name.
     */
    int64_t name37;

    /** This player's own draws: its combat rolls and every `random` in a
     *  script run on its behalf. Read through `ToriRSServer_WorldPlayerRandom`,
     *  which seeds it from `name37` on first use. */
    struct ToriRSServerRandomStream random;

    /**
     * The reference's `socialProtect`: one social packet per tick, spent by the
     * first of the six that arrives and cleared in phase 11 (the reference
     * clears it in `resetEntity`). Read and written only through
     * ToriRSServer_FriendsSocialGate.
     */
    int social_protect;

    /* Combat. `hitpoints` / `max_hitpoints` live with the DAMAGE mask fields
     * above, since the mask is what carries them to the client. */
    /** Npc slot being fought, or -1. */
    /*
     * This player's FOLLOWER (familiar / pet), as an npc slot plus the
     * generation of the npc that occupied it -- not merely "an npc they own".
     *
     * Ownership (ToriRSServerNpc::owner_pid/owner_gen, set by `npc_setowner`) means
     * "this npc is private to this player", which a minigame spawning private
     * npcs uses legitimately. Following is a different and much narrower fact,
     * and there is at most one. Deriving one from the other is what let
     * `npc_findowned` return the Queen Black Dragon -- owned, and the
     * lowest-numbered owned npc in the arena -- as the player's familiar, so
     * `call familiar` teleported the boss to the player.
     *
     * The generation is what makes the link safe across despawn and slot reuse:
     * a stale slot number resolves to nothing rather than to whoever inherited
     * it. -1 / 0 is "no follower".
     */
    int follower_slot;
    uint16_t follower_gen;
    int combat_target;
    int attack_clock;
    /**
     * Tolerance (wiki Tolerance): two 21x21 regions, each centred on a tile, and
     * the ticks spent inside them since the player last left both. Leaving both
     * drops the older region, centres a new one on the tile left from, and
     * restarts the count; an aggressive npc ignores a player whose count has
     * reached the npc's `tolerance` param (`maybe_aggress`). `tolerance_set` 0
     * is "no region yet" — the first player tick centres both on the player.
     * Saved, because logging out is not leaving the area.
     */
    int tolerance_set;
    int tolerance_x[2];
    int tolerance_z[2];
    int tolerance_level[2];
    int tolerance_ticks;

    /*
     * The enemy health overlay's session state (torirs_server_hpbar.c).
     *
     * `linger` is what keeps the panel up across the gap between one npc dying
     * and the next click; the last reading is held with it because by then the
     * slot may belong to somebody else, and re-reading it would put a stranger's
     * hitpoints on the bar.
     */
    int hpbar_open;
    int hpbar_linger;
    int hpbar_last_type;
    int hpbar_last_hp;
    int hpbar_last_max;
    /* `hpbar_hud_npc`: the npc uid the overlay shows ahead of the combat
     * target, 0 for none (a live uid always carries a non-zero generation). */
    int hpbar_npc_uid;
    /* The BOSS the overlay sticks to (npc param `hpbar_hud_boss`): the last
     * one this player attacked, by uid, 0 for none. `hpbar_boss_hold` counts
     * down the ticks a removed boss is still shown; `hpbar_boss_raised` is
     * whether this file, not content, raised `hpbar_hud_boss`. See
     * torirs_server_hpbar.c. */
    int hpbar_boss_uid;
    int hpbar_boss_hold;
    int hpbar_boss_raised;
    /* The last MINIMAP_TOGGLE and HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS this
     * player was sent (a cutscene's lock and unlock). A re-attach restates
     * them: a scene that ended while the link was down sent its unlock to
     * nobody, and the client kept no minimap and no npc or loc ops (the canoe
     * ride, live 2026-12-02: locked [861], unlocked [888] while detached,
     * re-attached [922]). */
    int minimap_toggle_sent;
    int hide_npc_ops_sent;
    int hide_loc_ops_sent;
    int hide_obj_ops_sent;
    /* The held reading's npc was a boss (`hpbar_last_*` above). */
    int hpbar_last_boss;
    /* The npc uid the open panel last read, 0 for none, and whether a script
     * has hidden its body (`if_sethide(hpbar_hud:hp, true)`, a fade's) since
     * clientscript 2376 last showed it. See `ToriRSServer_HpBarNoteSethide`. */
    int hpbar_shown_uid;
    int hpbar_body_hidden;

    /*
     * The helper panel -- see torirs_server_helper.c.
     *
     * `helper_open` is which helper is mounted (a TORIRSSERVER_HELPER_* value,
     * or _NONE), and `helper_arg` the argument its builder was run with. Both
     * are needed rather than a bare open/closed flag: the builders draw once
     * from a RUNCLIENTSCRIPT rather than re-reading a var, so a change of
     * either has to re-run the builder, and only a remembered pair can tell a
     * change from a steady state.
     */
    int helper_open;
    int helper_arg;

    /*
     * Skills. `level` is the base level, `boosted` what a potion or a drain
     * left it at, and `xp` is in tenths of a point — OldSchool's hitpoints
     * award is 4/3 of the damage dealt, which is not an integer, and rounding
     * it every hit loses a third of a point per swing.
     *
     * The hitpoints *stat* and the player's hitpoints are one thing:
     * `boosted[STAT_HITPOINTS]` IS `hitpoints`, kept in step by
     * ToriRSServer_CombatSyncHitpoints, because the client's health orb reads the
     * stat and the hitsplat's health bar reads the DAMAGE mask.
     */
    int stat_level[TORIRSSERVER_STAT_COUNT];
    int stat_boosted[TORIRSSERVER_STAT_COUNT];
    int stat_xp_tenths[TORIRSSERVER_STAT_COUNT];
    /** Stats whose level or xp changed this tick, flushed by phase 10. */
    uint32_t stat_dirty;


    /**
     * 0 male, 1 female. Read by the appearance blob and by `text_gender`.
     *
     * It was a literal `0` in the encoder, labelled "gender: male" by a comment
     * beside it — a constant standing in for state, and `text_gender`
     * cannot be implemented against a comment. `SETGENDER` writes it now, from
     * the character-design panel.
     */
    int gender;

    /**
     * The character's own body, one identity kit per wear position, or -1 for
     * "whatever `player/osrs243/appearance.enum` deals".
     *
     * -1 rather than the default copied in at init, and that is the whole
     * point: idk 0 is a real kit (`hair0`), so a zero could not mean "unset",
     * and a character created before the design panel existed has to keep
     * following the content default when an operator changes it. Only the seven
     * body positions are ever written (4, 6, 7, 8, 9, 10, 11); the other five
     * are where an item is worn and there is no body under a hat to draw.
     *
     * Written by `SETIDKIT`, read by `appearance_slots` /
     * `appearance_identkit_slots` in torirs_server_encode.c.
     */
    int appearance_kit[TORIRSSERVER_APPEARANCE_SLOTS];

    /**
     * The five design recolours: hair, torso, legs, feet, skin.
     *
     * Palette INDICES, not colours — the client owns the five palettes
     * (`k_recol1d` in engine/entity_model_build.c) and recolours the merged
     * model with them, which is why the wire carries one byte each. Zero is a
     * real entry (the first colour of each palette) and is the default, so
     * unlike `appearance_kit` there is no sentinel to keep.
     *
     * Written by `SETIDKIT` (which recolours the part it just set) and
     * `SETIDKCOLOUR`.
     */
    int body_colour[TORIRSSERVER_APPEARANCE_COLOURS];

    /**
     * Packets the world emitted for this session that its wire could not
     * carry, by canonical name (ToriRSServer_WireCountDrop). Printed as a
     * table when the player leaves (ToriRSServer_WireDropTablePrint); an
     * osrs1 session is where it fills up: the 2013 client has no ambient
     * sounds, clans, world entities, ...
     */
    uint32_t wire_drops[PKT_NAME_COUNT];
};

/*
 * The varp namespace's id-to-slot mapping (torirs_server_idslot.h). Every
 * table indexed by varp is indexed by the SLOT, and sized
 * TORIRSSERVER_VARP_SLOTS. The mapping is the identity below
 * TORIRSSERVER_VARP_COUNT until the server pack holds a server-only varp
 * (ToriRSServer_VarbitLoad reads it off the pack's varp records).
 */
const struct ToriRSServerIdSlots*
ToriRSServer_VarpSlots(void);

/** Replace the varp mapping. The loader's, and a test's way to stand up
 *  server-only varps with no pack. Asserts the mapping fits the slots. */
void
ToriRSServer_VarpSlotsSet(const struct ToriRSServerIdSlots* slots);

/** The varp's slot in every table indexed by varp, or -1 for an id the
 *  mapping does not hold (the old `varp < 0 || varp >= TORIRSSERVER_VARP_COUNT`). */
static inline int
ToriRSServer_VarpSlot(int varp)
{
    return ToriRSServer_IdSlot(ToriRSServer_VarpSlots(), varp);
}

/** Report `varp` as undeclared and abort: what ToriRSServer_VarpSlotChecked
 *  does in every build. */
_Noreturn void
ToriRSServer_VarpUndeclared(int varp);

/**
 * The slot of a varp the caller is about to INDEX a table with. A varp the
 * server pack does not declare has no slot (-1); indexing with it would read
 * before the table, so this aborts, naming the varp, in every build --
 * release included, where an assert would be compiled out. ToriRSServer_Varp
 * itself needs no such check: it reads the per-player hash by id and never
 * indexes by slot.
 */
static inline int
ToriRSServer_VarpSlotChecked(int varp)
{
    int slot = ToriRSServer_VarpSlot(varp);

    if( slot < 0 )
        ToriRSServer_VarpUndeclared(varp);
    return slot;
}

/** The varp id at `slot` (0 .. TORIRSSERVER_VARP_SLOTS - 1), or -1 when the
 *  slot holds none: a loop over every varp walks slots and asks this. */
static inline int
ToriRSServer_VarpAtSlot(int slot)
{
    return ToriRSServer_IdAtSlot(ToriRSServer_VarpSlots(), slot);
}

/** The varn's index into ToriRSServerNpc.script_vars, or -1. Identity until
 *  a content load maps the tree's varns (server-only ids fold onto the array
 *  past the client range; torirs_server_idslot.h). */
int
ToriRSServer_VarnSlot(int varn);

/** The vars's index into ToriRSServer.vars, or -1. As ToriRSServer_VarnSlot. */
int
ToriRSServer_VarsSlot(int vars);

/** The varn / vars id stored at a slot, or -1 for a slot no id maps to
 *  (the inverse of ToriRSServer_VarnSlot / ToriRSServer_VarsSlot). */
int
ToriRSServer_VarnAtSlot(int slot);
int
ToriRSServer_VarsAtSlot(int slot);

/** Replace a mapping: the content load's, and a test's. Assert it fits. */
void
ToriRSServer_VarnSlotsSet(const struct ToriRSServerIdSlots* slots);
void
ToriRSServer_VarsSlotsSet(const struct ToriRSServerIdSlots* slots);

/** The varbit's slot in the varbit tables loaded from the server pack, or -1
 *  for an id the pack does not hold. */
int
ToriRSServer_VarbitSlot(int varbit);

/** A player's varp. Unset reads 0, as the dense array's zero fill did. */
static inline int32_t
ToriRSServer_Varp(
    const struct ToriRSServerPlayer* player,
    int varp)
{
    assert(player);
    assert(varp >= 0);
    assert(ToriRSServer_VarpSlot(varp) >= 0);
    return ToriRSServer_VarpsGet(&player->varps, varp);
}

/**
 * Store a player's varp and nothing else: no packet, no side effects. The raw
 * write the loaders and the varbit writers make; script-visible writes go
 * through ToriRSServer_WorldSetVarpOn, which calls this and marks the varp.
 */
static inline void
ToriRSServer_VarpPut(
    struct ToriRSServerPlayer* player,
    int varp,
    int32_t value)
{
    assert(player);
    assert(varp >= 0);
    assert(ToriRSServer_VarpSlot(varp) >= 0);
    ToriRSServer_VarpsPut(&player->varps, varp, value);
}

/*
 * LostCity PathingEntity.setFaceEntity for players.
 *
 * Face the current pathing target every turn: combat first, else a pending
 * npc/player interaction (so walk-to-attack faces during approach), else
 * clear. Mask only on change — FACE_ENTITY is a latch.
 */
static inline int
ToriRSServer_PlayerFaceEntityWanted(struct ToriRSServerPlayer const* player)
{
    assert(player);
    if( player->combat_target >= 0 )
        return player->combat_target;
    if( player->interaction.kind == TORIRSSERVER_INTERACT_NPC )
        return player->interaction.npc_slot;
    if( player->interaction.kind == TORIRSSERVER_INTERACT_PLAYER )
        return TORIRSSERVER_FACE_PLAYER_BASE + player->interaction.npc_slot;
    return -1;
}

static inline void
ToriRSServer_PlayerSetFaceEntity(struct ToriRSServerPlayer* player)
{
    int want = ToriRSServer_PlayerFaceEntityWanted(player);

    if( player->face_entity == want )
        return;
    player->face_entity = want;
    player->masks |= TORIRSSERVER_PMASK_FACE_ENTITY;
}

#include "torirs_server_ids.h"

/** Session gameframe slots — prefer the player's live top after if_opentop. */
static inline int
ToriRSServer_PlayerGameframeIface(struct ToriRSServerPlayer const* player)
{
    if( player && player->interfaces.root_interface > 0 )
        return player->interfaces.root_interface;
    if( player && player->gameframe_iface > 0 )
        return player->gameframe_iface;
    return ToriRSServer_Ids()->iface_gameframe;
}

static inline int
ToriRSServer_PlayerMainmodal(struct ToriRSServerPlayer const* player)
{
    if( player && player->gameframe_mainmodal > 0 )
        return player->gameframe_mainmodal;
    return ToriRSServer_Ids()->com_gameframe_mainmodal;
}

static inline int
ToriRSServer_PlayerSidemodal(struct ToriRSServerPlayer const* player)
{
    if( player && player->gameframe_sidemodal > 0 )
        return player->gameframe_sidemodal;
    return ToriRSServer_Ids()->com_gameframe_sidemodal;
}

static inline int
ToriRSServer_PlayerFloater(struct ToriRSServerPlayer const* player)
{
    if( player && player->gameframe_floater > 0 )
        return player->gameframe_floater;
    return ToriRSServer_Ids()->com_gameframe_floater;
}

static inline int
ToriRSServer_PlayerHelper(struct ToriRSServerPlayer const* player)
{
    if( player && player->gameframe_helper > 0 )
        return player->gameframe_helper;
    return ToriRSServer_Ids()->com_gameframe_helper;
}

/**
 * One queued "this slot's occupant is gone" command — the emitted half of
 * the despawn/reap split (ToriRSServer_WorldNpcFree / ToriRSServer_WorldNpcReap).
 * Mirrors RsprotInfoOp's reader-emits-commands shape, and the real client's
 * own `field956` removal queue (Statics.method13029 in the rev-239 deob):
 * a despawn site doesn't free a slot directly, it emits a command here, and
 * a single reap call later in the tick is what actually acts on it. See
 * docs/archive/2026-08/torirs_server_npc_slot_reap.md.
 */
struct ToriRSServerNpcFreeCmd
{
    int slot;
    /** npc->generation at the moment this was queued — defensive: lets the
     *  reap refuse to touch a slot that was somehow reused before its own
     *  queued command drained (should be structurally impossible, since
     *  `pending_free` blocks npc_spawn's scan until reap runs, but this
     *  costs nothing and matches every other generation guard in this
     *  file). */
    uint16_t generation;
};

/** The player equivalent of `ToriRSServerNpcFreeCmd` — same reason, same shape,
 *  scaled down to `TORIRSSERVER_PLAYER_MAX` pids instead of npc slots. */
struct ToriRSServerPlayerFreeCmd
{
    int pid;
    uint32_t generation; /* player->login_generation at the moment this was queued */
};

#define TORIRSSERVER_POH_BOARD_MAX 256
#define TORIRSSERVER_POH_BOARD_FIELDS 8

struct ToriRSServer
{
    /*
     * The world's cache, opened once by whoever made this server
     * (ToriRSServer_CacheOpen: main, the embedded host, the selftest) and
     * closed when it is done with it (ToriRSServer_CacheClose). Every module
     * that reads the cache reads it through this handle: the scene's map
     * squares, the map-instance pool's sweep, the chat split's font metrics,
     * scriptrun's bots. Nothing opens the cache directory for itself.
     *
     * Read-only: nothing in the server writes to the cache. NULL when no cache
     * was found at the configured directory; the world then runs without
     * collision or map instances, and ToriRSServer_CacheOpen said so once.
     */
    struct RSCache_Dat2Disk* cache;
    /*
     * Where this world's bytes go, or NULL for a world with no client at all —
     * which is what the selftest runs, and what makes every encoder testable
     * without a socket.
     *
     * The session owns the transport, both ISAAC ciphers and the login state
     * machine. None of that is world state, and keeping it here is what used to
     * make "the server" and "this connection" the same struct. It is also what
     * an in-process host replaces: the world cannot tell whether the session
     * behind this pointer is a socket or a pair of byte queues.
     */
    /*
     * The players in this world.
     *
     * A pool rather than a single embedded `struct ToriRSServerPlayer`. That field
     * made "the server", "the world" and "this connection" one struct, so a
     * second player was not a change but a rewrite of every signature — and it
     * is also exactly the struct that wants saving, so persistence was blocked
     * behind the same thing.
     *
     * `players[i].active` says whether a slot holds anyone; the pool is *not*
     * compacted, because `pid` is the slot index and the wire carries it — moving
     * a player would rename them mid-session to every client tracking them.
     * `player_count` is therefore a high-water mark to iterate to, not a
     * population count.
     */
    struct ToriRSServerPlayer players[TORIRSSERVER_PLAYER_MAX];
    int player_count;

    /** Pids freed this tick via `ToriRSServer_WorldPlayerFree`, awaiting
     *  `ToriRSServer_WorldPlayerReap` — the player equivalent of
     *  `npc_free_queue`. Sized to the whole pool for the same reason: it
     *  can never overflow. */
    struct ToriRSServerPlayerFreeCmd player_free_queue[TORIRSSERVER_PLAYER_MAX];
    int player_free_queue_count;

    /*
     * World-owned containers — the `scope=shared` half of the registry.
     *
     * Structurally empty today and that is the honest state: `scope` is decoded
     * from LostCity's *server-side* inv.dat, and this tree has no `fields/inv.ini`
     * and no `[namespace:inv]` for it to live in, so ToriRSServer_ContainerScope
     * classifies everything as per-player. The table and the branch exist so
     * that adding the classifier is a one-function change rather than a rewrite
     * of every resolve site — which is what the three-case `container_for` would
     * have forced. See torirs_server_container.h.
     */
    struct ToriRSServerContainer world_containers[TORIRSSERVER_WORLD_CONTAINER_MAX];

    /**
     * World-shared variables — the `vars` half of the `%name` domain.
     *
     * Zeroed with the world, never saved and never transmitted: a shared var is
     * a fact about *this* world's run, and a client is told about it only
     * through whatever a script chooses to write into a varp. There is no
     * per-player copy and no dirty set, which is the whole point — two players
     * reading the same id read the same value in the same tick.
     */
    int32_t vars[TORIRSSERVER_VARS_COUNT];

    /** Whose turn it is — see the header comment. Never "the player". */
    struct ToriRSServerPlayer* active_player;

    /**
     * The script state whose command is executing right now, or NULL between
     * commands. Borrowed, and only valid for the length of one
     * `ToriRSServer_ScriptCommand`, which sets and restores it. Read by
     * diagnostics that want to name the script behind an engine effect (the
     * zone's same-tick loc_anim check); nothing may act on it.
     */
    struct SSVM_State* script_command_state;

    /**
     * Content messages (`ToriRSServer_Say`) asked for while a script command
     * was executing: a bank deposit's "Your bank is full" from
     * `inv_moveitem_uncert`, a top-level `trigger_decline`'s "Nothing
     * interesting happens". They run when the outermost script run returns
     * (`script_execute`), as scripts of their own, instead of inside the
     * command -- where the script debugger could not hold them and the outer
     * script would go on as if they had finished. Each names the player it is
     * for.
     */
    struct ToriRSServerSayDeferred
    {
        struct ToriRSServerPlayer* player;
        char name[64];
        char arg[128];
        int has_arg;
    } say_deferred[TORIRSSERVER_SAY_DEFERRED_MAX];
    int say_deferred_count;

    /**
     * The server's player when the executing command began, before
     * `ToriRSServer_ScriptCommand` pointed `active_player` at the script's own
     * (a `huntnext`/`p_finduid` binding). NULL in an npc script, which runs
     * with none. The ops that name a hit's DEALER read this, not
     * `active_player`: an npc timer that found the arena player and then
     * damaged them is not that player hitting themselves.
     */
    struct ToriRSServerPlayer* command_turn_player;

    int tick;

    /**
     * The last projectile a script aimed at an entity: the tick it was sent,
     * its wire target (`slot + 1` for an npc, `-pid - 1` for a player) and the
     * client cycle it lands on (`tick * TORIRSSERVER_CLIENT_CYCLES_PER_TICK +
     * duration`). A queue armed on that entity in the same tick takes the
     * landing cycle with it (`ToriRSServer_ProjectileLandCycleFor`).
     *
     * The hit's TICK is content's (OSRS's hit-delay formula, which Blert
     * calibrates); the flight is the projectile's own, and is longer -- a
     * shortbow at distance 1 hits on the next tick and its arrow lands 51
     * cycles out. The splat used to be sent with delay 0 and so appeared
     * while the arrow was still in the air.
     */
    int projectile_tick;
    int projectile_target;
    int projectile_land_cycle;
    /**
     * The next SCRIPTEDPROJ_ADD `slot`. The client files a scripted projectile
     * under its slot and ignores an add for a slot it already holds (deob
     * class278.field3437: `field1698.method14323(slot) == null`), so each shot
     * takes a fresh one; Jagex's count up by one a shot (RSProx 4301 [1140]:
     * 5349, 5350, 5351).
     */
    int scriptedproj_slot;
    /** While a queued hit runs: the landing cycle its entry carried, else 0.
     *  Hitmarks added then wait for it (`ToriRSServer_HitClientDelay`). */
    int hit_land_cycle;
    /** While a player's queue entry runs: its `armed_on_npc_turn`, else 0. */
    int queue_armed_on_npc_turn;

    /** Whether `map_members` reports this as a members world to content.
     *  Defaults to 1 (members) at construction — content ported from the
     *  reference is written for a members world, and `SS_OP_MAP_MEMBERS`
     *  used to be a hardcoded constant for exactly that reason. Set
     *  `TORIRSSERVER_MEMBERS_WORLD=0` to force it to 0 for free-world testing. */
    int members_world;

    /**
     * The world events switched on: holiday content that is part of every
     * pack and appears only while its name is here (`world_event("name")`,
     * `.spawn` sections headed `==== NPC event=name ====`). Read from
     * `TORIRSSERVER_EVENTS` (comma-separated) at boot and switched live by
     * `world_event_set`; a switch re-runs the static spawn roster, so the
     * event's npcs come and go on that tick. Not a lane: one pack, one tree.
     */
    char world_events[TORIRSSERVER_WORLD_EVENT_MAX][TORIRSSERVER_WORLD_EVENT_NAME];
    int world_event_count;

    /**
     * Minutes `::clockskip` has moved this world's wall clock forward; added
     * to every CLOCK_REALTIME read content can see (`date_minutes`,
     * `date_runeday`, through ToriRSServer_WorldRealtimeMs). A real-time wait
     * -- a crop, a brew, Forgettable Tale's kelda patch -- is a grind by
     * another name, and this is its documented fast-forward
     * (docs/QUEST_SERVER_CHEATS.md). Only ever grows, so every deadline
     * content compares against stays monotonic. World state for the life of
     * the process: never saved, never checkpointed.
     */
    int clock_skip_minutes;

    /**
     * The account whose NEXT login shows the welcome screen though this world
     * is a content test's (login_shows_welcome skips it under
     * TORIRS_CONTENT_TEST): `::welcome` names the player who typed it, the
     * login that claims it clears it. Empty: none. The way a test reaches the
     * screen through the real login, never saved.
     */
    char welcome_next_login[32];

    /**
     * 1: this world's date is its ticks (2026-01-01T00:00Z plus 600 ms a
     * tick, ToriRSServer_WorldRealtimeMs), as a seeded run's is, without
     * reseeding anything else. Set once, when an embedded server starts under
     * a client whose frames are not the wall clock's (App_FrameLocked:
     * `--unlocked`, TORIRS_MAX_FRAMES -- the conformance gate, quest runs) --
     * ToriRSServer_EmbedDateFromTicks. Such a run must not depend on when it
     * ran: read off the wall, `date_vars` (varp3077, transmitted every tick)
     * carried the seconds and milliseconds the machine happened to be at,
     * and moved a later cheat a tick (drive.camera_aim, 2026-12-01). Never
     * cleared, so the date only ever moves forward. 0 in a socket server and
     * in a wall-clocked embed.
     */
    int date_from_ticks;

    /** 1 once ToriRSServer_WorldInit has built the scene and the entities. Both
     *  hosts call that on every login, so this is what stops the second one
     *  respawning the roster under the first player. */
    int world_built;

    /** The host is shutting down: the logout phase forces every player out
     *  (the reference's `World.shutdown`), told `updating`. */
    int shutting_down;

    /** The logout phase's two clocks, in ticks, from the revconfig's `[logout]`
     *  section (ToriRSServer_LogoutClocksLoad): an idle logout after this long
     *  with no connection, a forced one after this long with nothing heard.
     *  0 until loaded. */
    int32_t logout_no_connection_ticks;
    int32_t logout_no_response_ticks;

    /** 1 once the npc pool exists and the roster may be stood up into it.
     *  `ToriRSServer_WorldSceneRebuild` runs before `ToriRSServer_WorldBuildEntities`
     *  at login — it has to, collision comes first — and that rebuild would
     *  otherwise realise the roster into a pool the build is about to memset. */
    int static_spawns_live;
    /** Roster entries currently standing, for the boot line and for anyone
     *  asking why the world holds fewer npcs than the tree states. */
    int static_npcs_live;

    /** Origin zone of the world's ROOT collision window — the window world
     *  logic with no player in hand (npc wander, hunts, timers) falls back to,
     *  and one of the centres the static npc roster is stood up around.
     *  Anchored at WorldInit's home zone and never moved by walking: each
     *  player carries their own window origin (`players[i].zone_x`) and the
     *  per-player rebuild moves those instead. */
    int zone_x, zone_z;

    struct ToriRSServerNpc npcs[TORIRSSERVER_NPC_MAX];
    /** One past the highest slot ever spawned into. The per-tick phases walk
     *  this rather than the pool: the cap is a memory ceiling now, not the
     *  roster, and iterating 2048 slots to find 63 npcs would make it read like
     *  one. */
    int npc_slot_max;

    /** Slots freed this tick via `ToriRSServer_WorldNpcFree`, awaiting
     *  `ToriRSServer_WorldNpcReap` (called once, from phase_cleanup, after
     *  every player's NPC_INFO for this tick has already gone out). Sized to
     *  the whole pool: at most one command per currently-active npc can ever
     *  be pending between reaps, so this can never overflow. */
    struct ToriRSServerNpcFreeCmd npc_free_queue[TORIRSSERVER_NPC_MAX];
    int npc_free_queue_count;

    /**
     * The world cut into 8x8 zones — entity lists, loc records and this tick's
     * event buffers. Opaque; owned by torirs_server_zone.c, which is where the whole
     * design is written down. This is the durable record of every loc mutation
     * in the world, because the scene is not: it is re-read from the cache
     * whenever the origin moves.
     */
    struct ToriRSServerZoneMap* zone_map;

    /* The npc tracking set is per *player* — `ToriRSServerPlayer.tracked` — because
     * NPC_INFO's deltas are relative to whoever is being written to. It lived
     * here while the pool held one, and encoded the same npcs for everybody. */

    /* `rebuild_pending`, `login_pending` and `clear_map_flag` were here. All
     * three describe one client's session rather than the world's state, and
     * with a pool they have to: a second player logging in must not re-run the
     * first one's [login], and one player's walk ending must not clear the
     * other's map flag. They are on `ToriRSServerPlayer` now. */

    /** The draws that belong to no entity -- see
     *  `struct ToriRSServerRandomStream`. Nothing that runs per tick per npc
     *  may touch it: that is what coupled every npc in the world. `.script`
     *  is seeded by ToriRSServer_ScriptsInit, `.engine` by WorldInit. */
    struct ToriRSServerRandomStream world_random;

    /** The stream whose `.script` state is loaded into `script_env->rng`
     *  right now, or NULL between scripts. Lets a script that runs another
     *  script synchronously hand the VM register back intact. */
    struct ToriRSServerRandomStream* script_random_loaded;

    /** How many npcs have LEFT each spawn key (tile, plane, type): the
     *  `life` `npc_random_seed` mixes in. Without it every npc allocated on a
     *  key whose last holder was freed (a `::spawn`, a content `npc_add`, a
     *  boss re-spawned for a second attempt) replayed the identical stream,
     *  so its drop was a function of how many draws the fight used: 40
     *  `::spawn imp` kills at one tile gave 14 beads and never a yellow one
     *  (seam29). Counted at free, so a key that never loses an npc (every
     *  boot spawn; a respawn keeps its struct) seeds exactly as before. Open
     *  addressing; key 0 is empty (every spawn key has bit 62 set). */
    struct
    {
        uint64_t key;
        uint32_t lives;
    } npc_seed_lives[TORIRSSERVER_NPC_SEED_LIVES];

    /** The run's world seed, mixed into every npc stream `npc_random_seed`
     *  starts: `ToriRSServer_NpcRunSeedFromName` of TORIRSSERVER_RUN_NAME,
     *  read once by `ToriRSServer_WorldInit` before the first spawn. Without
     *  it an npc's rolls were a function of its spawn tile and life alone, so
     *  every test name replayed one boss and one set of Maiden crab layouts
     *  per spawn tile (owner, 2026-10-07: each run name is its own scenario,
     *  deterministic per name). The quest gate sets the variable to the
     *  account the hosting client logs in as -- a party's leader, so every
     *  seat shares one seed. 0 is "no run seed": the old tile-and-life
     *  streams exactly, which is what a server with no run name (or with
     *  TORIRS_NPC_SEED_LEGACY=1) gets. */
    uint64_t npc_run_seed;

    /** Selftest affordance: nonzero means scripts draw straight from
     *  `script_env->rng` as the test seeded it (`SSVM_EnvSeed`), with no
     *  per-entity swap. Never set outside a selftest. */
    int script_random_pinned;

    /** The `last_int` the NEXT trigger dispatch must give its script, and
     *  whether one is stated. Set only across `ToriRSServer_ScriptsRunTriggerLastint`
     *  (the npc queue) and restored after — a scalar rather than a parameter
     *  because the value has to survive `run_trigger_impl`'s script lookup and
     *  its two refusal paths without every dispatcher growing an argument it
     *  would pass -1 for. */
    int32_t pending_last_int;
    int pending_last_int_valid;
    /** Whether the player the NEXT ai_* dispatch binds dealt its hits, read
     *  the same way: set across `ToriRSServer_ScriptsRunTriggerLastint` (1)
     *  and `ToriRSServer_ScriptsRunNpcQueue` (the entry's `hero_deals`).
     *  Every other ai trigger's player is context only. */
    int pending_ai_player_deals;

    int verbose;

    /*
     * Npc TYPES this session has been told never to START a fight with a
     * player — `::passive <npc_symbol>`, `::passive off <npc_symbol>`.
     *
     * A TEST AFFORDANCE, and the reason it is a set of TYPES rather than a
     * flag on an npc is the npc pool: static spawns are stood up around a
     * player's zone window and retired when it moves, so a setup line run at
     * the fixture's Lumbridge spawn would find no Mort'ton npc in the pool to
     * flag at all, and the four Afflicted types would walk back in aggressive
     * the moment the test arrived. That is a setup cheat that silently does
     * nothing, which is the one bug docs/archive/2026-09/QUEST_SUITE_KIT.md's phase 1 exists
     * to kill. A type is a fact the window cannot retire.
     *
     * Read at the two decision points where an npc takes a player as a target
     * and nowhere else — aggression (`maybe_aggress`) and retaliation
     * (`ToriRSServer_CombatHitNpc`), both torirs_server_combat.c. A passive
     * npc is still attackable, still answers every op, still talks, still
     * takes damage and still dies: what it does not do is claim the player
     * under single-way combat and refuse him every other target for eight
     * ticks after each swing.
     *
     * Zero-init is "nothing is passive" — the count is 0 and nothing reads
     * the array past it, which matters because npc type 0 is a real type.
     */
    int passive_npc_types[TORIRSSERVER_PASSIVE_NPC_TYPES_MAX];
    int passive_npc_type_count;

    /**
     * May a player's summoned helper swing in a SINGLE-way combat area?
     *
     * Read by content through `combat_assist_singles()`, and by nothing in the
     * engine — this is policy, not mechanism, and the engine's job is only to
     * hold it somewhere a script can reach and an operator can change.
     *
     * ## Why it is a flag at all
     *
     * Pre-EoC, a familiar could not help in a single-way area, because the
     * player and the familiar are two attackers on one victim and single-way
     * means one. That is the rule this tree's Summoning port implements, and
     * `~summoning_familiar_engagement` states it as `map_multiway` on all three
     * parties. It is also, for a modern player, the rule that makes a combat
     * familiar do nothing almost everywhere: the Evolution of Combat made
     * virtually the whole world multi in 2012 and the map this server runs
     * predates that.
     *
     * OldSchool solved the same problem later and differently, with thralls
     * (Arceuus, 2019). A thrall assists in single-way, and the reason it can is
     * a *narrower* rule rather than an exemption: per the OSRS Wiki's Thrall
     * page and Single-way combat page, a thrall attacks the target its owner is
     * attacking and nothing else, generates no aggression of its own, and its
     * damage "counts as damage dealt by the player that summoned it". Nothing
     * about it is a second combatant — it is the owner's damage arriving from a
     * second model — so single-way's one-attacker rule is never actually
     * broken. (Thralls also ignore accuracy and cannot attack players; neither
     * carries over here, and familiars keep rolling their own accuracy.)
     *
     * So the flag selects between two coherent rules, not between correct and
     * lax: off is the pre-EoC rule the port reproduces, on is the thrall rule,
     * and the thrall rule's conditions are enforced either way — content still
     * refuses to let a familiar pick its own target or start a fight its owner
     * is not already in. `npc_combatplayer` is the primitive that makes "my
     * owner is who this npc is fighting" answerable, and without it the on
     * position could not be implemented safely.
     *
     * Default ON, disabled with `TORIRSSERVER_FAMILIAR_SINGLES=0`. Only Summoning
     * content reads it, and that content is compiled out of the ordinary script
     * pack entirely, so "on by default" means "on wherever Summoning is on".
     */
    int familiar_singles_assist;

    /**
     * Whether a fresh login must present the name's password
     * (torirs_server_auth.h). Zero at construction, so the in-client embedded
     * world, the selftest and the bot runs never check; torirs_server_main.c
     * turns it on for a socket server not in development mode
     * (`--dev`, TORIRSSERVER_DEV, the dev_/alt_/bank_torirsserver builds).
     */
    int check_passwords;

    /**
     * 1: the client's IDLE is not answered with a logout. A development
     * socket server (`--dev`: an editor session's world among them) sets it,
     * because a play client waiting on a Submit's build for minutes is not
     * away: the idle logout dropped it before the reload it was waiting for.
     * The six-hour limit still applies. Zero at construction (the selftest
     * and the bot runs keep the reference's rule).
     */
    int idle_logout_off;

    /**
     * 1: a player whose connection closes asks to log out at once (an idle
     * logout: a hold such as combat still defers it), instead of staying in
     * the world for the no-connection ticks waiting for a reconnect. A
     * development socket server sets it: an editor session's play client
     * that was stopped or killed must read as offline (the Accounts panel's
     * edits go offline, the next Submit starts the client again), not as a
     * player online for another 30 s. Zero at construction (the reference's
     * rule).
     */
    int logout_on_disconnect;

    /**
     * The name this world gives the account server
     * (accountserver/account_server.h) when it asks for a character's lease:
     * TORIRSSERVER_WORLD, or "<host>:<port>". Set by torirs_server_main.c for
     * a world that checks passwords -- whose every login then takes the
     * character and its save from that server, keeps the save in the world's
     * own directory while the character plays, and hands it back at the
     * logout -- and "" everywhere else.
     */
    char player_world[64];
    /** This run of the world: random at its start (ACCOUNT_BOOT_HEX), so a
     *  hello that arrives late lets go of only what an earlier run held. */
    char player_boot[17];
    /**
     * Whether a web login is staff (a linked player account with admin = 1),
     * for the control link's HELLO behind the gate: the player account
     * server's answer (AccountClient_LoginIsStaff), set by torirs_server_main.c
     * with `player_world`. A function here rather than a call, because the
     * control link is also built into the client, which has no player account
     * server; only a gated world asks, and a gated world always has one.
     */
    int (*login_is_staff)(const char* login);

    /**
     * The account server's queue (torirs_server_hiscoreslog.h): logins,
     * stats, logouts and adventure log lines, emptied into the spool by the
     * socket host after every tick. NULL records nothing;
     * torirs_server_main.c makes one only for a world that checks passwords.
     */
    struct ToriRSServerHiscoresLog* hiscores_log;
    /**
     * Where the socket host sends `hiscores_log` (torirs_server_hiscoreslink.h):
     * the spool and the account server's socket. Standalone only; set with
     * `hiscores_log` by torirs_server_main.c, and never touched by the world.
     */
    struct ToriRSServerHiscoresLink* hiscores_link;
    /** What was last said aloud, for an abuse report's evidence
     *  (torirs_server_report.h); NULL until somebody speaks. */
    struct ToriRSServerSaid* said;
    /** The UTC day the old reports were last deleted (ToriRSServer_ReportTick). */
    long long reports_swept_day;

    /**
     * Behind io_server's sign-in gate (`--gate`, TORIRSSERVER_GATE=1;
     * torirs_server_auth.h): a WebSocket must present the gate's ticket
     * cookie and raw TCP is refused, so the game socket is as closed as the
     * page. The ticket is a
     * web login, not a player; the game login is checked as ever after it.
     * Only with check_passwords.
     */
    int gate;

    /** Non-NULL only under the selftest; see ToriRSServer_CaptureBegin. */
    /** Generation of the reservation the current scene was built from, 0 when
     *  the scene is ordinary map. See `scene_centre_generation`. */
    int scene_built_generation;
    struct ToriRSServerCapture* capture;
    /**
     * The in-process script runner's perception feed (torirs_server_scriptrun.c):
     * called by ToriRSServer_Send with every payload addressed to `player`,
     * before the session check, so a sessionless bot receives what a client
     * would. NULL everywhere else.
     */
    void (*packet_sink)(
        struct ToriRSServerPlayer* player,
        int opcode,
        int pkt_name,
        const uint8_t* payload,
        int len,
        void* ctx);
    void* packet_sink_ctx;
    /** The same feed for control frames (ToriRSServer_SendControl). */
    void (*control_sink)(
        struct ToriRSServerPlayer* player,
        int type,
        const uint8_t* payload,
        int len,
        void* ctx);

    /**
     * Which revision's bytes this world writes. See torirs_server_wire.h.
     *
     * On the world rather than on the session because a packet is built once
     * and addressed to a player: the encoders reach it as `player->world`, and
     * making it per-session would mean one tick's PLAYER_INFO had to be encoded
     * once per connected revision. Selected at boot by `--rev` / TORIRSSERVER_REV,
     * and NULL is read as revision 230 so nothing that never sets it changes.
     */
    const struct ToriRSServerWire* wire;

    /** Objs on the floor. Flat rather than zone-bucketed: 256 entries scanned
     *  once a tick is nothing, and a zone index would be the only structure in
     *  the mock that has to be kept consistent under a rebuild. */
    struct ToriRSServerGroundObj ground[TORIRSSERVER_GROUND_MAX];

    /**
     * The ground obj the *next* trigger dispatch should make active, as
     * `ToriRSServer_WorldObjHandle` encodes it. 0 means none.
     *
     * One-shot, and set by the dispatch site immediately before it calls
     * `ToriRSServer_ScriptsRunTrigger`. `[opobj<n>]` is the only trigger with an
     * obj subject, so widening the shared `run_trigger` signature — which all
     * nineteen of its call sites would then pass 0 to — buys nothing.
     * `run_trigger_script` consumes and clears it, and the call site clears it
     * again, so a lookup that finds no script cannot leak it into the next
     * trigger. The npc slot rides as a parameter instead only because it
     * predates this.
     */
    intptr_t pending_active_obj;

    /**
     * The npc the *next* trigger dispatch should make the SECONDARY active npc,
     * as `slot + 1`; 0 means none.
     *
     * Same one-shot shape and the same reason as `pending_active_obj` above:
     * `[ai_opnpc<n>]` is the only trigger whose script is about two npcs, so the
     * shared `run_trigger` signature stays as it is and this carries the second
     * one. `run_trigger_script` consumes and clears it.
     */
    int pending_active_npc2;

    /**
     * `trigger_decline`: the script that just ran said the interaction is not
     * its business.
     *
     * Set by the opcode, cleared by the resolver immediately BEFORE it runs each
     * rung and read immediately after, so a script that itself fires another
     * trigger cannot leak a decline outward and a stale one cannot survive into
     * the next dispatch.
     */
    int trigger_declined;

    /**
     * How many chained resolvers are on the stack.
     *
     * `trigger_decline` needs to know whether there is a rung below it to fall
     * to. Called from a `[proc]`, a queue entry or a `[debugproc]` there is no
     * chain at all, so the opcode answers with the message itself rather than
     * leaving the click silently unhandled.
     */
    int trigger_dispatch_depth;

    /**
     * Every rung of the dispatch that just finished declined.
     *
     * The dispatch answers its caller with `TORIRSSERVER_TRIGGER_NONE`, because from
     * the player's side "content looked and said no" and "content binds nothing"
     * are the same event and get the same message. They are NOT the same to
     * `ToriRSServer_ScriptsFallback`, which is the whole reason this is a separate
     * field: an engine fallback stands in for content that is *missing*, and
     * running one here would open a door because content declined to.
     * Set by the resolver, consumed and cleared by `ToriRSServer_ScriptsFallback`,
     * and cleared at the head of every dispatch so it cannot leak.
     */
    int dispatch_declined;

    /**
     * The `find-all then iterate` cursor.
     *
     * `npc_findallany` / `loc_findallzone` / `huntall` fill it and the matching
     * `*_next` walks it, setting the active entity each step so the loop body
     * can read `npc_type` and friends. One cursor, not one per script: the
     * reference has the same single global iterator, and for the same reason
     * there is one script-parking slot per player (§3.10) — two interleaved
     * iterations would walk each other's list. A script that suspends mid-loop
     * and is resumed after another has iterated will see the other's results,
     * which is a real limitation and the reference's too.
     */
    struct
    {
        int slots[TORIRSSERVER_NPC_MAX];
        int count;
        int cursor;
        /** Which `*_next` may read it: SSVM_ENT_NPC, _LOC or _PLAYER. */
        int kind;
    } iterator;

    /**
     * Loc mutations waiting to revert.
     *
     * `loc_change`, `loc_del` and `loc_add` all take a duration in ticks, and
     * every skilling loop in the reference depends on it: a tree becomes a
     * stump for N ticks and then is a tree again, and nothing re-plants it.
     * Without the timer the world is a one-way ratchet — the first player to
     * mine a rock removes it for the session.
     *
     * Reverting is phase 8's job (`zones`), which is where the reference puts
     * loc and obj respawn, and it is a *world* list rather than a player one:
     * the tree is still a stump after the player who cut it logs out.
     *
     * Keyed by `(x, z, level, shape)` — the wire's own key for a loc — rather
     * than by the scene slot it used to hold. A scene slot does not survive a
     * rebuild: `ToriRSServer_SceneBuild` frees the loc array and re-reads it from
     * the cache, so a revert armed before a rebuild used to fire against
     * whatever loc had inherited its index.
     */
    struct ToriRSServerLocRevert
    {
        int active;
        /** Ticks remaining. */
        int delay;
        /** What to put back: -1 means "remove this loc again" (undo a loc_add). */
        int loc_id;
        int shape;
        int angle;
        int x, z, level;
    } loc_reverts[TORIRSSERVER_LOC_REVERT_MAX];

    /**
     * Drops that have left an inventory but have not landed yet.
     *
     * `inv_dropitem_delayed` is the only thing that arms one, and the delay is
     * the point: an arrow that misses is removed from the quiver on the tick it
     * is fired and appears on the floor on the tick it arrives. Dropping it
     * immediately would put it under the target before the projectile got
     * there, which is visible — the pile appears, *then* the arrow flies to it.
     *
     * The obj is described here rather than held as a ground obj with a "not yet
     * visible" flag, because a ground obj is filed in a zone and everything that
     * reads a zone would then need to know about the flag. Nothing exists until
     * the timer fires and `ToriRSServer_WorldObjAdd` is called for real.
     *
     * Drained in phase 8 beside the loc reverts, for the same ordering reason:
     * the reference's `objDelayedQueue` runs in its zone phase, so the drop is
     * on the floor before phase 10 describes the zone that holds it.
     */
    struct ToriRSServerObjDelayed
    {
        int active;
        /** Ticks until it lands. */
        int delay;
        /** Ticks it then lives on the floor, as `ToriRSServer_WorldObjAdd` means it. */
        int duration;
        int obj_id;
        int count;
        int x, z, level;
        /** The account the obj lands owned by, or 0 for nobody. */
        int64_t owner_name37;
    } obj_delayed[TORIRSSERVER_OBJ_DELAYED_MAX];

    /** Scripts parked by world_delay, drained by phase 1. */
    struct
    {
        struct SSVM_State* state;
        int delay;
        int active;
    } world_queue[TORIRSSERVER_WORLD_QUEUE_MAX];

    /* Scripts. Opaque so torirs_server.h does not pull the whole VM into every
     * translation unit; owned by torirs_server_scripts.c. */
    struct SSVM_Provider* scripts;
    struct SSVM_Env* script_env;
    /** The script debugger (torirs_server_debug.h), NULL unless `--debug-port`
     *  opened one; `debug_halt` is its halt registry, read by the tick through
     *  TORIRSSERVER_DEBUG_HALTED. */
    struct ToriRSServerDebug* debug;
    struct ToriRSServerDebugHalt* debug_halt;
    /** 0 when no script pack loaded. Every trigger site falls back to its
     *  hardcoded C behaviour, so the mock stays usable without content. */
    int scripts_ok;

    /*
     * Kill-drop credit for the client's loot tracker.
     *
     * While [ai_queue3] runs after a combat death, every public or private
     * ground-object add fires clientscript 7192 (LOOTTRACKER_ADD_LOOT) at the
     * credited player(s). `loot_credit_armed` gates that — bare map/inventory
     * object adds must not attribute loot. Zero-init is idle.
     */
    int loot_credit_armed;
    int loot_credit_npc_type;
    int loot_credit_event_id;
    int loot_credit_seq;
    /** Scripts that showed a death and left the npc alive — see
     *  `ToriRSServerNpc.scripted_death_pending`. Selftest asserts zero. */
    int scripted_death_violations;
    /** Npcs removed at 0 hitpoints whose `death_seq` never reached the wire —
     *  the direct measure of "it vanished instead of dying". Counted in
     *  `ToriRSServer_WorldNpcFree`; selftest asserts zero. */
    int silent_death_removals;
    struct ToriRSServerPidSet loot_credit;
    /** `ToriRSServerNpc`'s death handoffs (see the comment there): which of
     *  each player's queue entries an npc's `[ai_queue3]` handed its death to.
     *  One row per (npc slot, pid) with a non-zero mask, rows of one slot in
     *  rising pid order. Heap, grown on demand; freed by WorldShutdown. */
    struct ToriRSServerDeathHandoff* death_handoffs;
    int death_handoff_count;
    int death_handoff_capacity;

    /*
     * The same credited drops, held for the collection log.
     *
     * Every drop table in the tree is `obj_add(npc_coord, ...)` written
     * straight into a death script -- 3,889 calls in 255 files -- so the log
     * cannot be fed from each one. It is fed from here instead: each credited
     * add is recorded while the window is armed, and
     * `ToriRSServer_ScriptsFlushLootCredit` hands the list to
     * `[proc,collection_drop]` once per credited player when the death script
     * returns. Content decides what is catalogued; the engine only promises
     * that every drop a player was credited with is offered.
     *
     * Not run from inside `obj_add` itself: that would start a second script
     * while the death script is mid-instruction on the same VM.
     *
     * `owner_pid` is -1 for a public drop, or the one player an
     * `obj_add_private` is visible to.
     */
    struct
    {
        int obj;
        int count;
        int owner_pid;
    } loot_credit_drops[TORIRSSERVER_LOOT_CREDIT_DROP_MAX];
    int loot_credit_drop_count;

    /*
     * Vessels — the sailing hulls and their deck instances (docs/archive/2026-08/SAILING_PLAN.md
     * S1; torirs_server_vessel.c). Slot i holds handle i + 1; zero-init is an
     * empty pool. Ticked by the world's `vessels` phase, before player info.
     */
    struct ToriRSServerVessel vessels[TORIRSSERVER_VESSEL_MAX];
    int vessel_count;

    /*
     * House advertisement board rows (torirs_server_ops_poh.c). Session-only
     * and world-shared: every board in every town reads this one list. Content
     * fills `fields` and the lifetime; a row past `expires_tick` is dropped
     * the next time any board op looks at the list.
     */
    struct
    {
        char name[32];
        int32_t fields[TORIRSSERVER_POH_BOARD_FIELDS];
        int expires_tick;
    } poh_board[TORIRSSERVER_POH_BOARD_MAX];
    int poh_board_count;
};

/* ------------------------------------------------------------------ */
/* World (torirs_server_world.c)                                             */
/* ------------------------------------------------------------------ */

/** Cache the scene reads its map squares from. Set from main() beside the
 *  other cache loaders. */
void
ToriRSServer_WorldSetCacheDir(const char* dir);
const char*
ToriRSServer_WorldCacheDir(void);

/**
 * Open the world's cache for `srv`, read-only, for as long as `srv` lives:
 * `cache_dir`, or `../cache_dir` for a server run from src/. Also loads what
 * belongs to the cache rather than to any one read of it: the map keys beside
 * it (xteas.json, rscache-global) and the vessel configs.
 *
 * Returns 1 with `srv->cache` set, or 0 when there is no cache there; the
 * server then runs without collision or map instances, and this says so once.
 * Opening twice is a bug (asserted): one handle per server.
 *
 * Booted from a server cache (TORIRSSERVER_SERVER_CACHE), the handle is the
 * client cache the boot opened while it held the pair's locks
 * (torirs_server_servcache.h, "The running cache"), not a new open of
 * `cache_dir`, which a build may have replaced since.
 */
int
ToriRSServer_CacheOpen(
    struct ToriRSServer* srv,
    const char* cache_dir);

/**
 * Replace the world's cache handle with `disk` (the caller's, now the
 * world's), read from `resolved`: what ToriRSServer_CacheOpen derives from the
 * cache (map keys, vessel configs) is derived again. For the server-cache
 * reload, which opened the rebuilt client cache under its lock.
 */
void
ToriRSServer_CacheAdopt(
    struct ToriRSServer* srv,
    struct RSCache_Dat2Disk* disk,
    const char* resolved);

/** Close what ToriRSServer_CacheOpen opened. A server with no cache is fine. */
void
ToriRSServer_CacheClose(struct ToriRSServer* srv);

/**
 * Close and open the cache again, from the world's cache directory
 * (ToriRSServer_WorldCacheDir). Only for a cache that changed under the server:
 * the live reload (ToriRSServer_WorldReloadSquares), after the editor's build
 * wrote new squares. Returns what ToriRSServer_CacheOpen returns.
 */
int
ToriRSServer_CacheReopen(struct ToriRSServer* srv);

/* ------------------------------------------------------------------ */
/* Varbits (torirs_server_varbit.c)                                          */
/* ------------------------------------------------------------------ */

/**
 * A varbit is a named bit range inside a varp, and the range lives in the
 * cache — config group 14, the same records the client reads.
 *
 * The mock needs them because the combat tab is built entirely from two:
 * varbit `combat_weapon_category` (bits 0-5 of varp 843, which the cache calls
 * `randomhitsound`) selects which of the ten button layouts interface 593
 * builds, and `combatlevel_transmit` (bits 24-30 of varp 1105,
 * `wilderness_statistics`) is the number above them. With the category unset,
 * every style button hides and the tab shows nothing but auto-retaliate — which
 * is exactly what it did.
 *
 * Those four names are the cache's, and none of the four is the one you would
 * guess. The varbits were `weapon_category` and `combat_level` here for a
 * while, which are the names of nothing in this cache, and the varps were
 * relabelled to match — which is the mistake this comment is really about. A
 * varp holding a varbit is not that varbit's variable: 1105 also carries
 * `kd_toggle`, `sailing_xp` and `inside_wilderness`. Look the spelling up in
 * the cache's varbit records rather than deriving it from what the bit is for.
 *
 * The bit ranges are NOT authored anywhere here. Restating them in a config
 * would be a second source of truth that could disagree with the cache the
 * client reads them from.
 */
int
ToriRSServer_VarbitLoad(struct RSCache_ServerPack* pack);
void
ToriRSServer_VarbitFree(void);

/**
 * Number of varp records the active client cache can address.  This is not the
 * highest varp used as a varbit carrier: a cache can contain server-side
 * carrier ids beyond the client's varp array.  Zero means no cache is loaded.
 */
int
ToriRSServer_VarpClientCount(void);

/** The varp ids the client cache declares (the server pack's client half),
 *  ascending, into `*out_ids` (owned here, valid until the next varbit load);
 *  returns how many. 0 while no pack is loaded. */
int
ToriRSServer_VarpClientIds(const int32_t** out_ids);

/**
 * The hitsplat id one VIEWER should be sent for a splat somebody dealt.
 *
 * Content names a family — `hitsplat_damage`, `hitsplat_block`,
 * `hitsplat_poison`, `hitsplat_shield` — and this promotes it to the cache
 * WRAPPER that asks the viewer's own All Settings rows:
 *
 *   setting 5   "Hitsplat tinting"    varbit 10236, the me/other pair
 *   setting 279 "Max hit hitsplats"   varbit 14196, the max-hit wrapper
 *   setting 280 "Max hit threshold"   varbit 14195, the floor under it
 *
 * The client resolves the wrapper against the viewer's varbits at draw time
 * (`RS_Hitsplats_ResolveType`), so nothing here reads a setting except the
 * max-hit threshold, which is a comparison against the damage and cannot be
 * expressed as a var selector.
 *
 * A family with no wrapper in this cache — heal, venom, the coloured splats —
 * comes back unchanged, which is the whole of "content decides, this only
 * refines".
 *
 * @param viewer      who is being sent this splat.
 * @param type        what content asked for.
 * @param damage      the number on the splat, for the max-hit threshold.
 * @param dealer_slot who dealt it, or -1.
 * @param max_hit     the hitmark's `max_hit`: the dealer's roll was its max.
 */
int
ToriRSServer_HitsplatForViewer(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* viewer,
    int type,
    int damage,
    int dealer_slot,
    int max_hit);

/**
 * `npc_maxhit_rolled(damage)`: the active player's damage roll against the
 * active npc just came up on its own maximum, `damage`. The hit carrying it is
 * marked `max_hit` when it lands. See struct ToriRSServerMaxRoll.
 */
void
ToriRSServer_CombatNoteMaxRoll(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* dealer,
    int npc_slot,
    int damage);

/**
 * Is this npc's loot restricted away from this player?
 *
 * The ironman rule, and the whole of what All Settings rows 182 and 183 warn
 * about:
 *
 *   182  Iron loot restriction indicator   varbit 13039
 *   183  Iron loot restriction messages    varbit 13040
 *
 * True when the player is on an ironman account AND somebody else has already
 * damaged the npc. That is the rule this server's own drop model implies rather
 * than one invented here: `death_credit_players` credits everybody still
 * fighting at the killing blow, so an npc another player has engaged is one
 * whose drop an ironman may not have to themselves.
 *
 * False for a non-ironman, always. The rows are Ironman-only by their own
 * wording, and a warning shown to a main is a warning about nothing.
 */
int
ToriRSServer_NpcLootRestrictedFor(
    const struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player);

/**
 * Should this viewer be shown the loot-restriction ICON over this npc?
 *
 * Setting 182, the indicator half of the pair 183 states in the chatbox. True at
 * most once per npc per player — the row's word is "occasionally" and this is
 * asked on every encoded hit — and only when the loot really is restricted and
 * the (inverted) row is on.
 *
 * Answered at ENCODE time rather than where the hit lands, because the icon is
 * one viewer's and an npc's splat list is not: the same list is written once per
 * player watching the fight, and showing everybody a no-entry sign over a
 * creature only one of them may not loot would be worse than showing nobody.
 *
 * Marks the player as shown, so it is not a pure predicate — call it once, in
 * the encoder, and use the answer.
 */
int
ToriRSServer_NpcLootIconWanted(
    const struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* viewer);

/** The hitsplat record that IS the loot-restriction icon, or -1. See the
 *  definition for how it was identified — it is the only record in the cache's
 *  whole hitsplat table that draws a sprite and no number. */
int
ToriRSServer_HitsplatLootRestrictedIcon(void);

/** Read a varbit out of the player's varps. 0 when the id is unknown. */
int
ToriRSServer_VarbitGet(
    const struct ToriRSServerPlayer* player,
    int varbit_id);

/**
 * Write a varbit, patching the bits inside its base varp and marking that varp
 * for transmission. Returns the base varp id, or -1 when the varbit is unknown
 * — which every caller must tolerate: a cache without the record is a cache
 * this content does not fit, not a crash.
 */
int
ToriRSServer_VarbitSet(
    struct ToriRSServer* srv,
    int varbit_id,
    int value);

/** The same write aimed at a NAMED player — what a script broadcasting to a
 *  hunted set needs, since `srv->active_player` is whose turn it is and not who
 *  the script selected. See the definition for the bug this fixes. */
int
ToriRSServer_VarbitSetOn(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int varbit_id,
    int value);

/* Several varbits of carrier `varp` in one write (one VARP packet): the bits
 * under `mask` from `bits`. */
void ToriRSServer_VarbitSetBitsOn(struct ToriRSServer* srv, struct ToriRSServerPlayer* player,
                                  int varp, uint32_t mask, uint32_t bits);

/** Whether the session logged in as a mobile client (rsprot LoginClientType
 *  ENHANCED_ANDROID 7 / ENHANCED_IOS 8 or the pre-enhanced ANDROID 2 / IOS 3,
 *  or LoginPlatformType ANDROID 2 / APPLE 3): the client the cache scripts
 *  lay out for as mobile, and the one that gets `toplevel_osm`. */
int
ToriRSServer_PlayerIsMobile(const struct ToriRSServerPlayer* player);

/** `ToriRSServer_WorldSetVarp` on a named player; side effects stay gated on the
 *  active one. */
void
ToriRSServer_WorldSetVarpOn(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int varp,
    int value);

/**
 * How many varbits are based on this varp — 0 means writing it whole is safe.
 *
 * The runtime half of docs/archive/2026-07/LOSTCITY_PORT_TRIAGE.md §7.5. sscompile refuses a
 * whole-varp write to a carrier off the cache's varbit records; this is the same fact
 * read out of the cache, for the writers a compiler cannot see — a `::` cheat, a
 * packet handler, C. The two must agree, and they do because both read the
 * `basevar=` key and neither derives anything.
 */
int
ToriRSServer_VarbitCarrierBits(int varp);

/**
 * The highest varp id any cache varbit is based on, or -1 if none is loaded.
 *
 * This, not the varp config group's last file id, is how far the cache's varp
 * namespace actually reaches: a varbit names a varp whether or not the group
 * carries a record for it, and this cache's varbits run twenty ids past the
 * group's end. Anything allocating server varps has to clear this or it lands
 * on packed bits — see TORIRSSERVER_VARP_CACHE_MAX and the boot warning in
 * ToriRSServer_VarbitLoad.
 */
int
ToriRSServer_VarbitMaxBasevar(void);

/**
 * A varbit's DEFINITION -- its base varp and bit range -- with no player's
 * values: the config record every client also carries. 1 when `varbit_id` is a
 * loaded varbit, 0 otherwise. The in-process script runner reads its bots'
 * varbits out of the varps the bot was SENT, never the server's own copy.
 */
int
ToriRSServer_VarbitRange(
    int varbit_id,
    int* basevar,
    int* startbit,
    int* endbit);

/** Non-zero while a varbit write is patching its base varp. That write is the
 *  correct way to touch a carrier, so the backstop must not count it. */
int
ToriRSServer_VarbitPatching(void);

/**
 * Whole-varp writes to a carrier varp seen so far, and the last one's varp id.
 *
 * A counter rather than an abort: the engine's job at that point is to keep
 * running and be audited, and the selftest asserts the count is zero. Reset by
 * `ToriRSServer_WorldCarrierWritesReset`.
 */
int
ToriRSServer_WorldCarrierWrites(int* out_last_varp);
void
ToriRSServer_WorldCarrierWritesReset(void);

/** Recompute the two varbits interface 593 builds itself from — the equipped
 *  weapon's category and the player's combat level. Call after anything that
 *  changes either. */
void
ToriRSServer_WorldSyncCombatVarbits(struct ToriRSServer* srv);

/** A varp id by symbol, from the tree's varp names. -1 when unknown, which
 *  every caller must treat as "do not write" — an undeclared varp is not an
 *  error, it is a content tree that does not use that variable. */
int
ToriRSServer_WorldVarp(const char* symbol);

/**
 * The player's attack style, read out of the `com_mode` varp.
 *
 * Not a field on the player: the combat interface writes the style as a varp,
 * content sets the opening one as a varp, and a copy on the side is a second
 * source of truth that can disagree with the one the client is showing. The
 * varp *is* the state; this resolves its id through the content pack so the
 * engine and the scripts name it the same way.
 */
int
ToriRSServer_WorldAttackStyle(const struct ToriRSServer* srv);

/** Set it, and mark it for transmission. */
void
ToriRSServer_WorldSetAttackStyle(
    struct ToriRSServer* srv,
    int style);

/** Write a player variable and queue it for phase 10, skipping the write when
 *  the value is unchanged (a varp that did not change must not be sent — the
 *  client re-runs every script listening on it). */
/*
 * A script wrote a varp directly (SS_OP_POP_VARP), bypassing the setter.
 *
 * `%varp = value` must still trigger whatever engine state hangs off that varp,
 * and it cannot simply call `ToriRSServer_WorldSetVarp`: assignment marks the varp
 * for transmission even when the value is unchanged (the reference's semantics,
 * and what makes `%option_nodef = %option_nodef;` "resync varp" mean anything),
 * while the setter early-returns on an equal write. So the transmission half
 * stays in the opcode and the side-effect half comes through here.
 */
void
ToriRSServer_WorldVarpWritten(
    struct ToriRSServer* srv,
    int varp,
    int value);

void
ToriRSServer_WorldSetVarp(
    struct ToriRSServer* srv,
    int varp,
    int value);

/**
 * Queue a varp for phase 10 without writing it — for a caller that patched
 * `varps[]` itself, which the varbit writers do.
 *
 * Deduping, and loud when the change list is full. The only copy: three
 * subsystems each had one, with different dedupe semantics.
 */
void
ToriRSServer_WorldMarkVarp(
    struct ToriRSServerPlayer* player,
    int varp);

/** Forget every death handoff npc `slot` holds (`ToriRSServer.death_handoffs`):
 *  its death is over, or the slot is about to hold a different npc. */
void
ToriRSServer_CombatDeathHandoffDrop(
    struct ToriRSServer* srv,
    int slot);

/** The tile a session logs in on, and respawns at. Set from main() before
 *  ToriRSServer_WorldInit; defaults to the Lumbridge castle courtyard. */
void
ToriRSServer_WorldSetHome(
    int tile_x,
    int tile_z);

/**
 * The tile a character with no save file starts on -- Tutorial Island.
 *
 * Distinct from the home tile because it answers a different question: home is
 * where a session with nowhere to be is put (respawn, instance rescue, every
 * selftest fixture), and this is read exactly once per account. Left equal to
 * the home tile unless ToriRSServer_BootDefaults has run, so a world that never
 * boots a config -- the selftest -- creates characters where it always did.
 * See the note above DEFAULT_TUTORIAL_HOME_X in torirs_server_boot.c.
 */
void
ToriRSServer_WorldSetTutorialHome(
    int tile_x,
    int tile_z);

/**
 * Put a character with no save file on the tutorial tile.
 *
 * Called from the login path, once, when ToriRSServer_LoadPlayer reports no save.
 * A no-op when the tutorial tile IS the home tile (a world with the tutorial
 * turned off), for an admin account (`account_admin`: staff start in
 * Lumbridge, graduated), or when the caller has already placed the character
 * somewhere.
 */
void
ToriRSServer_WorldPlaceNewCharacter(struct ToriRSServerPlayer* player);

/**
 * The value a player's varp holds before anything writes it: content's enum
 * `varp_defaults` (varp id -> value), else 0. Jagex starts ~250 varps at -1
 * and sends them in the login (RSProx: `old=0, new=-1` in every session's
 * login tick -- hpbar_hud_show_extra_bar, ownedmcannon, follower_npc, ...).
 */
int32_t
ToriRSServer_WorldVarpDefault(int varp);

/**
 * Put every `varp_defaults` value into the player's table, raw (no packet:
 * the login burst sends every transmitted non-zero varp). Called before the
 * save is read, so a saved value -- including a saved 0 -- wins.
 */
void
ToriRSServer_WorldVarpDefaults(struct ToriRSServerPlayer* player);

/**
 * Take a pool slot and hand it its session.
 *
 * **Call before ToriRSServer_WorldLogin**, and before anything encodes: the session
 * exists as soon as the handshake does, the world does not, and an encoder with
 * no player has nowhere to write. `session` may be NULL — a world with no
 * client, which is what the selftest runs.
 *
 * Returns NULL when the pool is full, which a host must treat as "refuse this
 * connection" rather than as a reason to overwrite somebody. The returned player
 * is also left as `srv->active_player`, because everything the caller does next
 * (the login burst, the display name) is that player's.
 */
struct ToriRSServerPlayer*
ToriRSServer_WorldAddPlayer(
    struct ToriRSServer* srv,
    struct ToriRSServerSession* session);

/**
 * WorldAddPlayer into slot `pid` exactly, for a reconnect: RECONNECT_OK states
 * no index, so the character has to come back in the slot the client already
 * holds. The slot must not be active; a `pending_free` one is allowed.
 */
struct ToriRSServerPlayer*
ToriRSServer_WorldAddPlayerAt(
    struct ToriRSServer* srv,
    struct ToriRSServerSession* session,
    int pid);

/**
 * Release a slot, and take the player out of everyone else's view.
 *
 * The removal is not "stop encoding them": every other client is holding a pid
 * that has to be retired explicitly, or a later player taking the same slot
 * inherits the corpse. `ToriRSServer_SendPlayerInfo` does the retiring; this is
 * what tells it to, via `ToriRSServer_WorldPlayerFree` (see its own comment for
 * why that is not simply clearing `active` inline).
 */
void
ToriRSServer_WorldRemovePlayer(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/**
 * The player's connection went, and nothing logged it out: it stays in the
 * world, as it was, with no client (ToriRSServerPlayer::detached). No
 * `[logout]`, no save, no slot freed -- the session is still the player's
 * until the world's logout phase ends it (srv->logout_no_connection_ticks)
 * or a reconnect takes it back (ToriRSServer_WorldAttachPlayer). Every send to it
 * is dropped meanwhile, as for any sessionless player.
 */
void
ToriRSServer_WorldDetachPlayer(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/**
 * A reconnect takes back a player that is still in the world: the reference's
 * "reconnect a new socket with player in the world" and Player.onReconnect.
 *
 * Nothing is loaded and no script runs: not `[logout]`, not `[login]`. The
 * client kept its widgets, varps and inventories across the lost link and
 * dropped its entities and scene (App_NetSessionReset), so the server forgets
 * what it told that client about the world, answers RECONNECT_OK with the
 * player-info init, rebuilds the scene and, once the client has built it,
 * restates the player's own state (varps from a VARP_RESET, stats, the run
 * orb, every bound container) and closes any modal, as the reference does.
 * `player` must have no session: the host detaches it from any old one first.
 */
void
ToriRSServer_WorldAttachPlayer(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerSession* session);

/**
 * The despawn choke point for players — the exact `ToriRSServer_WorldNpcFree`
 * pattern, scaled down to one call site (`ToriRSServer_WorldRemovePlayer` is,
 * per its own doc comment, the only logout path either host has). `active`
 * still clears immediately; what's deferred is the pid's eligibility for
 * `ToriRSServer_WorldAddPlayer`'s free-slot scan, until `ToriRSServer_WorldPlayerReap`
 * drains the queue — once per tick, after every observer's PLAYER_INFO for
 * this tick has already gone out. See docs/archive/2026-08/torirs_server_npc_slot_reap.md.
 */
void
ToriRSServer_WorldPlayerFree(
    struct ToriRSServer* srv,
    int pid);

/**
 * Once per tick, from phase_cleanup, after every player's PLAYER_INFO for
 * this tick has already gone out: drains `player_free_queue`, clearing
 * `pending_free` on each entry.
 */
void
ToriRSServer_WorldPlayerReap(
    struct ToriRSServer* srv);

/**
 * Say whose turn it is.
 *
 * The single seam for `srv->active_player` — see the file header on why that
 * field is not "the player". Every per-player phase calls this as it iterates,
 * and the session calls it before dispatching a packet, so that a subsystem
 * still reaching through the world reaches the right player rather than
 * whichever one logged in first.
 */
void
ToriRSServer_WorldSetActive(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/** This player's scene window (pool index 1 + pid). Always a valid window;
 *  whether it is BUILT is a separate question
 *  (`ToriRSServer_SceneWindowBuilt`). */
struct ToriRSServerSceneWindow*
ToriRSServer_PlayerSceneWindow(const struct ToriRSServerPlayer* player);

/**
 * Reset one player to a newly-created character, on the home tile.
 *
 * Split out of `ToriRSServer_WorldInit` (which now does the *world*: scene, npcs,
 * ground objs, and runs once) because a second login must not respawn the npc
 * roster or move everyone's scene. Preserves `world`, `session`, `pid` and
 * `active` across the clear, all of which the caller set.
 */
void
ToriRSServer_WorldPlayerInit(struct ToriRSServerPlayer* player);

/**
 * Copy the login name onto the player, as its account name and (until the
 * save says otherwise) its display name. **Call after ToriRSServer_WorldPlayerInit**,
 * which memsets the player struct — writing the name before it is what used to
 * make `displayname` report nothing.
 */
void
ToriRSServer_WorldSetDisplayName(
    struct ToriRSServerPlayer* player,
    const char* name);

/* What ToriRSServer_WorldDisplayNameCheck says of a display name. Content
 * reads these numbers (`displayname_check`): keep them. */
enum ToriRSServerDisplayNameCheck
{
    TORIRSSERVER_DISPLAYNAME_AVAILABLE = 0,
    /** Another account shows it, logs in with it, or has set it. */
    TORIRSSERVER_DISPLAYNAME_TAKEN = 1,
    /** Not a name at all (ToriRSServer_AuthNameProblem). */
    TORIRSSERVER_DISPLAYNAME_INVALID = 2,
};

/** May `player` take the display name `name`? Its own account name and its
 *  current display name are always available to it. */
enum ToriRSServerDisplayNameCheck
ToriRSServer_WorldDisplayNameCheck(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    const char* name);

/**
 * Give the active player the display name `name`: reserve it for the
 * account (ToriRSServer_DisplayNameClaim), give back the one it had set
 * before, re-file the player in the friend service under it, send it to
 * everyone in the appearance block, and write the save at once so the
 * name and the reservation on disk agree. 0, with nothing changed, when
 * the name is not available to this player.
 */
int
ToriRSServer_WorldChangeDisplayName(
    struct ToriRSServer* srv,
    const char* name);

/**
 * May this player run a cheat -- a `::command` (CLIENT_CHEAT) or a world-map
 * click teleport? Everyone may on a server that does not check passwords (a
 * development server, the embedded world, the harnesses), because there a
 * name proves nothing. An admin account (`account_admin`) always may, whatever
 * the server's settings. Where passwords are checked only staff may
 * (`staff_level >= 2`, an account with `admin = 1`), as OldSchool's own client
 * sends CLIENT_CHEAT only for a staffModLevel of 2 or more -- which is a
 * courtesy of the client, not a rule a modified one has to keep.
 */
int
ToriRSServer_PlayerMayCheat(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player);

/**
 * Build the world: the scene at this origin zone, the npc roster and the map
 * squares' ground objs.
 *
 * **Idempotent by design, and it has to be**: both hosts call it on every login
 * because a second player arriving must not respawn the roster, move the scene
 * or return every taken spawn. The second and later calls do nothing and say so
 * under `TORIRSSERVER_VERBOSE`. `ToriRSServer_WorldReset` is what a test uses to get a
 * fresh world deliberately.
 */
void
ToriRSServer_WorldInit(
    struct ToriRSServer* srv,
    int zone_x,
    int zone_z);

/** Drop the world so the next ToriRSServer_WorldInit rebuilds it. For the selftest,
 *  which runs many worlds in one process. */
void
ToriRSServer_WorldReset(struct ToriRSServer* srv);

/** ToriRSServer_WorldReset, then release what a reset keeps for the next world
 *  (the static spawns' marks): the world is going away with its host. After
 *  every player has been removed, before ToriRSServer_BootFree. */
void
ToriRSServer_WorldShutdown(struct ToriRSServer* srv);

/** Advance one 600 ms tick: movement, npc roaming, then every packet the tick
 *  produces (rebuild, player info, npc info, container deltas, tick end). */
void
ToriRSServer_WorldTick(struct ToriRSServer* srv);

/** Publish changed state through the real wire without advancing simulation.
 * Used by the opt-in persistent visual harness while its clock is paused. */
void ToriRSServer_WorldPublish(struct ToriRSServer* srv);

/** What building a deck leaves for content's half ([proc,sailing_deck_furnished]). */
enum
{
    TORIRSSERVER_DECK_BUILT = 1,           /* furnish the facilities */
    TORIRSSERVER_DECK_BUILT_NEW_OWNED = 2, /* ...and save them to the new owned slot */
    TORIRSSERVER_DECK_BUILT_OWNED = 3,     /* ...and load the owned slot's saved parts */
};
struct ToriRSServerDeckBuilt
{
    int32_t status; /* 0 refused, else TORIRSSERVER_DECK_BUILT* */
    int32_t config;
    int32_t slot;
    int32_t base; /* packed coords */
    int32_t src;
};

/** Build a spawned player boat's deck from its revision-239 template: the
 * engine half of `vessel_furnish`. Returns zero for an unsupported hull,
 * missing vessel, or blocked launch; otherwise fills `out`. */
int ToriRSServer_VesselBuildPlayerDeck(struct ToriRSServer* srv, int handle,
                                       struct ToriRSServerDeckBuilt* out);
/** Both halves, for C that furnishes a hull outside any script (login's
 * reconstruction of an owned boat, the selftests): the deck, then
 * [proc,sailing_deck_furnished] as a run of its own. 0 when refused. */
int ToriRSServer_VesselFurnish(struct ToriRSServer* srv, int handle);
/** Native helm/sail station authority, including validated assigned crew. */
int ToriRSServer_VesselPlayerControlAllowed(struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player, struct ToriRSServerVessel* vessel, int sails);
int ToriRSServer_VesselRecover(struct ToriRSServer* srv, int handle,
                             int level, int near_x, int near_z);
/** Stand an unoccupied owned hull in a dry berth: exactly on that tile's
 *  centre at `angle`, no ocean test (the Shipyard). 0 on a dead or foreign
 *  handle, or with a rider aboard. */
int ToriRSServer_VesselBerth(struct ToriRSServer* srv, int handle,
                             int level, int tile_x, int tile_z, int angle);

/*
 * Chambers of Xeric tick harness (torirs_server_cox_sim.c). Enters the raid under
 * `::god`, runs world ticks, and asserts the strategy guide's tick-level
 * timings against a live trace. Returns the number of failed assertions.
 *
 * Lives in its own translation unit because it is a few hundred lines of
 * encounter-specific assertions that have no business growing inside the shared
 * selftest, and because that file is edited by several sessions at once.
 */
int
ToriRSServer_CoxSimRun(struct ToriRSServer* srv);

/*
 * The tick log (torirs_server_ticklog.c): the server's own per-tick record of
 * what an encounter did -- npc attack starts, projectiles, hits, spawns,
 * deaths, loc and ground changes, every tile a player or a moving npc stood
 * on, and every sound, music track and jingle the server sent a player -- for
 * the raid loop's tick ledger (docs/archive/2026-10/RAID_ORCHESTRATOR.md sections 4
 * and 6). It is the event set tools/verify_tob_timings.py reads from Blert, so
 * a measured cadence here and a recorder's distribution compare directly.
 *
 * OFF unless enabled: every hook below is one load and one branch until
 * `ToriRSServer_TicklogEnable` runs, so no ordinary quest run or live world
 * pays for it. One world at a time is logged (the embedded server has one;
 * the selftest enables it on the world it is testing), which is what lets the
 * hooks that only hold an npc pointer -- the animation funnel, the type
 * change -- find their slot and their tick.
 *
 * Every row is {serial, tick, kind, a..f, label, g}; `tick` is `srv->tick` as
 * it stood when the event happened, `serial` counts from 1 in recording
 * order. Coordinates are packed the content way, ToriRSServer_CoordPack. The
 * fields per kind are listed beside the enum. When a path is given, each row
 * is also appended to it as it is recorded (TSV, header `ticklog-v1`), so a
 * python tool and the test read the same rows. `g` is the seventh field, for
 * the one kind that fills all six others (HIT_PLAYER); the TSV writes it as
 * the LAST column, after the label, so a reader that indexes the label as
 * column 9 reads the same file it read before `g` existed. 0 on every other
 * kind.
 *
 * RAW DAMAGE (raid seam11 ticklog_raw_damage_and_loc_count). A hit row's
 * `damage` is the splat as shown: after `::god`, the absorption pool and the
 * clamp to the hitpoints the target had left. Its `raw` is the amount the
 * caller asked to deal, before those three -- the number the script handed
 * `damage` / `p_overhit` / `npc_damage`, or the engine's own swing. Every
 * mitigation CONTENT applies (protection prayers, `~gear_reduce_damage`,
 * `~slayer_on_npc_hit_player`) runs before the call and is inside `raw`:
 * the engine never sees a script's local roll, so a hit a script zeroed for
 * prayer reads raw 0. A killing blow of 30 on 12 hitpoints reads damage 12,
 * raw 30.
 */
enum ToriRSServerTicklogKind
{
    TORIRSSERVER_TICKLOG_START = 0,     /* a=tick enabled on */
    TORIRSSERVER_TICKLOG_MARK,          /* label=the test's text */
    TORIRSSERVER_TICKLOG_NPC_ANIM,      /* a=slot b=npc type c=seq d=delay */
    TORIRSSERVER_TICKLOG_NPC_SPOTANIM,  /* a=slot b=npc type c=spotanim d=height e=delay
                                         * f=spotanim slot (0 for `spotanim_npc`)
                                         * g=1 when it loops (rev 241's byte) */
    TORIRSSERVER_TICKLOG_PROJECTILE,    /* a=src coord b=dst coord c=target (wire form)
                                         * d=spotanim e=start cycle f=end cycle */
    TORIRSSERVER_TICKLOG_MAP_SPOTANIM,  /* a=coord b=spotanim c=height d=delay */
    TORIRSSERVER_TICKLOG_HIT_PLAYER,    /* a=pid b=dealer npc slot or -1 c=damage d=hitsplat
                                         * e=dealer pid or -1 f=dealer npc type or -1
                                         * g=raw (see RAW DAMAGE above) */
    TORIRSSERVER_TICKLOG_HIT_NPC,       /* a=slot b=npc type c=damage d=hitsplat
                                         * e=raw (see RAW DAMAGE above) */
    TORIRSSERVER_TICKLOG_NPC_SPAWN,     /* a=slot b=npc type c=coord d=the angle its
                                         * client add carries (face_dir as 0..2047,
                                         * 0 south, 512 west) */
    TORIRSSERVER_TICKLOG_NPC_DEATH,     /* a=slot b=npc type c=coord (the killing blow) */
    TORIRSSERVER_TICKLOG_NPC_FREE,      /* a=slot b=npc type c=coord */
    TORIRSSERVER_TICKLOG_NPC_RETYPE,    /* a=slot b=from type c=to type d=duration */
    TORIRSSERVER_TICKLOG_LOC_SET,       /* a=coord b=loc id (-1 removed) c=shape d=angle e=kind */
    TORIRSSERVER_TICKLOG_OBJ_ADD,       /* a=coord b=obj id c=count d=receiver pid or -1
                                         * e=duration in ticks (what RSProx prints
                                         * as despawn + 1) */
    TORIRSSERVER_TICKLOG_PLAYER_TILE,   /* a=pid b=x c=z d=level (every tick, after players move) */
    TORIRSSERVER_TICKLOG_NPC_TILE,      /* a=slot b=x c=z d=level e=npc type f=size (on
                                         * change only, npcs within 32 tiles of a
                                         * player) */
    TORIRSSERVER_TICKLOG_NPC_FACE,      /* a=slot b=npc type c=x d=z (the tile an
                                         * `npc_facesquare` turned it to) */
    TORIRSSERVER_TICKLOG_SOUND,         /* a=pid sent to b=sound c=loops d=delay
                                         * e=source coord or -1 f=radius or -1;
                                         * label=the source (enum
                                         * ToriRSServerTicklogSoundSource's name,
                                         * "npc <slot> <type>" for an npc's own) */
    TORIRSSERVER_TICKLOG_MUSIC,         /* a=pid b=track (-1 = stop) c=fade-out
                                         * delay d=fade-out speed e=fade-in delay
                                         * f=fade-in speed; label=the source:
                                         * "script", "region", "login" */
    TORIRSSERVER_TICKLOG_JINGLE,        /* a=pid b=jingle c=length ms; label "script" */
    TORIRSSERVER_TICKLOG_PLAYER_ANIM,   /* a=pid b=seq (-1 = `anim(null)`, the cancel)
                                         * c=delay; the seq the client is sent, after
                                         * the priority gate and p_animprotect */
    TORIRSSERVER_TICKLOG_PLAYER_SPOTANIM, /* a=pid b=spotanim c=height d=delay
                                         * (`spotanim_pl`) */
    TORIRSSERVER_TICKLOG_LOC_ANIM,      /* a=coord b=loc id c=shape d=angle e=seq
                                         * (`loc_anim`, the active loc) */
    TORIRSSERVER_TICKLOG_NPC_SAY,       /* a=slot b=npc type c=coord; label=the text
                                         * (`npc_say`, the overhead line) */
    TORIRSSERVER_TICKLOG_NPC_HEAL,      /* a=slot b=npc type c=hitpoints gained
                                         * d=hitpoints after e=base hitpoints;
                                         * label=the script that healed it
                                         * (`npc_statheal` / `npc_statadd` on
                                         * hitpoints, only when it gained some) */
    /* The RAIDER's side (raid seam29, raid_log_raider_state; what Blert's
     * PLAYER_UPDATE carries). These three are FILE-ONLY: written to
     * ticklog.tsv but never pushed into the row array the driver reads, so
     * they take no serial (their serial column repeats the last real row's)
     * and no test's ledger moves -- ledgers print serials. */
    TORIRSSERVER_TICKLOG_RAIDER,        /* a=pid b=hitpoints c=prayer points
                                         * d=varp_prayer0 (every prayer lit, one
                                         * bit each) e=weapon obj or -1 f=com_mode
                                         * g=special energy (varp300, 0..1000);
                                         * label "hpmax H prmax P head I input N
                                         * tgt S" (input 1 = a client input packet,
                                         * walks included, arrived since the
                                         * previous RAIDER row; tgt = the npc slot
                                         * interacted with or -1). Every logged-in
                                         * player, every tick. An in-process
                                         * client's packets are handled BETWEEN
                                         * ticks, so their INPUT/CONSUME rows carry
                                         * the tick that had just ended and act on
                                         * the next one. */
    TORIRSSERVER_TICKLOG_INPUT,         /* a=pid b=trigger c=subject type d=npc slot;
                                         * label=the trigger, "[opheld1,shark]"
                                         * (a player-initiated trigger a script
                                         * ran for: a click, a button, an op) */
    TORIRSSERVER_TICKLOG_CONSUME,       /* a=pid b=obj c=op d=hitpoints before
                                         * e=hitpoints after f=prayer before
                                         * g=prayer after; label=the trigger (an
                                         * `[opheld*]` script that took the obj
                                         * out of the backpack: eat, drink) */
    TORIRSSERVER_TICKLOG_HUDBAR,        /* FILE-ONLY. a=slot b=npc type c=the HUD's
                                         * fill d=the overhead bar's fill e=the bar's
                                         * width (both fills in its units, -1 for d
                                         * when the npc draws no bar) f=hitpoints
                                         * g=max hitpoints; label "hud C/M reserve R"
                                         * (`npc_hudbar_check`, every boss HUD push) */
    /* a=players b=npcs c=npc random streams d=player random streams
     * e=map instance vars f=collision flags round pid 0 g=world stream.
     * FNV digests of the hidden state the other rows do not carry, one row
     * a tick, so two lanes' logs that agree on every visible row and part
     * can be read for the tick and the subsystem where they first part
     * (2026-10-09, the P2 red that took a different raider on each lane). */
    TORIRSSERVER_TICKLOG_DIGEST,
    /* a=pid b=varp id c=new value: a server varp that changed this tick,
     * from the second tick the log sees the player (the first tick seeds). */
    TORIRSSERVER_TICKLOG_VARP,
    /* a=npc slot b=field (0 mode 1 waypoint_index 2 stuck_counter 3 face_entity
     * 4 face_x 5 face_z 6 combat_target 7 attack_clock 8 timer_clock 9 frozen)
     * c=new value: a raid npc's hidden field that changed this tick. */
    TORIRSSERVER_TICKLOG_NPC_STATE,
    /* a=pid b=field (0 waypoint_index 1 face_x 2 face_z 3 combat_target
     * 4 attack_clock 5 run_energy) c=new value. */
    TORIRSSERVER_TICKLOG_PLAYER_STATE,
    /* a=slot b=npc type c=headicon slot d=sprite group (-1 cleared) e=index;
     * `npc_headicon` */
    TORIRSSERVER_TICKLOG_NPC_HEADICON,
    /* a=slot b=npc type c=model (-1 = the type's own); `npc_bodymodel` */
    TORIRSSERVER_TICKLOG_NPC_BODY,
    /* FILE-ONLY. a=slot b=npc type c=headbar (healthbar id) d=fill e=width:
     * an overhead bar the npc's NPC_INFO carried this tick, once per npc per
     * tick whoever it went to -- RSProx's `[headbar]` */
    TORIRSSERVER_TICKLOG_NPC_HEADBAR,
    /* a=coord b=spotanim c=height d=delay e=receiver pid: a MAP_ANIM only one
     * player is sent (`spotanim_map_specific`; RSProx `map_anim_specific`). */
    TORIRSSERVER_TICKLOG_MAP_SPOTANIM_SPECIFIC,
    /* a=pid b=start cycle c=end cycle d=hue e=saturation f=lightness
     * g=weight, as the wire carries them (255 = leave the channel; weight 0
     * clears): `p_tint`, the PLAYER_INFO tinting block. */
    TORIRSSERVER_TICKLOG_PLAYER_TINT,
    /* a=slot b=type c=start cycle << 16 | end cycle d=hue e=saturation
     * f=lightness g=weight: `npc_tint`, the NPC_INFO tinting block. */
    TORIRSSERVER_TICKLOG_NPC_TINT,
    /* FILE-ONLY. a=slot b=npc type c=the NPC_INFO block (label names it)
     * d..g its values, written at the end of the tick it went out: 1 the
     * spawn angle as sent (d), 2 enabled ops (d = the hidden bits), 3 level
     * (d), 4 transparency (d = start << 16 | end, e from, f to), 5 exact move
     * (d dx1, e dz1, f dx2, g dz2; label delays and direction), 6 a timed bar
     * (d healthbar, e start fill, f end fill, g end cycle), 7 the stance
     * override (d = the ready seq, -1 a reset: `npc_basready` /
     * `npc_basreset`). With npc_anim,
     * npc_spotanim, npc_face, npc_say, npc_retype, npc_tile, npc_headbar,
     * npc_headicon, npc_body and npc_tint it is the whole of an npc's NPC_INFO
     * (the rsprox-content skill's wire audit). */
    TORIRSSERVER_TICKLOG_NPC_INFO,
    /* a=pid b=amount c=hitsplat d=the bar's fill, label the trigger>script:
     * a heal splat on a player (`hitmark_bar` with a heal), its own kind so
     * nothing summing hit_player damage counts it (the rsprox-content skill's
     * every-splat audit, tools/rsprox/rsprox_hit_causes.py). */
    TORIRSSERVER_TICKLOG_HEAL_PLAYER,
    /* a=pid b=healthbar: `p_headbar_clear`, a PLAYER_INFO headbar removal
     * (RSProx `[headbar] id=.., removed=true` on the player). */
    TORIRSSERVER_TICKLOG_PLAYER_HEADBAR_CLEAR,
    TORIRSSERVER_TICKLOG_KIND_COUNT
};

/*
 * Where a SOUND row's packet came from. A sound is a per-player packet
 * (SYNTH_SOUND), so "a noise at a tile" is a loop of sends and every send is
 * its own row; the source says which loop. A seq's FRAME sounds are not here
 * at all: the client plays them from the seq record (src/world/world_cycle.c
 * World_EmitAnimFrameSound), so they are implied by the NPC_ANIM row.
 */
enum ToriRSServerTicklogSoundSource
{
    /* A plain `sound_synth` to the active player. e/f = -1. */
    TORIRSSERVER_TICKLOG_SOUND_SYNTH = 0,
    /* `sound_synth` inside `[proc,sound_area]` / `[proc,.sound_area]`
     * (general/osrs243/misc/sound.rs2: huntall + sound_synth per player):
     * e = the proc's coord, f = its distance. */
    TORIRSSERVER_TICKLOG_SOUND_AREA,
    /* `sound_synth` inside `[proc,sound_within_distance]`: e/f as AREA. */
    TORIRSSERVER_TICKLOG_SOUND_DISTANCE,
    /* The engine's npc attack/defend/death noise (torirs_server_combat.c
     * npc_sound_nearby): e = the npc's tile, f = the carry radius. */
    TORIRSSERVER_TICKLOG_SOUND_NPC,
    TORIRSSERVER_TICKLOG_SOUND_SOURCE_COUNT
};

/* Where a MUSIC row's track came from. */
enum ToriRSServerTicklogMusicSource
{
    TORIRSSERVER_TICKLOG_MUSIC_SCRIPT = 0, /* `midi_song` (SS_OP_MIDI_SONG) */
    TORIRSSERVER_TICKLOG_MUSIC_REGION,     /* ToriRSServer_MusicEnterRegion */
    TORIRSSERVER_TICKLOG_MUSIC_LOGIN,      /* the login burst's track */
    TORIRSSERVER_TICKLOG_MUSIC_CLOCK,      /* a track's end and replay (ToriRSServer_MusicClockTick) */
    TORIRSSERVER_TICKLOG_MUSIC_SOURCE_COUNT
};

/** "npc_anim", "hit_player", ... -- the name a test and the TSV use. */
char const*
ToriRSServer_TicklogKindName(int kind);

/** The kind for a name, or -1. */
int
ToriRSServer_TicklogKindFromName(char const* name);

/* One recorded event. `label` is set on a MARK row (the test's text), on
 * SOUND / MUSIC / JINGLE rows (the source), on an NPC_SAY row (the line the
 * npc said) and on an NPC_HEAL row (the healing script's name); empty on every
 * other kind. 80 is `ToriRSServerNpc.say`'s size, so
 * an NPC_SAY row carries the whole line the client was sent. */
#define TORIRSSERVER_TICKLOG_LABEL_MAX 112
struct ToriRSServerTicklogRow
{
    uint32_t serial;
    int tick;
    int kind;
    int a, b, c, d, e, f;
    /* The seventh field (HIT_PLAYER's raw); 0 on every kind that does not
     * name it. Written after `label` in the TSV -- see the banner above. */
    int g;
    char label[TORIRSSERVER_TICKLOG_LABEL_MAX];
};

/**
 * Start logging `srv`. `path` may be NULL (rows kept in memory only) or a
 * file the rows are appended to as they are recorded. Calling it again on the
 * world already being logged keeps the rows and answers the tick it started
 * on; a different world takes the log over from scratch. Returns the tick the
 * log started on.
 */
int
ToriRSServer_TicklogEnable(
    struct ToriRSServer* srv,
    char const* path);

/** Stop logging and drop every row. Safe when the log is off. */
void
ToriRSServer_TicklogDisable(void);

/** 1 while `srv` is the world being logged. */
int
ToriRSServer_TicklogEnabled(const struct ToriRSServer* srv);

/** The tick the log started on, or -1 when it is off. */
int
ToriRSServer_TicklogStartTick(void);

/** The path rows are appended to, or NULL. */
char const*
ToriRSServer_TicklogPath(void);

/**
 * Hand every FILE-ONLY row (raider, input, consume) to `fn` as it is written,
 * whether or not the log has a file; NULL stops it. They never enter the row
 * array, so ToriRSServer_TicklogRead cannot return them (the bot runner,
 * torirs_server_botrun.c, streams them to its agent through this).
 */
/**
 * Hand every game message (ToriRSServer_SendMessage) to `fn` before it is
 * encoded; NULL stops it. The bot runner streams them to its agent.
 */
typedef void (*ToriRSServerMessageFn)(const struct ToriRSServerPlayer* player, const char* text,
                                      void* ctx);
void
ToriRSServer_MessageSink(
    ToriRSServerMessageFn fn,
    void* ctx);

typedef void (*ToriRSServerTicklogSideFn)(const struct ToriRSServerTicklogRow* row, void* ctx);
void
ToriRSServer_TicklogSideSink(
    ToriRSServerTicklogSideFn fn,
    void* ctx);

/**
 * The bot runner's tick inside a hosting world (torirs_server_botrun.c): an
 * agent process (shell command) decides for every player in the world, its
 * commands entering as those players' packets. Step before each world tick.
 * POSIX hosts only; elsewhere Start answers NULL.
 */
struct ToriRSServerBotDrive;
struct ToriRSServerBotDrive*
ToriRSServer_BotDriveStart(
    struct ToriRSServer* srv,
    const char* agent);
void
ToriRSServer_BotDriveStep(struct ToriRSServerBotDrive* drive);
void
ToriRSServer_BotDriveStop(struct ToriRSServerBotDrive* drive);

/** Rows recorded so far (the last serial). */
uint32_t
ToriRSServer_TicklogCount(void);

/**
 * Copy up to `max` rows whose serial is greater than `after_serial` into
 * `out`, oldest first. Returns the number copied.
 */
int
ToriRSServer_TicklogRead(
    uint32_t after_serial,
    struct ToriRSServerTicklogRow* out,
    int max);

/**
 * As ToriRSServer_TicklogRead, keeping only rows of `kind` (-1: any) about npc
 * `slot` (-1: any; the npc slot is field `a`, or `b` on a HIT_PLAYER row, and
 * a kind with no npc slot never matches a slot filter). `*out_scanned` is the
 * last serial looked at, matched or not -- the `after_serial` to pass next --
 * so a reader pages through a log of npc_tile rows without carrying them
 * across the Lua boundary.
 */
int
ToriRSServer_TicklogReadFiltered(
    uint32_t after_serial,
    int kind,
    int slot,
    struct ToriRSServerTicklogRow* out,
    int max,
    uint32_t* out_scanned);

/** A MARK row carrying `label` at the logged world's current tick. Returns its
 *  serial, or 0 when the log is off. */
uint32_t
ToriRSServer_TicklogMark(char const* label);

/* The hooks. Each is a no-op while the log is off or `srv` is not the world
 * being logged. */
void ToriRSServer_TicklogNpcAnim(const struct ToriRSServerNpc* npc, int seq_id, int delay);
void ToriRSServer_TicklogNpcSpotanim(const struct ToriRSServerNpc* npc, int spotanim, int height,
                                     int delay, int slot, int loop);
void ToriRSServer_TicklogNpcHeadicon(const struct ToriRSServerNpc* npc, int slot, int group,
                                     int index);
void ToriRSServer_TicklogNpcBody(const struct ToriRSServerNpc* npc, int model);
/* `source` is the shot's source actor (`slot + 1` for an npc, 0 for a tile). */
void ToriRSServer_TicklogProjectile(const struct ToriRSServer* srv, int src_coord, int dst_coord,
                                    int target, int spotanim, int start_cycle, int end_cycle,
                                    int source);
void ToriRSServer_TicklogMapSpotanim(const struct ToriRSServer* srv, int coord, int spotanim,
                                     int height, int delay);
void ToriRSServer_TicklogMapSpotanimSpecific(const struct ToriRSServer* srv, int coord,
                                             int spotanim, int height, int delay,
                                             int receiver_pid);
void ToriRSServer_TicklogPlayerTint(const struct ToriRSServer* srv,
                                    const struct ToriRSServerPlayer* player, int start_cycle,
                                    int end_cycle, int hue, int saturation, int lightness,
                                    int weight);
void ToriRSServer_TicklogPlayerHeadbarClear(const struct ToriRSServer* srv,
                                            const struct ToriRSServerPlayer* player, int healthbar);
void ToriRSServer_TicklogNpcTint(const struct ToriRSServer* srv, const struct ToriRSServerNpc* npc,
                                 int start_cycle, int end_cycle, int hue, int saturation,
                                 int lightness, int weight);
/* `damage` is the splat as shown, `raw` the amount the caller asked to deal
 * (RAW DAMAGE in the banner above the kinds). */
void ToriRSServer_TicklogHitPlayer(const struct ToriRSServer* srv,
                                   const struct ToriRSServerPlayer* player, int damage,
                                   int hitsplat, int dealer_pid, int raw);
void ToriRSServer_TicklogHitNpc(const struct ToriRSServer* srv, int slot, int damage, int hitsplat,
                               int raw, int dealer_pid);
/* The ranged npc's line to (px, pz) the engine's own combat asks: the
 * backward ray from that tile to the npc's footprint (npc_approached). */
int ToriRSServer_NpcRangedApproached(const struct ToriRSServerNpc* npc, int px, int pz);
void ToriRSServer_TicklogNpcSpawn(const struct ToriRSServer* srv, int slot);
void ToriRSServer_TicklogNpcDeath(const struct ToriRSServer* srv, int slot);
void ToriRSServer_TicklogNpcFree(const struct ToriRSServer* srv, int slot);
/* An npc turned to a square (`npc_facesquare`, the one writer of
 * TORIRSSERVER_NMASK_FACE_COORD): x/z are tiles, not the wire's half-tiles. */
void ToriRSServer_TicklogNpcFace(const struct ToriRSServerNpc* npc, int x, int z);
/* The facing block an add sent only because the npc entered view (no mask),
 * once per npc per tick. x = -1, z = -1 for a reset. */
void ToriRSServer_TicklogNpcFaceAdd(const struct ToriRSServerNpc* npc, int x, int z);
void ToriRSServer_TicklogNpcRetype(const struct ToriRSServerNpc* npc, int from_type, int to_type,
                                   int duration);
void ToriRSServer_TicklogLocSet(const struct ToriRSServer* srv, int coord, int loc_id, int shape,
                                int angle, int kind);
void ToriRSServer_TicklogObjAdd(const struct ToriRSServer* srv, int coord, int obj_id, int count, int duration,
                                int receiver_pid);
/* A SYNTH_SOUND sent to `player`. `coord`/`radius` are -1 for SYNTH; `npc_slot`
 * is the emitting npc for SOUND_NPC and -1 otherwise. */
void ToriRSServer_TicklogSound(const struct ToriRSServer* srv,
                               const struct ToriRSServerPlayer* player, int sound, int loops,
                               int delay, int source, int coord, int radius, int npc_slot);
/* A SOUND_AREA heard by `player`: source "area", or "area size=<n>" when the
 * packet carries a drop-off (sound_area_size). */
void ToriRSServer_TicklogSoundArea(const struct ToriRSServer* srv,
                                   const struct ToriRSServerPlayer* player, int sound, int loops,
                                   int delay, int coord, int radius, int drop_off);
/* A MIDI_SONG (or MIDI_SONG_STOP: track -1) sent to `player`, with the
 * envelope it carried (`player->music_envelope`). */
void ToriRSServer_TicklogMusic(const struct ToriRSServer* srv,
                               const struct ToriRSServerPlayer* player, int track, int source);
/* A MIDI_JINGLE sent to `player`. */
void ToriRSServer_TicklogJingle(const struct ToriRSServer* srv,
                                const struct ToriRSServerPlayer* player, int jingle,
                                int length_ms);
/* The presentation rows of a player and a loc, and an npc's overhead text,
 * recorded at the script ops that send them (torirs_server_scripts.c: `anim`,
 * `spotanim_pl`, `loc_anim`, `npc_say` -- the only writers of a player's
 * sequence and spotanim masks, a loc's animation and an npc's SAY mask). */
void ToriRSServer_TicklogPlayerAnim(const struct ToriRSServer* srv,
                                    const struct ToriRSServerPlayer* player, int seq_id,
                                    int delay);
void ToriRSServer_TicklogPlayerSpotanim(const struct ToriRSServer* srv,
                                        const struct ToriRSServerPlayer* player, int spotanim,
                                        int height, int delay, int spot_slot);
void ToriRSServer_TicklogLocAnim(const struct ToriRSServer* srv, int coord, int loc_id, int shape,
                                 int angle, int seq_id);
void ToriRSServer_TicklogNpcSay(const struct ToriRSServerNpc* npc, char const* text);
void ToriRSServer_TicklogNpcHeal(const struct ToriRSServerNpc* npc, int gained, int after,
                                 int base, char const* source);
/** File-only HUDBAR row: the HUD's fill against the overhead bar's, see the kind. */
void ToriRSServer_TicklogHudbar(const struct ToriRSServerNpc* npc, int hud_fill, int head_fill,
                                int width, int hud_cur, int hud_max);
/** File-only NPC_HEADBAR row: the overhead bar an NPC_INFO carried, once per npc per tick. */
void ToriRSServer_TicklogNpcHeadbar(const struct ToriRSServerNpc* npc, int headbar, int fill,
                                    int width);
/** Once per tick, after phase_players: a PLAYER_TILE row for every logged-in
 *  player and an NPC_TILE row for every npc within 32 tiles of a player whose
 *  tile changed since the last row it got. */
void ToriRSServer_TicklogTickEnd(struct ToriRSServer* srv);

/** File-only rows (see TORIRSSERVER_TICKLOG_RAIDER): a player-initiated
 *  trigger a script ran for, and an `[opheld*]` that consumed its obj. */
void ToriRSServer_TicklogInput(const struct ToriRSServer* srv,
                               const struct ToriRSServerPlayer* player, int trigger, int type,
                               int npc_slot, char const* label);
void ToriRSServer_TicklogConsume(const struct ToriRSServer* srv,
                                 const struct ToriRSServerPlayer* player, int obj, int op,
                                 int hitpoints_before, int prayer_before, char const* label);

/**
 * The npc whose script is dealing the damage being applied, for the
 * HIT_PLAYER row's dealer: the `damage`/`p_overhit` opcodes run with the
 * VICTIM active, so the npc is only known to the script state that called
 * them. Set to the slot around the call and back to -1 after it.
 */
void ToriRSServer_TicklogSetDealerNpc(int slot);
/** The script applying an `npc_damage`, or NULL after: the HIT_NPC row's label. */
void ToriRSServer_TicklogSetHitSource(char const* script_name);
/** A heal splat on a player: a HEAL_PLAYER row labelled `source`. */
void ToriRSServer_TicklogHealPlayer(const struct ToriRSServer* srv, const struct ToriRSServerPlayer* player,
                                    int amount, int hitsplat, int fill, char const* source);

/**
 * Route one decoded client packet into the game state, now.
 *
 * `name` is a canonical PKTOUT_NAME_*; `payload`/`len` exclude the opcode and
 * any length prefix. Takes the *player* rather than the world because a packet
 * is something one client said: this is the second half of the encoder pass, on
 * the inbound side, and it is what makes `srv->active_player` correct for the
 * whole of the handler's work.
 *
 * A client's packets do not come here directly: they go through
 * ToriRSServer_WorldInput and are handled inside the tick. This is the handler
 * that phase runs, and the one a packet handler forwarding a packet calls.
 */
void
ToriRSServer_WorldHandle(
    struct ToriRSServerPlayer* player,
    int name,
    const uint8_t* payload,
    int len);

/**
 * A packet a client sent, queued for the next world tick.
 *
 * The reference decodes client input inside the tick (LostCity World.cycle:
 * processClientsIn), so whatever a packet starts runs in that tick, its output
 * leaves at that tick's end, and a `p_delay(n)` it reaches resumes n + 1 ticks
 * later. Handled as it arrived, between ticks, a click's script ran on the
 * previous tick's clock while its packets left with the next one, so every
 * delay it started came out one tick short on the wire (RSProx 4286: the canoe
 * ride's fade on C and teleport on C+2 arrived a tick apart).
 *
 * The record is copied; the queue is drained in arrival order by the tick's
 * client-input phase. Asserts there is room: the session asks
 * ToriRSServer_WorldInputRoom before it decodes, and the harnesses queue far
 * less than a tick's worth.
 */
void
ToriRSServer_WorldInputFree(struct ToriRSServerPlayer* player);

void
ToriRSServer_WorldInput(
    struct ToriRSServerPlayer* player,
    int name,
    const uint8_t* payload,
    int len);

/**
 * The input-queue name of a SETTINGS_VAR control frame (net/torirs_control.h):
 * queued by ToriRSServer_WorldControlIn as the session reads it, so the write
 * is applied in the tick in order with the player's packets. Not a packet
 * name -- PKTOUT names are 0 and up -- and never on any wire.
 */
#define TORIRSSERVER_INPUT_SETTINGS_VAR (-1)

/** The input-queue name of a DEBUG_REQ control frame (the game's "Debug-"
 *  menu rows, ToriRSServer_DebugGameRequest). Read even from a player in a
 *  halted zone, whose other input is dropped. */
#define TORIRSSERVER_INPUT_DEBUG_REQ (-2)

/**
 * A ToriRS client's control frame (net/torirs_control.h, client to server),
 * as the session read it. DEVICE_REPORT is latched here and applied in the
 * tick (phase_clients_in), where the gameframe can change; SETTING_REQUEST is
 * answered at once; SETTINGS_VAR is queued as TORIRSSERVER_INPUT_SETTINGS_VAR.
 * Any other type is logged and dropped.
 */
void
ToriRSServer_WorldControlIn(
    struct ToriRSServerPlayer* player,
    int type,
    const uint8_t* payload,
    int len);

/** What ToriRSServer_SettingsVarWrite made of a player's settings write. */
enum ToriRSServerSettingsVerdict
{
    TORIRSSERVER_SETTINGS_APPLIED = 0,
    /** The var is not one an All Settings row writes (or not in this cache). */
    TORIRSSERVER_SETTINGS_REFUSED_VAR,
    /** The var is, but no row writes this value to it. */
    TORIRSSERVER_SETTINGS_REFUSED_VALUE,
};

/**
 * A player's All Settings write: `kind` TORIRS_CONTROL_SETTINGS_VARBIT or
 * _VARP, the var, its value. Applied (transmitted, and saved where content
 * says the var is perm) only for a var content's `settings_player_varbit` /
 * `settings_player_varp` enum lists, with a value in 0..what it lists -- the
 * set an All Settings row's apply hub writes, generated from the cache
 * (tools/settings/gen_settings_player_vars.py). No staff test: this is what an
 * ordinary player's settings panel does. Everything else is refused, logged,
 * and the client's copy put back to the server's.
 */
enum ToriRSServerSettingsVerdict
ToriRSServer_SettingsVarWrite(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int kind,
    int var,
    int value);

/** Whether `player`'s input queue can take a packet of `len` payload bytes. */
int
ToriRSServer_WorldInputRoom(
    const struct ToriRSServerPlayer* player,
    int len);

/** The on-login burst for one player: scene, gameframe, containers, stats,
 *  first info tick. */
void
ToriRSServer_WorldLogin(struct ToriRSServerPlayer* player);

/** The welcome screen as the login burst mounts it on a real client's
 *  toplevel_display (RSProx index 4339): welcome_screen in displaymodal, then
 *  the message of the week's text and models, the update link and the CRM
 *  banner. ToriRSServer_WorldLogin calls it when the login shows the screen;
 *  public so a selftest can capture the burst without a session. */
void
ToriRSServer_WorldOpenWelcomeScreen(struct ToriRSServerPlayer* player);


/**
 * Put `loc_id` on (x, z, level) with this shape, or remove what is there when
 * `loc_id < 0`. Returns 0 when the id is not in the cache or the tile is outside
 * the built scene, in which case nothing changed.
 *
 * This is the one door every runtime loc mutation goes through, and it does
 * three things that have to happen together: move the scene's collision, record
 * the change in the ZoneMap, and queue the zone event. It replaced
 * `ToriRSServer_WorldBroadcastLoc`, which did only the last of the three and did it
 * by walking the player pool — correct for everyone standing there at the time
 * and invisible to everyone else, forever, because a broadcast has no memory.
 *
 * `(x, z, level, shape)` is the key rather than a scene slot because that is
 * what LOC_ADD_CHANGE and LOC_DEL carry, and because a scene slot does not
 * survive a rebuild.
 *
 * `kind` is `loc_add` versus `loc_change`, and the two are not the same
 * mutation even though they can name the same tile. The reference's `loc_add`
 * appends a loc to the zone and leaves the map square's own loc standing
 * (`Zone.addLoc` / `World.addLoc` — neither touches an existing one), where
 * `loc_change` mutates that loc in place (`World.changeLoc` removes its
 * collision and adds the new type's). Collapsing both onto "replace whatever is
 * on this tile" is what made an opened door eat the wall it swung against.
 */
enum ToriRSServerLocSetKind
{
    /** `loc_change`, and every revert: mutate the loc that is on the tile. */
    TORIRSSERVER_LOC_SET_CHANGE = 0,
    /** `loc_add`: a new loc over whatever the map square has here. */
    TORIRSSERVER_LOC_SET_ADD = 1,
};

int
ToriRSServer_WorldLocSet(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int loc_id,
    int angle,
    enum ToriRSServerLocSetKind kind);

/**
 * `ToriRSServer_WorldLocSet` with the placement's own right-click menu attached
 * (struct ToriRSServerLocOps) — the LOC_ADD_CHANGE_V2 opFlags/ops fields.
 *
 * A separate entry point rather than a tenth parameter on the one above,
 * because every existing caller — trees regrowing, crops advancing, the revert
 * queue — places a loc that means exactly what its loctype means, and threading
 * a "no menu" argument through all of them would say the opposite of what those
 * call sites are: they are not declining to override, they have nothing to
 * override. `ToriRSServer_WorldLocSet` is that case spelled once.
 *
 * `ops` is required. It is meaningless on a removal (`loc_id < 0`), which
 * carries no menu on the wire; pass the default there.
 */
int
ToriRSServer_WorldLocSetOps(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int loc_id,
    int angle,
    enum ToriRSServerLocSetKind kind,
    const struct ToriRSServerLocOps* ops);

/** Re-apply every recorded loc change to EVERY built scene window. Without
 *  this the server forgets its own doors whenever a window is rebuilt — which
 *  it did, despite a comment claiming otherwise. Idempotent per window, so
 *  running it over windows that already carry the changes is safe. */
void
ToriRSServer_WorldLocsReapply(struct ToriRSServer* srv);

/** Build the ROOT collision window at the world's home zone, choosing the
 *  cache or the map-instance descriptors by where that zone is. Player windows
 *  are built by the per-player rebuild, not by this. */
void
ToriRSServer_WorldSceneRebuild(struct ToriRSServer* srv);

/** Re-show an instance whose zones just changed to the players inside it. The
 *  `map_instance_build` half that belongs to the world rather than the registry. */
void
ToriRSServer_WorldMapInstanceBuilt(
    struct ToriRSServer* srv,
    int handle);

/** Release a pooled instance and all world-owned location and floor-object
 *  state in its destination rectangle. Content still owns actor teardown. */
int
ToriRSServer_WorldMapInstanceFree(
    struct ToriRSServer* srv,
    int handle);

/** Stand up in the instance every static spawn whose tile was copied into it
 *  (`map_instance_spawnnpcs`); the count. */
int
ToriRSServer_WorldMapInstanceSpawnNpcs(
    struct ToriRSServer* srv,
    int handle);

/** Put the player on an absolute tile, clearing the walk and rebuilding the
 *  scene if the destination left the current one. */
void
ToriRSServer_WorldTeleport(
    struct ToriRSServer* srv,
    int level,
    int abs_x,
    int abs_z);

/** LostCity's `player.delayed`: a script of this player's own is parked on
 *  `p_delay`/`p_arrivedelay` and has not resumed yet. While it holds, the
 *  server refuses the held-item and inventory-button packets outright
 *  (`player_delayed_blocks_packet`) -- the quest driver's
 *  `api_drive.player_delayed` asks this so a crossing does not hand its
 *  caller a player whose next item use is dropped. A dialogue wait is not a
 *  delay. Returns 1 when delayed. */
int
ToriRSServer_PlayerDelayed(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player);

/* ------------------------------------------------------------------ */
/* World map (torirs_server_worldmap.c)                                      */
/* ------------------------------------------------------------------ */

/** Arm the orb's and the close button's ops with IF_SETEVENTS. Without this the
 *  client never sends the click — rev 230 has no clickable-by-default. */
void
ToriRSServer_WorldMapLogin(struct ToriRSServer* srv);

/** Mount / unmount interface 595 in the toplevel's floater slot. */
void
ToriRSServer_WorldMapOpen(struct ToriRSServer* srv);
void
ToriRSServer_WorldMapClose(struct ToriRSServer* srv);

/** Claim an IF_BUTTON<op> aimed at the orb or the map's close button. Returns
 *  1 when it was one of those, 0 to let the normal button routing have it. */
int
ToriRSServer_WorldMapHandleButton(
    struct ToriRSServer* srv,
    int uid,
    int op);

/** CLICK_WORLD_MAP: the player clicked a tile on the open map. */
void
ToriRSServer_WorldMapClick(
    struct ToriRSServer* srv,
    int level,
    int abs_x,
    int abs_z);

/** Once per tick: refresh the "you are here" marker while the map is open. */
void
ToriRSServer_WorldMapTick(struct ToriRSServer* srv);

/**
 * Drive the game logic with no socket attached and assert the results.
 *
 * Walking, equipping and slot-dragging are all decided here rather than in the
 * client, so they can be exercised — and regressed — without a client at all.
 * That matters because the rev-230 gameframe cannot currently deliver an
 * inventory item op to a server (see docs/archive/2026-07/osrs230_mockserver.md), so this is
 * the only thing standing between "the equipment code is written" and "the
 * equipment code works". Returns the number of failures.
 */
int
ToriRSServer_WorldSelftest(void);

/** Absolute tile of scene-local (0,0) for a scene whose origin zone is `zone`.
 *  Entity coordinates in the info streams are relative to this. */
static inline int
ToriRSServer_SceneOrigin(int zone)
{
    return (zone - 6) * 8;
}

/**
 * `p_orientation`: the way the player faces now -- toward the npc or player
 * they face, else `orientation`. 0 south, 512 west, 1024 north, 1536 east.
 */
int
ToriRSServer_PlayerOrientation(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player);

/** Direction index for a one-tile step, in the client's World_CoordStep
 *  numbering: 0 NW, 1 N, 2 NE, 3 W, 4 E, 5 SW, 6 S, 7 SE. -1 when (dx, dz) is
 *  not a single tile. */
int
ToriRSServer_StepDirection(
    int dx,
    int dz);

/** The tile delta a direction index moves by — `ToriRSServer_StepDirection`
 *  inverted. (0, 0) for anything outside 0..7. */
void
ToriRSServer_StepDelta(
    int dir,
    int* dx,
    int* dz);

/* ------------------------------------------------------------------ */
/* Sequence names (torirs_server_seqinfo.c)                                  */
/* ------------------------------------------------------------------ */

/**
 * Healthbar widths (config group 33), the denominator a HEADBAR fill is a
 * fraction of. Returns the table size, 0 when the cache has no such group.
 */
int
ToriRSServer_HealthbarInfoLoad(struct RSCache_ServerPack* pack);

void
ToriRSServer_HealthbarInfoFree(void);

int
ToriRSServer_HealthbarInfoCount(void);

struct ToriRSServerKindRecords;
/** The decode half of ToriRSServer_HealthbarInfoLoad, from records already
 *  read; replaces the table. Its length (ToriRSServer_HealthbarInfoCount) is
 *  in slots: a server-only healthbar is one more entry. */
int
ToriRSServer_HealthbarInfoLoadRecords(const struct ToriRSServerKindRecords* records);

/** Opcode 14 for a healthbar id, or the client constructor's default. Never 0,
 *  so it is always safe to divide by. */
int
ToriRSServer_HealthbarWidth(int id);
/** A bar's fill for `left` of `span`, in the bar's `width` units (Jagex's rounding). */
int
ToriRSServer_HealthbarFill(int left, int span, int width);

/**
 * The overhead bar's fill for this npc, in its bar's width units, and that
 * width through `width_out`: (hitpoints - headbar_reserve) * width /
 * (max_hitpoints - headbar_reserve), clamped to 0..width. -1 when the npc
 * draws no overhead bar (`healthbar=null`, or no maximum). The NPC_INFO
 * HEADBAR encoder sends exactly this number.
 */
int
ToriRSServer_NpcHeadbarFill(const struct ToriRSServerNpc* npc, int* width_out);

/** class381 var10: the fill denominator when a record states no opcode 14. */
#define TORIRSSERVER_HEALTHBAR_DEFAULT_WIDTH 30

/** Index every sequence's debug name. Returns the count, 0 when absent. */
int
ToriRSServer_SeqInfoLoad(struct RSCache_ServerPack* pack);

struct ToriRSServerKindRecords;
/** The decode half of ToriRSServer_SeqInfoLoad, from records already read;
 *  replaces the tables. They are by seq slot (ToriRSServer_SeqInfoSlots), so
 *  a server-only seq is one more entry. Returns the named records. */
int
ToriRSServer_SeqInfoLoadRecords(const struct ToriRSServerKindRecords* records);

const struct ToriRSServerIdSlots*
ToriRSServer_SeqInfoSlots(void);

void
ToriRSServer_SeqInfoFree(void);

/** Sequence id for an exact debug name, or -1. */
int
ToriRSServer_SeqByName(const char* name);

/** A sequence's total frame length in client cycles (30 to a server tick), or 0
 *  for an unknown id: the length the client plays an action track for. */
int
ToriRSServer_SeqLengthCycles(int seq_id);

/**
 * A sequence's animation priority — cache opcode 5, `forcedpriority` in the
 * unpacked configs, default 5 for a record that omits it.
 *
 * This is the number `ToriRSServer_AnimPlay_*` compares. It is NOT the record's
 * `priority` field (opcode 10) or its `precedence` (opcode 9), both of which
 * are client-side rendering concerns; the reference's `SeqType.priority`, the
 * one its `playAnimation` gate reads, decodes opcode 5.
 */
int
ToriRSServer_SeqPriority(int seq_id);

/**
 * Whether the LOADED cache's sequence archive actually carries this id.
 *
 * `ToriRSServer_SeqPriority` cannot say: an id past the end of the table answers
 * with the default, which is indistinguishable from a record that really states
 * 5. That matters for content living in one world's cache — a check about that
 * world's animation run against the pristine cache would compare two defaults
 * and read as a genuine result. Callers that mean "skip unless it is loaded" ask
 * here first.
 */
int
ToriRSServer_SeqPriorityKnown(int seq_id);

/* ------------------------------------------------------------------ */
/* Animation (torirs_server_combat.c)                                        */
/* ------------------------------------------------------------------ */

/*
 * Play an animation, subject to the priority gate.
 *
 * The reference's rule, from `PathingEntity.playAnimation`: a new sequence
 * replaces the one already queued for this tick only when its priority is
 * greater than or equal to the incumbent's. `anim_id` is cleared to -1 in phase
 * 11 alongside the masks, so the comparison never reaches across ticks.
 *
 * Why it matters here rather than being a nicety: an npc swings in phase 4 and
 * is hit in phase 5, so *every* exchange wrote the attack animation and then
 * overwrote it with the block. Combat looked like it had no attack animation at
 * all — and only for the npcs whose block animation the player's swing actually
 * triggered, which is all of them. goblin_attack_unarmed declares
 * `forcedpriority=6` against goblin_block's default 5 for exactly this reason:
 * the data says a swing outranks a flinch, and nothing was reading it.
 *
 * Returns 1 when the animation was taken.
 */
int
ToriRSServer_AnimPlayNpc(
    struct ToriRSServerNpc* npc,
    int seq_id,
    int delay);

int
ToriRSServer_AnimPlayPlayer(
    struct ToriRSServerPlayer* player,
    int seq_id,
    int delay);

/* ------------------------------------------------------------------ */
/* Combat (torirs_server_combat.c)                                           */
/* ------------------------------------------------------------------ */

/** Is this npc type a valid combat target? Decided by the cache's own menu ops,
 *  the same test the client's minimenu makes. */
int
ToriRSServer_CombatAttackable(int npc_type);

/**
 * Stop fighting, and tell the client to stop facing.
 *
 * The two halves are one action: dropping `combat_target` without sending a
 * FACE_ENTITY of -1 leaves the client turned toward a corpse forever, because
 * the mask is a latch — nothing un-faces an entity except being told to. That
 * is the whole of "facing never clears after clicking away".
 */
void
ToriRSServer_CombatStopPlayer(struct ToriRSServer* srv);

/** The same for a named player, which the npc-death path needs: it has to end
 *  the fight for everyone attacking the corpse, not only for whoever's turn it
 *  is. */
void
ToriRSServer_CombatStopPlayerAt(struct ToriRSServerPlayer* player);
void
ToriRSServer_CombatStopNpc(
    struct ToriRSServer* srv,
    int slot);

/**
 * Does this npc fight by multi-combat rules where it stands?
 *
 * `maps/multiway.csv` over the npc's own tile (the reference asks
 * `map_multiway(npc_coord)`, not the player's), or `forcemulti` on its record.
 * Every single-way refusal below opens with this.
 */
int
ToriRSServer_CombatMultiway(const struct ToriRSServerNpc* npc);

/**
 * Is this tile multi-way? The one answer combat, the multi-combat icon and
 * `map_multiway` all give: on the real map the zone set; in a map instance
 * multi-way, unless the template square the tile was copied from is listed in
 * `maps/instance_singleway.csv`.
 */
int
ToriRSServer_TileMultiway(
    int x,
    int z,
    int level);

/** Ticks left on the player's `%lastcombat` + 8, or 0 when he is free. */
int
ToriRSServer_CombatSinglesTicksLeft(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player);

/**
 * The npc in `slot` is dying or leaving a fight for good: clear its
 * `%npc_lastcombat`, and `%lastcombat` on every player whose
 * `%aggressive_npc` it is.
 */
void
ToriRSServer_CombatSinglesRelease(
    struct ToriRSServer* srv,
    int slot);

/** The player's combat level, by OldSchool's melee formula. Shared by the
 *  aggression check and the combat tab's `combat_level` varbit. */
int
ToriRSServer_CombatLevel(const struct ToriRSServerPlayer* player);

/** Mark a stat as changed so phase 10 flushes it. */
void
ToriRSServer_CombatStatMark(
    struct ToriRSServerPlayer* player,
    int stat);

/** Keep the hitpoints stat and the player's hitpoints in step. Call after any
 *  change to either; they are one number in two places. */
void
ToriRSServer_CombatSyncHitpoints(struct ToriRSServerPlayer* player);

/** Base level for a whole-XP total (LostCity `getLevelByExp`). */
int
ToriRSServer_CombatLevelForXp(int experience);

/** Whole XP at the start of `level` (LostCity `getExpByLevel`). Level 1 is 0. */
int
ToriRSServer_CombatXpForLevel(int level);

/** Set base, boosted, and XP for a skill to a clean level (cheat / ::setlevel). */
void
ToriRSServer_CombatSetLevel(
    struct ToriRSServerPlayer* player,
    int stat,
    int level);

/** Clamp an experience total, in tenths, into [0, TORIRSSERVER_XP_MAX_TENTHS]. Takes
 *  64 bits so a caller can hand it a sum that has already left `int` range. */
int
ToriRSServer_CombatClampXp(long long tenths);

/** Move experience, in tenths of a point. A negative amount takes it away; the
 *  total is clamped either way. Re-levels and marks the stat. */
void
ToriRSServer_CombatAddXp(
    struct ToriRSServer* srv,
    int stat,
    int tenths);

/** Engage an npc in melee: face it, walk beside it, and start swinging. */
void
ToriRSServer_CombatEngage(
    struct ToriRSServer* srv,
    int slot);

/** True once TORIRSSERVER_AFK_COMBAT_TICKS have passed with no player input, which
 *  is when OldSchool stops the character fighting. See its definition. */
int
ToriRSServer_CombatPlayerAfk(const struct ToriRSServerPlayer* player);

/** Client cycles (20 ms) in one server tick (600 ms). */
#define TORIRSSERVER_CLIENT_CYCLES_PER_TICK 30

/** The landing cycle of a projectile sent THIS tick at `target` (the wire's
 *  `slot + 1` / `-pid - 1`), or 0 when the last one sent was not at it. A
 *  queue armed now stores it, so the hit it later lands waits for the shot. */
int
ToriRSServer_ProjectileLandCycleFor(
    const struct ToriRSServer* srv,
    int target);

/** Client cycles a hitmark added now waits before it is drawn: what is left
 *  of the flight of the projectile the running queued hit rides, else 0. */
int
ToriRSServer_HitClientDelay(const struct ToriRSServer* srv);

/** Does zero hitpoints leave this npc's death to its script
 *  (`param=death_script,yes`)? The engine then plays no death of its own. */
int
ToriRSServer_CombatNpcDeathScripted(const struct ToriRSServerNpc* npc);

/** Apply damage and the hitsplat that carries it. A zero amount is a block
 *  splat, not nothing — otherwise a miss looks like a dropped swing. */
void
ToriRSServer_CombatHitNpc(
    struct ToriRSServer* srv,
    int slot,
    int type,
    int amount);
/** `npc_die`: the npc dies now -- hitpoints 0 with no hitsplat, its death
 *  sound and animation this tick, then the corpse wait and the reap. The
 *  reference's `setHitpoints(0)` + `sendDeath()`, for an npc that ends without
 *  being killed (a Matomenos absorbed by the Maiden). The npc must be alive. */
void
ToriRSServer_CombatNpcDie(
    struct ToriRSServer* srv,
    int slot);
/** Arm the active NPC's 30-tick poison timer. A stronger existing timer wins;
 * equal severity refreshes its source, matching ContentAPI.applyPoison. */
void
ToriRSServer_CombatPoisonNpc(
    struct ToriRSServer* srv,
    int slot,
    const struct ToriRSServerPlayer* source,
    int severity);
/**
 * The same hit with the ATTACKER named, for the splat the victim is shown.
 *
 * `ToriRSServer_CombatHitPlayer` records dealer -1 ("nobody"), which is right
 * for every hit an npc lands and wrong for player-versus-player: setting 5
 * tints "damage that you did not deal", and a hit from another player is the
 * whole of what that row is about. The plain form cannot answer it, because it
 * runs with the VICTIM as `srv->active_player` -- the attacker is not on the
 * stack by the time it is called.
 *
 * `dealer_slot` is a player pool index, or -1 for damage no player owns.
 */
void
ToriRSServer_CombatHitPlayerFrom(
    struct ToriRSServer* srv,
    int type,
    int amount,
    int dealer_slot);

/** The same hit with no attacker: an npc's swing, poison, a trap. Setting 5
 *  leaves those untinted, which is what "damage that you did not deal" means. */
void
ToriRSServer_CombatHitPlayer(
    struct ToriRSServer* srv,
    int type,
    int amount);
/** Display a player hitsplat without mutating Hitpoints or causing death. */
void
ToriRSServer_CombatHitmarkPlayer(
    struct ToriRSServer* srv,
    int type,
    int amount);
/**
 * `hitmark_bar`: a cosmetic splat on the active player whose victim sees
 * `self_type` and every other viewer `other_type`, carrying `healthbar` at
 * `fill` (the bar's own units) instead of the hitpoints bar this tick.
 * Changes no Hitpoints. Wintertodt's cold is the one user (Warmth, not HP).
 */
void
ToriRSServer_CombatHitmarkPlayerBar(
    struct ToriRSServer* srv,
    int self_type,
    int other_type,
    int amount,
    int healthbar,
    int fill);
/**
 * Display an NPC hitsplat, and the overhead health bar that rides with it,
 * without mutating Hitpoints or provoking retaliation.
 *
 * The cosmetic twin of `ToriRSServer_CombatHitNpc`, for a splat whose health
 * effect the caller owns separately -- Xarpus absorbing an exhumed's orb shows
 * the heal as a splat and does the healing with `npc_statheal`. Zero is a real
 * amount here and stays the caller's chosen type rather than becoming a block
 * splat: a heal for nothing is still a heal, and the damage path's
 * zero-means-block rule is about a swing that missed.
 */
void
ToriRSServer_CombatHitmarkNpc(
    struct ToriRSServer* srv,
    int slot,
    int type,
    int amount);
/** Envenom the NPC: 6 on the first hit, 2 more each hit to 20, every 30
 * ticks (wiki Venom). It replaces a poison; an envenomed npc keeps its venom. */
void
ToriRSServer_CombatVenomNpc(
    struct ToriRSServer* srv,
    int slot,
    const struct ToriRSServerPlayer* source);
void
ToriRSServer_CombatNpcPoisonTick(struct ToriRSServer* srv, int slot);
/** One npc's turn of `Npc.processRegen`: every stat, hitpoints included,
 * one toward its base each `TORIRSSERVER_NPC_REGEN_TICKS` turns. */
void
ToriRSServer_CombatNpcRegenTick(struct ToriRSServer* srv, int slot);

/** Called from tick phases 5, 4 and 1 respectively. */
void
ToriRSServer_CombatPlayerTick(struct ToriRSServer* srv);
void
ToriRSServer_CombatNpcTick(
    struct ToriRSServer* srv,
    int slot);
void
ToriRSServer_CombatRespawnTick(struct ToriRSServer* srv);

/* ------------------------------------------------------------------ */
/* Shared world helpers (torirs_server_world.c)                              */
/* ------------------------------------------------------------------ */

/** Deterministic roll in [lo, hi] from the WORLD stream -- a draw no entity
 *  owns. An npc's or a player's roll uses ToriRSServer_RandomFrom on its own
 *  stream instead (see `struct ToriRSServerRandomStream`). */
int
ToriRSServer_Random(
    struct ToriRSServer* srv,
    int lo,
    int hi);

/** Deterministic roll in [lo, hi] from one stream's `engine` state. */
int
ToriRSServer_RandomFrom(
    struct ToriRSServerRandomStream* stream,
    int lo,
    int hi);

/** The player's own stream, seeded from its `name37` (its slot when it has
 *  no name, which only a selftest player lacks) the first time it is asked. */
struct ToriRSServerRandomStream*
ToriRSServer_WorldPlayerRandom(struct ToriRSServerPlayer* player);

/** The java.util.Random state `SSVM_EnvSeed(env, seed)` would give, so an
 *  entity's script stream starts where a seeded env would. */
uint64_t
ToriRSServer_RandomScriptSeed(uint64_t seed);

/** A run name's npc world seed (`ToriRSServer.npc_run_seed`): a 64-bit hash
 *  of the whole name, case folded as a login is, never 0. Every character
 *  counts -- unlike `name37`, two names that share their first 12 still
 *  differ. */
uint64_t
ToriRSServer_NpcRunSeedFromName(const char* name);

/** An npc reached zero hitpoints: run its drop table and leave the loot. */
/** Spawn an npc and return its slot, or -1. `npc_add`'s entry point. */
int
ToriRSServer_WorldNpcSpawn(
    struct ToriRSServer* srv,
    int type,
    int x,
    int z,
    int level);

/**
 * The despawn choke point. Every real despawn site calls this instead of
 * writing `npc->active = 0` directly: it still clears `active` immediately
 * (same-tick game logic — `npc_find`, `huntall`, `npc_hastarget` — must keep
 * seeing the npc as gone right away), but defers the slot's eligibility for
 * `npc_spawn`'s free-slot scan by queuing a free command instead of letting
 * it be reused same-tick. See docs/archive/2026-08/torirs_server_npc_slot_reap.md. Safe to call on
 * an already-inactive slot (no-op).
 */
void
ToriRSServer_WorldNpcFree(
    struct ToriRSServer* srv,
    int slot);

/**
 * Once per tick, from phase_cleanup, after every player's NPC_INFO for this
 * tick has already gone out: drains `npc_free_queue`, clearing `pending_free`
 * on each entry. This is the only place a slot becomes eligible for
 * `npc_spawn`'s scan again.
 */
void
ToriRSServer_WorldNpcReap(
    struct ToriRSServer* srv);

/** Resolve an npc's owner, rejecting a logged-out or reused player slot. */
struct ToriRSServerPlayer*
ToriRSServer_WorldNpcOwner(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc);

/** Whether a script search (npc_find*, npc_huntall, npc_finduid) run on behalf
 *  of `player` may find this npc. NULL is a sentinel, not an absent argument: a
 *  search with no player at all -- an npc's own `[ai_*]` script in the npc
 *  phase, which binds none -- and it finds the public npcs only, never one
 *  that is private to some player. */
int
ToriRSServer_WorldNpcFindable(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player);

/** Whether this player may observe/address an npc. Unowned npcs are public;
 * owned npcs are private to the exact login generation that owns them. */
int
ToriRSServer_WorldNpcVisibleTo(
    struct ToriRSServer* srv,
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player);

/** Bind an npc to this exact player login. NULL clears the relation. */
void
ToriRSServer_WorldNpcSetOwner(
    struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player);

/** Add (1) or remove (0) this npc's occupancy flags from the collision map. */
void
ToriRSServer_WorldNpcOccupancy(
    struct ToriRSServerNpc* npc,
    int add);

/**
 * `npc_setblockwalk`: the npc's blockwalk (0 none, 1 npc, 2 all, 3 player)
 * from now on, its occupancy released at the old mask and retaken at the new.
 * Every later release (a step, a death's reap, a despawn, `npc_del`) reads the
 * field, so it clears what was stamped; a respawn takes the type's own back.
 */
void
ToriRSServer_WorldNpcSetBlockwalk(
    struct ToriRSServerNpc* npc,
    int blockwalk);

/**
 * Move an npc without walking it there — `PathingEntity.teleport()`.
 *
 * The one entry point for a discontinuous move, because four things have to
 * happen together and every site that open-coded them forgot at least one: the
 * collision stamp moves with the npc, the route it was walking is abandoned,
 * `step_dir` is cleared (a teleport is not a step, and leaving it set makes the
 * client glide the npc across the map), and `tele` is raised so NPC_INFO
 * re-adds it rather than leaving every client's copy behind. See `tele`.
 */
void
ToriRSServer_WorldNpcTeleport(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level);

/**
 * `ToriRSServer_WorldNpcTeleport` that never glides: a `telejump` however short
 * the move, removed and re-added in place (`npc_telejump`). Ezekiel's two-tile
 * leap beside the cage is one (RSProx 4301 [204], 4300 [1068]).
 */
void
ToriRSServer_WorldNpcJump(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level);

/**
 * `ToriRSServer_WorldNpcJump` with the re-add's jump bit clear (`npc_teleslide`):
 * RSProx's `[teleport]`. Ezekiel's swords fly 12 tiles this way (4301 [95]).
 */
void
ToriRSServer_WorldNpcSlide(
    struct ToriRSServerNpc* npc,
    int x,
    int z,
    int level);

/**
 * Queue a single walk destination — `PathingEntity.queueWaypoint()`, which is
 * all `npc_walk` is in the reference (`NpcOps.ts` NPC_WALK). The route is not
 * computed here: the npc phase's greedy stepper advances one tile a tick toward
 * the waypoint, so a script that wants a path re-queues each tick the way
 * `[ai_timer,inferno_moving_safespot]` does.
 *
 * Distinct from `ToriRSServer_WorldNpcWalkTo`, which runs the naive pathfinder
 * *and* takes a step immediately: that is the mode/chase mover, and calling it
 * from a script would take two steps on the tick the script ran.
 */
void
ToriRSServer_WorldNpcQueueWaypoint(
    struct ToriRSServerNpc* npc,
    int x,
    int z);

void
ToriRSServer_WorldNpcDied(
    struct ToriRSServer* srv,
    int slot);

void
ToriRSServer_WorldNpcSlayerCredit(
    struct ToriRSServer* srv,
    int slot);

/**
 * The mode a *fresh* npc of this record stands in: patrol when it has a route,
 * else a content `defaultmode=`, else wander when it has a radius and none when
 * it has not.
 *
 * Shared rather than restated, because "what was this npc doing before anything
 * happened to it" is asked at three different moments — spawn, the escape mode
 * giving up, and a death — and the three answers have to agree. They did not:
 * the escape fallback omitted the patrol clause, so Hans, shoved into
 * `playerescape` and stuck, came back a wanderer.
 */
int
ToriRSServer_WorldNpcDefaultMode(const struct ToriRSServerNpc* npc);

/*
 * `Npc.resetDefaults()` — stop whatever standing mode is running and go back to
 * what this record does when nothing is being done to it.
 *
 * One function because the target has to be dropped with the mode. Leaving
 * `mode_target_gen` set behind a `none`/`wander` mode is a dangling aim: the
 * next `npc_setmode(playerface)` from a script with no active player would pick
 * up the previous conversation's partner.
 */
static inline void
ToriRSServer_NpcResetDefaults(struct ToriRSServerNpc* npc)
{
    assert(npc);
    npc->mode = ToriRSServer_WorldNpcDefaultMode(npc);
    npc->mode_target_pid = 0;
    npc->mode_target_gen = 0;
}

/** Bind a player-facing mode to the player it is being held against. A NULL or
 *  logged-out player unbinds, and the mode machine treats that as an invalid
 *  target and resets. */
static inline void
ToriRSServer_NpcSetModeTarget(
    struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player)
{
    assert(npc);
    /* null-sentinel: NULL clears the target */
    if( !player || !player->active )
    {
        npc->mode_target_pid = 0;
        npc->mode_target_gen = 0;
        return;
    }
    npc->mode_target_pid = player->pid;
    npc->mode_target_gen = player->login_generation;
}

/**
 * `Npc.changeType()` — become `type`, and for `duration > 0` become
 * `spawn_type` again that many ticks later.
 *
 * The one door into a transformation, because it is two things that have to
 * happen together: the new record has to be resolved into the live npc (combat
 * definition, footprint, turnspeed, animations) *and* the client has to be told
 * with a CHANGE_TYPE. A caller that set `npc->type` itself would get an npc
 * fighting with the old form's stats, or a client still drawing the old model.
 *
 * `duration <= 0` is permanent, and so is a change to `spawn_type` itself.
 */
void
ToriRSServer_NpcChangeType(
    struct ToriRSServerNpc* npc,
    int type,
    int duration);

/**
 * A respawning npc back to `spawn_type`: LostCity `Npc.resetEntity(respawn)`,
 * `this.type = this.baseType`. The record is resolved into the npc as a
 * transformation would, with nothing sent -- the respawn's add carries the
 * type. A form a script turned it into belonged to the life that ended.
 */
void
ToriRSServer_NpcRespawnType(struct ToriRSServerNpc* npc);

/** When a just-appeared npc may first consider roaming, staggered so a room
 *  spawned on one tick does not step in unison. Spawn and respawn both use it. */
void
ToriRSServer_WorldNpcRoamStagger(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc);


/** Drop an obj on the floor. `duration` is ticks, or -1 for a permanent spawn.
 *  Returns the ground slot, or -1 when the floor is full. */
int
ToriRSServer_WorldObjAdd(
    struct ToriRSServer* srv,
    int obj_id,
    int count,
    int x,
    int z,
    int level,
    int duration);

/** `ToriRSServer_WorldObjAdd`, visible to everyone at once but OWNED for the
 *  ironman rule (`ToriRSServerGroundObj.owner_kind`). `owner_name37` is read
 *  only for TORIRSSERVER_GROUND_OWNER_PLAYER. A stackable obj merges only into
 *  a pile with the same owner. */
int
ToriRSServer_WorldObjAddOwned(
    struct ToriRSServer* srv,
    enum ToriRSServerGroundOwner owner_kind,
    int64_t owner_name37,
    int obj_id,
    int count,
    int x,
    int z,
    int level,
    int duration);

/** Drop an obj visible only to `owner` for `private_ticks`, then to
 * everyone; owned by `owner` throughout. A non-positive private window is
 * the same as `ToriRSServer_WorldObjAddOwned`. */
int
ToriRSServer_WorldObjAddPrivate(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* owner,
    int obj_id,
    int count,
    int x,
    int z,
    int level,
    int duration,
    int private_ticks);

/** Whether this player may currently see and take the ground-object slot. */
int
ToriRSServer_WorldGroundVisibleTo(
    const struct ToriRSServer* srv,
    int slot,
    int pid);

/**
 * Whether the ironman rule refuses `player` this ground obj: they are on an
 * iron account (`varbit_ironman` non-zero) and the obj is somebody else's
 * drop or contested loot. Always false for a non-ironman and for an unowned
 * obj. Seeing the obj is a separate question (`ToriRSServer_WorldGroundVisibleTo`).
 *
 * Group ironmen are held to the plain rule: there are no groups on this server
 * for the group exception to name.
 */
int
ToriRSServer_WorldGroundIronmanBlocked(
    const struct ToriRSServer* srv,
    int slot,
    const struct ToriRSServerPlayer* player);

/** The first active ground obj of `obj_id` on that tile VISIBLE TO `viewer`,
 *  or -1. The viewer is the script's own player (an op's `player`: the state's
 *  active slot, which `huntnext` and `p_finduid` set), never the server's
 *  binding: inside a hunt the global is not the hunted raider, and in an
 *  npc's own turn there is none (2026-10-09). */
int
ToriRSServer_WorldGroundFind(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* viewer,
    int x,
    int z,
    int level,
    int obj_id);

/**
 * Remove a ground obj and tell every client that can see it.
 *
 * The removal half of the reference's `World.removeObj(obj, duration)`: the
 * zone event is queued while the obj is still filed in its zone (so the packet
 * is addressed to somewhere), the obj is then unfiled (so a client that loads
 * the zone afterwards is sent state that no longer contains it), and a map
 * *spawn* is armed to come back. Every removal path goes through this — the
 * engine's own take, and `obj_del` / `obj_takeitem` from a script.
 */
void
ToriRSServer_WorldGroundTake(
    struct ToriRSServer* srv,
    int slot);

/**
 * How a script holds a ground obj across a suspension.
 *
 * `slot + 1` in the low bits, the slot's `generation` above them, so that a
 * resumed script either finds the obj it was acting on or finds none —
 * `ToriRSServer_WorldGroundSlot` is the other half. Never 0 for a valid slot,
 * because the VM's active-entity pointer uses NULL to mean "no obj".
 *
 * The `+ 1` matches the npc and loc conventions; the generation does not exist
 * for those two and is the difference between a scene slot (whose contents a
 * rebuild replaces wholesale, which `active` already catches) and a 256-entry
 * free list that hands the same index to the next drop.
 */
intptr_t
ToriRSServer_WorldObjHandle(
    struct ToriRSServer* srv,
    int slot);

/** The ground slot a handle names, or -1 when that obj is gone. */
int
ToriRSServer_WorldGroundSlot(
    struct ToriRSServer* srv,
    intptr_t handle);

/** Drop the player's queued route. */
void
ToriRSServer_WorldStepsClear(struct ToriRSServerPlayer* player);

/**
 * Suppress or restore player-originated movement and action input.
 *
 * Locking immediately abandons pathing, interaction, and outgoing combat.
 * It deliberately does not make the player busy: queued scripts/timers and
 * incoming combat keep advancing. Both functions act on `active_player`.
 */
void
ToriRSServer_WorldPlayerLock(struct ToriRSServer* srv);
void
ToriRSServer_WorldPlayerUnlock(struct ToriRSServer* srv);

/**
 * Abandon what a landing stun takes away: the route, the facing, outgoing
 * combat, and the latched interaction.
 *
 * Called by `p_stun` when the stun lands and again on every stunned tick, so
 * an interaction that arrived through some path the inbound gate does not
 * cover cannot sit waiting for the stun to lift. Acts on the player passed,
 * not on `active_player`, because the tick phase already holds one.
 */
void
ToriRSServer_WorldStunInterrupt(struct ToriRSServerPlayer* player);

/** The player's plane changed: drop entity/zone tracking for the old plane so
 *  the new one is FULL_FOLLOWSed. Does **not** queue a scene rebuild — LOC_*
 *  packets carry no plane, so other-level dynamic locs must survive the return
 *  trip (Kronos Inferno flank spawn). Called by `p_teleport` when the level
 *  moved. */
void
ToriRSServer_WorldPlayerLevelChanged(struct ToriRSServerPlayer* player);

/** A script moved the active player (`p_teleport` / `p_telejump`): their scene
 *  window follows on the spot, as `ToriRSServer_WorldTeleport`'s does, so the
 *  rest of the script and this tick's zone sends see the place they are in. */
void
ToriRSServer_WorldPlayerMoved(struct ToriRSServer* srv);

/** Queue a route to an absolute destination (ground click). Clears any prior
 *  waypoints and fills from a collision-aware BFS. */
void
ToriRSServer_WorldWalkTo(
    struct ToriRSServer* srv,
    int x,
    int z);

/** Queue a route to a target under an approach predicate (loc/npc/obj). */
void
ToriRSServer_WorldWalkToApproach(
    struct ToriRSServer* srv,
    int x,
    int z,
    struct CollisionApproach const* approach);

/**
 * One tile of an npc's walk toward (target_x, target_z). Returns 1 when it
 * moved.
 *
 * It does NOT route around anything, and that is the contract rather than a
 * shortfall. LostCity builds every `Npc` with `MoveStrategy.NAIVE`
 * (engine/src/engine/entity/Npc.ts:78) and only `MoveStrategy.SMART` reaches
 * the BFS, which no npc ever has — so an npc takes one greedy step, slides
 * along a wall when a diagonal has an open leg, and otherwise stalls. That
 * stall is what safespotting is.
 *
 * This is the reference's `pathToTarget()` + `updateMovement()` at one tile a
 * tick, and the only mover an npc has: the chase, the follow modes and the walk
 * home all go through it. It said "the npc half of `ToriRSServer_SceneRoute`" until
 * 2026-08-08, which stopped being true at e410a84c when the BFS here was
 * replaced by `ToriRSServer_SceneNaivePath`; two selftest checks went on demanding
 * the old behaviour for five days on the strength of this paragraph.
 */
int
ToriRSServer_WorldNpcWalkTo(
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z);

/**
 * `npc_routeapproach`: route the npc's WHOLE footprint (ToriRSServer_SceneRouteSized)
 * to stand beside (target_x, target_z) -- edge-on, never a corner, never on
 * it (RECT_ADJACENT, mover_size = npc->size) -- and queue the route's corners
 * as its waypoints, marked scripted, so the noMode drain walks it at the npc's
 * own move speed -- in every mode, wander included (the wander roll is held
 * off for the next npc phase on every call). Returns 1 when a route was
 * queued; 0 when the npc already stands beside the tile, cannot move
 * (nomove), or nothing reaches -- and then its waypoints are cleared: no
 * route, no move.
 */
int
ToriRSServer_WorldNpcRouteApproach(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z);

/**
 * One tile of an npc's walk toward a target under an approach predicate.
 * Used when closing on a player (size-aware).
 */
int
ToriRSServer_WorldNpcWalkToApproach(
    struct ToriRSServerNpc* npc,
    int target_x,
    int target_z,
    struct CollisionApproach const* approach);

/* ------------------------------------------------------------------ */
/* Interactions (torirs_server_world.c)                                      */
/* ------------------------------------------------------------------ */

/** Latch what the player is trying to do. The walk is the caller's; resolving
 *  it is ToriRSServer_WorldProcessInteraction's. */
void
ToriRSServer_WorldInteractionSet(
    struct ToriRSServer* srv,
    enum ToriRSServerInteractionKind kind,
    int op,
    int npc_slot,
    int target_id,
    int tile_x,
    int tile_z,
    int level,
    int size_x,
    int size_z);

/** Abandon it. Anything that means "the player changed their mind" — a ground
 *  click, a teleport, p_stopaction — must call this, or the op fires later when
 *  the player happens to wander back into range. */
void
ToriRSServer_WorldInteractionClear(struct ToriRSServer* srv);

/** 1 when this is the player walking after another one (op 3 on a player). */
int
ToriRSServer_WorldInteractionIsFollow(const struct ToriRSServerInteraction* interaction);

/** The same operation for a player that is not necessarily active_player.
 *  Death and logout cleanup walk the player pool, so routing those through the
 *  active-player-only wrapper can clear the wrong interaction. */
void
ToriRSServer_WorldInteractionClearAt(struct ToriRSServerPlayer* player);

/**
 * Shut whatever modal is up: the chatbox dialogue, the main slot and the side
 * slot, plus the script parked on the dialogue's `p_pausebutton`.
 *
 * The reference's `Player.closeModal()`. `[if_close,<iface>:0]` still gets first
 * refusal on the main slot, which is how the bank closes itself.
 */
void
ToriRSServer_WorldCloseModal(struct ToriRSServer* srv);

/** The reference's `canAccess()`: not delayed, and no modal up. What a
 *  queue, a NORMAL timer and the logout phase wait for. */
int
ToriRSServer_PlayerCanAccess(
    const struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player);

/** The reference's `Player.isValid()`: in the world, and not on its way out --
 *  a player logging out is no longer found by a hunt, chosen by an aggressive
 *  npc, or kept as anyone's interaction or combat target
 *  (Zone.getAllPlayersSafe, PathingEntity's target check, Npc's). */
int
ToriRSServer_PlayerIsValid(const struct ToriRSServerPlayer* player);

/*
 * The logout phase's clocks for this world's revision: `[logout]`
 * no_connection_ticks= and no_response_ticks= in the revision's revconfig cache
 * INI -- TORIRSSERVER_REVCONFIG names it, else revconfig/<rev>/client_revconfig_<rev>.ini
 * from the working directory. A revision with no such file or section runs
 * TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS / _NO_RESPONSE_TICKS; the environment's
 * variables of those names beat both (a test's short clock). Says on stderr which
 * it took. Needs `srv->wire`; idempotent.
 */
void
ToriRSServer_LogoutClocksLoad(struct ToriRSServer* srv);

/** `Player.closeModal(clearWeakQueue)`. The `false` form has exactly one caller
 *  in the reference and exactly one here: the automatic chat close when a parked
 *  script finishes (`Player.executeScript`), which must not discard a weak queue
 *  the finished script may have just filled. */
void
ToriRSServer_WorldCloseModalEx(
    struct ToriRSServer* srv,
    int clear_weak_queue);

/**
 * "The player changed their mind": drop the pending interaction, the combat
 * target and any open dialogue, but leave the walk queue alone.
 *
 * The reference's `Player.clearPendingAction()`, and it is called from the same
 * places — the walk request and every OP<thing><n> handler, before the new
 * interaction is latched. The walk queue is deliberately untouched because the
 * caller is usually about to install one.
 */
void
ToriRSServer_WorldClearPendingAction(struct ToriRSServer* srv);

/**
 * Resolve the pending interaction if it is already in range, else recover a
 * stalled walk.
 *
 * Packet handlers call this so a click on something adjacent acts immediately.
 * Per-tick chase lives in phase_player (try → pathToPathingTarget → move → try),
 * matching LostCity processInteraction — not a post-move-only pass.
 */
void
ToriRSServer_WorldProcessInteraction(struct ToriRSServer* srv);

/* ------------------------------------------------------------------ */
/* Scripts (torirs_server_scripts.c)                                         */
/* ------------------------------------------------------------------ */

/**
 * Load a compiled script pack.
 *
 * Returns the number of scripts, or 0 when there is no pack — which *is* an
 * error now, and says so in a banner. It used to be a supported mode on the
 * grounds that "every trigger site falls back to the C behaviour it had before
 * scripts existed"; that promise is what `enum ToriRSServerFallback` withdraws. A
 * server with no pack does not answer triggers out of C, because a whole
 * parallel implementation of the game running silently is worse than a server
 * that visibly does nothing.
 *
 * Build the pack with `make -C src torirsserver-scripts`. A fresh checkout has none:
 * the compiler's output is gitignored.
 */
int
ToriRSServer_ScriptsLoad(
    struct ToriRSServer* srv,
    const char* dir);

void
ToriRSServer_ScriptsFree(struct ToriRSServer* srv);

/**
 * List every opcode the loaded content uses that nothing implements, and return
 * how many there are.
 *
 * Runs at load, which is the point: the VM's own complaint arrives only when a
 * player triggers the offending script, and content behind a quest step may
 * never be reached at all. This turns "155 of 396 opcodes are implemented" into
 * "this tree needs these eleven, and here is the first script wanting each" —
 * which is the work queue for moving the remaining C behaviour into content.
 */
int
ToriRSServer_ScriptsReportGaps(struct ToriRSServer* srv);

/**
 * Check every `settimer`/`queue`/`walktrigger` argument in the pack against the
 * script it points at, and report the ones that point at the wrong kind.
 *
 * The compiler resolves those arguments from a *name*, and the script namespace
 * is not the only one that name could belong to — `settimer(poison, 30)` found
 * obj 273 and armed a timer on `[label,woman_im_looking_for_a_lady]`, which then
 * opened a quest's dialogue box on a player nowhere near it. `ssc_compile.c`'s
 * `arg_is_script_name` is the fix and `script_kind_allowed` is the runtime
 * guard; this is the *static* one, and it is the only one of the three that
 * catches a site nobody happens to trigger. Nine of the twenty-three sites at
 * the time of the fix were quest-completion queues that fire once per account.
 *
 * Only fully-constant argument lists can be read (see the definition); the
 * skipped count is printed under `TORIRSSERVER_VERBOSE` so the hole is visible.
 *
 * Returns the number of mismatches; the selftest pins it at 0.
 */
int
ToriRSServer_ScriptsReportScriptIdArgs(struct ToriRSServer* srv);

/**
 * What a trigger dispatch did — three answers where there used to be two.
 *
 * `0` and `1` keep their meanings, so `if( run_trigger(...) )` still reads
 * "content claimed it". What is new is the third: a script that *aborted* no
 * longer answers 0. It used to, and that made a content bug indistinguishable
 * from "content binds nothing here" — the two cases whose difference is the
 * entire point of inverting the fallback. One is a gap the engine may stand in
 * for; the other is a defect the engine must not paper over.
 */
enum ToriRSServerTriggerResult
{
    /** Nothing bound at any rung — type, category, or the `_` wildcard. */
    TORIRSSERVER_TRIGGER_NONE = 0,
    /** A script ran, and either finished or parked. */
    TORIRSSERVER_TRIGGER_RAN = 1,
    /** A script was bound and did not complete: it aborted, declared arguments
     *  a trigger cannot supply, or had nowhere to park. */
    TORIRSSERVER_TRIGGER_FAILED = 2
};

/**
 * The engine behaviours that still answer a trigger nothing is bound to.
 *
 * Every one is C standing in for something LostCity states in content, and every
 * one is here only because the ServerScript surface cannot yet say it — the
 * ~3,200 lines `osrs230_mockserver.md` §6.1 step 5 calls blocked. They are
 * *enumerated* rather than written inline at their call sites so that the set is
 * countable: `ToriRSServer_ScriptsReportFallbacks` names them at boot, and the
 * selftest pins how many there are. One added quietly is the failure this enum
 * exists to prevent, in the same spirit as the ten named hooks in
 * `torirs_server_scripts.c` (PORTING_GUIDE §2.4 item 5).
 *
 * Adding to this list is not a design choice available to a content port. The
 * order is: widen the opcode surface until a script can say it, move it, delete
 * the entry.
 *
 * **A row's `blocked_on` is as much of the row as its name is, and it decays.**
 * The rows are only useful if somebody reading the boot log can tell what is
 * left; a reason that expired reads exactly like one that has not, so it is
 * worse than an empty one. This happened: `[ai_queue3]` printed "drop tables
 * need npc categories" at every boot for two stages after categories, the
 * category rung and 69 drop-table files had all landed. Two rules came out of
 * it, and both are enforced rather than advised:
 *
 * - Each string cites something **checkable in one command** — a symbol as its
 *   header spells it, a `file:line`, a `wc -l`, a reference path. Where the
 *   blocker is partly cleared the string says which part, because "NOT the
 *   loc_* family, both landed" is the sentence that stops the next reader
 *   re-deriving it.
 * - The opcode-shaped half of each blocker is **machine-checked**:
 *   `ToriRSServer_ScriptsStaleBlockers` fails the moment a cited opcode is
 *   implemented. Before touching a row, re-check its blocker against the tree;
 *   assume nothing in it is still true.
 */
enum ToriRSServerFallback
{
    /** `[opnpc<n>]` → "Attack" engages combat, anything else greets
     *  (`interaction_engine_npc`; the greeting itself is content already). */
    TORIRSSERVER_FALLBACK_OPNPC = 0,
    /** `[inv_button<n>]` on a bank component → the bank's own router, reached
     *  through the quantity ladder `ToriRSServer_BankQuantityForOp`. */
    TORIRSSERVER_FALLBACK_INV_BUTTON,
    /** `[if_button]` → the bank's settings/deposit router,
     *  `ToriRSServer_BankHandleButton`. */
    TORIRSSERVER_FALLBACK_IF_BUTTON,
    /*
     * `[if_close]` is deliberately not here. It was, in the sense that the
     * engine's unmount ran only when no script was bound — and that is not what
     * the trigger means. `Player.closeModal` runs the close script *and then*
     * unmounts unconditionally; an interface the player closed closes. See
     * `ToriRSServer_WorldCloseModal`.
     */
    /*
     * `[ai_queue3]` was here — "the npc's `death_drop` param", what an npc with
     * no bound drop table left behind. It is the first row this list has lost.
     *
     * Worth reading beside the `[if_close]` note above, because they are
     * different failures. That one was never a fallback. This one was a real
     * one whose *blocker* (npc categories) had been cleared two stages before
     * the row went, while `k_engine_fallbacks[]` still printed "drop tables
     * need npc categories" at every boot — which is the failure mode the
     * `blocked_on` text exists to make visible and did not, because a
     * stale-but-plausible reason reads exactly like a live one.
     *
     * The behaviour is `[ai_queue3,_]` in skill_combat/npc_combat.rs2, which is
     * where the reference puts it; the selftest section "the death drop is
     * content's" is what proves it moved rather than vanished.
     */
    /*
     * `[oploc<n>]` was here — doors, bank booths, stairs and ladders,
     * `interaction_engine_loc` (84 lines) plus `climb` (34). Second row lost,
     * 2026-08-02, and the one that took the most to lose: a `SSVM_ENT_LOC`
     * binding, a loc category rung, four opcodes and two content generators
     * across three stages. `torirs_server_world.c` says what each half became.
     *
     * The thing worth carrying forward is that its *last* blocker was not any of
     * those. Doors and ladders had been content and unreachable in C for a day
     * while the row stood, because 77 of the 78 loc records whose cache menu
     * says "Bank" had nothing bound to them and the C reached all 78 for free.
     * A row can be one unglamorous list away from going.
     */
    TORIRSSERVER_FALLBACK_COUNT
};

/**
 * Run the script bound to a trigger, resolving it the way the reference does.
 *
 * `ScriptProvider.getByTrigger`: the exact `type`, then the `category`, then the
 * bare `_` wildcard, and nothing after that. Pass -1 for a subject that does not
 * apply. Returns an `enum ToriRSServerTriggerResult`.
 *
 * `npc_slot` is the npc the trigger is about, or -1. It becomes the script's
 * active npc, which is what `npc_say` and friends operate on.
 *
 * A miss reports itself under `TORIRSSERVER_VERBOSE`, in the reference's own words
 * (`no trigger for [opnpc2,goblin]`), because a trigger that does nothing is now
 * the *designed* outcome and is otherwise indistinguishable from a dropped
 * packet.
 */
int
ToriRSServer_ScriptsRunTrigger(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int npc_slot);

/** Trigger dispatch about another player (`[opplayeru,<obj>]`): `player_slot`
 *  is bound as the script's secondary player, the dotted-command target. */
int
ToriRSServer_ScriptsRunPlayerTrigger(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int player_slot);

/** Trigger dispatch that also states the script's `last_int`. The npc queue is
 *  the only caller: `npc_queue(<n>, $arg, $delay)` carries a value and a queued
 *  npc script has no player whose `last_int` could stand in for it, so without
 *  this every `[ai_queue<n>]` in the tree read 0. Reference: `Npc.ts`
 *  `state.lastInt = request.lastInt`. */
int
ToriRSServer_ScriptsRunTriggerLastint(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int npc_slot,
    int32_t last_int);

/** The npc queue's dispatch: `ToriRSServer_ScriptsRunTriggerLastint`, stating
 *  whether the player bound for it dealt the entry's hit (`hero_deals`). */
int
ToriRSServer_ScriptsRunNpcQueue(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int npc_slot,
    int32_t last_int,
    int hero_deals);

/** Trigger dispatch that also arms a SECONDARY active npc — the thing the
 *  subject npc is acting on. `[ai_opnpc<n>,<attacker>]` is the only caller:
 *  npc-versus-npc combat is the one engine event whose script needs to name two
 *  npcs, and `.npc_` is how a script addresses the second one. */
int
ToriRSServer_ScriptsRunTriggerNpc2(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int npc_slot,
    int npc2_slot);

/** Trigger dispatch with string arguments (friend login/logout display name). */
int
ToriRSServer_ScriptsRunTriggerSv(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int npc_slot,
    const char* const* strv,
    int strc);

/**
 * The same, for a trigger whose subject is a **loc**: the scene slot becomes the
 * script's active loc.
 *
 * A sibling rather than a sixth parameter on the call above, and the reason is
 * merge cost rather than taste — `ToriRSServer_ScriptsRunTrigger` has nineteen call
 * sites and exactly two of them are about a loc.
 *
 * Why it exists at all: `SSVM_ENT_LOC` had three writers in the whole tree before
 * 2026-08-02, all of them inside the VM (`loc_find`, `loc_add`, the iterator), so
 * every `[oploc<n>]`/`[aploc<n>]` script started with no active loc and the first
 * `loc_coord`/`loc_param`/`loc_change` in it aborted. `handle_oploc` had computed
 * the slot and thrown it away since the day it was written. That — not the
 * `loc_*` opcode family, which landed long ago — is what the `oploc` fallback row
 * was waiting on.
 *
 * -1 for "no loc", and a slot whose scene entry is gone is treated as -1 rather
 * than as an error: the interaction resolves a tick or more after the click, and
 * a loc another player already changed is an ordinary race, not a bug.
 */
int
ToriRSServer_ScriptsRunTriggerOnLoc(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int loc_slot);

/**
 * Unpark and free one script state, wherever it is parked.
 *
 * The logout path's only caller: a `[logout]` script that suspends has parked
 * itself on a player whose slot is about to be reused, and the reference's
 * answer (defer the logout until `canAccess()`) is not available to a socket
 * that has already closed.
 */
void
ToriRSServer_ScriptsReleaseState(
    struct ToriRSServer* srv,
    struct SSVM_State* state);

/** End a suspended state from outside it: every seat that holds it (a
 *  player's, an npc's, the world queue) lets go, then it is released. Not for
 *  a state that is running now. */
void
ToriRSServer_ScriptsDiscardState(
    struct ToriRSServer* srv,
    struct SSVM_State* state);

/**
 * Npc `slot` has just been freed (ToriRSServer_WorldNpcFree): its own parked
 * script is released with it, and a script the debugger holds on it is
 * marked "subject removed" (ToriRSServer_ScriptsSubjectRemoved). Any other
 * state that names the npc finds nothing there when it next runs.
 */
void
ToriRSServer_ScriptsNpcFreed(
    struct ToriRSServer* srv,
    int slot);

/** How many states pin the retired script table `index` (0 ..
 *  ToriRSServer_ScriptsRetiredCount - 1): parked, queued or held states
 *  that started under it or still run its code. For the Live panel and the
 *  Debug Console; scans every seat, so ask on demand, not per tick. */
int
ToriRSServer_ScriptsRetiredPins(
    const struct ToriRSServer* srv,
    int index);

/** How many states pin the script table whose scripts start at `base` (the
 *  running one or a retired one): 0 when none does, or when this world holds
 *  no such table any more. The one answer to "does this table still have
 *  states", for the debugger's per-table breakpoint sets. */
int
ToriRSServer_ScriptsTablePins(
    const struct ToriRSServer* srv,
    const struct SSVM_Script* base);

/**
 * Run a script by id on the active player. The walktrigger's firing path; see
 * the definition for why it is not a general script-call hook.
 */
void
ToriRSServer_ScriptsRunScriptId(struct ToriRSServer* srv, int script_id);

/**
 * One rung, no chain — `ScriptProvider.getByTriggerSpecific`.
 *
 * `type` if it is not -1, else `category` if it is not -1, else the global form.
 * The reference uses this where a wildcard would be actively wrong: `[login,_]`
 * is global by construction, and an `[if_button,_]` that swallowed every click
 * on every interface is not a fallback anyone wants.
 */
int
ToriRSServer_ScriptsRunTriggerSpecific(
    struct ToriRSServer* srv,
    int trigger,
    int type,
    int category,
    int npc_slot);

/**
 * A targeted cast's trigger — the `t` family, keyed by the SPELL's component
 * uid rather than by what it was aimed at.
 *
 * By key then by name, because a spell's uid is above `ssc_compile.c`'s
 * `1 << 21` ceiling and every spell trigger in the tree therefore compiled
 * name-addressed. See the definition.
 *
 * `loc_slot` is the loc the cast was aimed at, or -1. Being keyed by the spell
 * says which script runs; the target still has to be the script's active entity,
 * or `[aploct,<spell>]` cannot say anything about the loc it was aimed at. The
 * ground obj rides in on `srv->pending_active_obj`, the same one-shot the
 * `[opobj<n>]` arm uses.
 */
int
ToriRSServer_ScriptsRunSpellTrigger(
    struct ToriRSServer* srv,
    int trigger,
    int spell_component,
    int npc_slot,
    int player_slot,
    int loc_slot);

/**
 * May this call site run its engine fallback for `result`?
 *
 * 1 only when `result` is `TORIRSSERVER_TRIGGER_NONE` *and* a script pack is loaded.
 * Both halves are the inversion:
 *
 * - A `TORIRSSERVER_TRIGGER_FAILED` is not a gap in content, it is a bug in content.
 *   Running the C body would hide it behind a plausible-looking game.
 * - With no pack at all, nothing is a gap because everything is. A server that
 *   answered every trigger out of C would be a second implementation of the
 *   game, silently different from the one the content tree describes, and the
 *   only way to notice would be to find a behaviour that disagreed. It says so
 *   at boot and then does nothing.
 *
 * Reports which fallback ran, and why one did not, under `TORIRSSERVER_VERBOSE`.
 */
int
ToriRSServer_ScriptsFallback(
    struct ToriRSServer* srv,
    enum ToriRSServerFallback which,
    int result);

/** Name every live engine fallback and what it is blocked on. Returns the
 *  count, which is `TORIRSSERVER_FALLBACK_COUNT` and shrinks as content grows.
 *  Also runs `ToriRSServer_ScriptsStaleBlockers` and prints any hit. */
int
ToriRSServer_ScriptsReportFallbacks(struct ToriRSServer* srv);

/**
 * How many fallback rows name an opcode that is implemented now — 0, always.
 *
 * The list's failure mode is not a wrong row, it is a row that *stops* being
 * right without changing. `[ai_queue3]` printed "drop tables need npc
 * categories" at every boot for two stages after categories landed; a stale
 * reason and a live one are indistinguishable by reading, which is the entire
 * problem. So each row's blocker names its opcodes in a form the machine can
 * check, and this is the check: an opcode a row is waiting for, that has
 * arrived, means the row can go or its reason has to be rewritten.
 *
 * It only catches opcode-shaped blockers, which is most of them but not all —
 * `opnpc` waits on a volume of C and `if_button` on two component lists that
 * disagree. Those are cited in the text with the command that settles them.
 */
int
ToriRSServer_ScriptsStaleBlockers(void);

/**
 * The cache menu verb this engine answers itself for `[<trigger>,<subject>]`,
 * or NULL if it answers none.
 *
 * The inverse question to `ToriRSServer_ScriptsFallback`'s. That one asks "did
 * content claim this at runtime"; this asks, of a binding, "was there an engine
 * behaviour here to claim" — which is answerable at load, before any player has
 * clicked anything. `subject` is an exact type id; a category or wildcard
 * binding names no record and gets NULL.
 */
const char*
ToriRSServer_WorldEngineClaimedVerb(
    int trigger,
    int32_t subject);

/** Name every trigger content binds over a verb the engine answers itself and
 *  does not re-issue. Returns the count; 0 is the state to keep. Triage §7.7. */
int
ToriRSServer_ScriptsReportShadowedOps(struct ToriRSServer* srv);

/**
 * Dispatch a click on component `uid`, op `op_num`, to its `[if_button*]` script.
 *
 * Four lookups, in order: `[if_button<n>,<uid>]` by key, `[if_button<n>,<name>]`
 * by name, then the same two for the unnumbered `[if_button,...]`.
 *
 * Both spellings, because a rev-230 component uid is `(interface << 16) | child`
 * and the compiled trigger key has 21 bits for its subject — enough for
 * interface 12's bank panel, not for interface 160's orbs. Those scripts compile
 * name-addressed (see ssc_compile.c), so the engine asks by key first and by name
 * second. The name comes from the same component pack the compiler read, so the
 * two cannot drift.
 *
 * Numbered first, because a rev-230 component carries up to ten ops and the
 * packet says which one was clicked: `stats:attack` has "Toggle Attack XP" on op
 * 1 and "View Attack guide" on op 2, and there is no way to distinguish them
 * from `[if_button,stats:attack]`. `op_num` outside 1..10 skips that rung.
 *
 * Every key lookup is `getByTriggerSpecific`, matching `IfButtonHandler`: an
 * interface button has no category and must not fall through to a wildcard.
 */
int
ToriRSServer_ScriptsRunIfButton(
    struct ToriRSServer* srv,
    int uid,
    int op_num);

/**
 * Dispatch a coordinate-subject trigger — the `zone`/`mapzone` family — by name.
 *
 * These four are the only triggers whose subject is a *place*, and a place is
 * not a type id: the reference formats `[zone,<level>_<mx>_<mz>_<lx>_<lz>]` and
 * `[mapzone,0_<mx>_<mz>]` and asks `ScriptProvider.getByName`
 * (`NetworkPlayer.updateMap` → `Player.ts`). `ToriRSServer_ScriptsRunTrigger`
 * takes an integer subject and cannot express that, which is the whole reason
 * this exists — the same reason `ToriRSServer_ScriptsRunIfButton` has a
 * name-addressed rung.
 *
 * It differs from that one in taking *no* keyed rung, and that is a correctness
 * requirement rather than an optimisation: a 5-part coord packs to a subject far
 * past the compiled key's 21 bits. Measured over the reference's 427 of them, 78
 * compile to a negative key (which `ssvm_provider.c` deliberately keeps out of
 * the index) and 349 to a wrapped one no runtime lookup could reproduce. Name is
 * the only address these have, and `ssc_compile.c` writes -1 for a coord subject
 * so that is true by construction.
 *
 * Components, not a packed coord, because the two granularities disagree about
 * level: `mapzone` packs it as a literal 0 (`CoordGrid.packCoord(0, …)`), so a
 * climb inside one map square does not re-fire it. Passing one packed number
 * would make the two indistinguishable here.
 *
 * A miss is **silent**. Every tile in the world is a miss for at least three of
 * the four, which is the `[ai_spawn]`-across-2,197-npcs argument
 * (osrs230_mockserver.md §3.18) — so this does not borrow
 * `trigger_is_player_initiated`'s report.
 */
int
ToriRSServer_ScriptsRunTriggerAt(
    struct ToriRSServer* srv,
    int trigger,
    int level,
    int x,
    int z);

/**
 * The same lookup, but *enqueued* on the engine queue rather than run.
 *
 * This is what the tick uses, and `run_trigger_at` above is what the selftest
 * uses. The split is the reference's: `triggerZone` and its three siblings all
 * end in `enqueueScript(trigger, PlayerQueueType.ENGINE)`, never a direct call.
 *
 * Two reasons it has to be a queue, both of which a direct call gets wrong in a
 * way that looks like a content bug:
 *
 *  - detection happens in phase 10, after PLAYER_INFO has been encoded, so a
 *    zone script that teleports would move a player the client has already been
 *    told is somewhere else. The drain is phase 5 of the following tick.
 *  - `run_or_park` allows one parked script per player, so a zone crossed
 *    mid-dialogue would have its script *refused* with a message rather than
 *    held. The engine queue's `canAccess()` gate holds it instead.
 *
 * Returns TORIRSSERVER_TRIGGER_RAN when a script was found and queued (it has not
 * run yet), TORIRSSERVER_TRIGGER_NONE when nothing is bound — the same silent miss.
 */
int
ToriRSServer_ScriptsQueueTriggerAt(
    struct ToriRSServer* srv,
    int trigger,
    int level,
    int x,
    int z);

/**
 * The engine mounted `group` on the player by itself, outside any script's
 * `if_open*` command (the gameframe build, a layout switch, `::bank`). Content
 * hears it on the player's next engine-queue drain as
 * `[proc,if_opened](group)`, where its arming lives. Once per interface per
 * drain: a remount before the drain is the same news.
 */
void
ToriRSServer_ScriptsEngineMounted(
    struct ToriRSServerPlayer* player,
    int group);

/**
 * Queue a script by name (`[proc,player_damage_landed]`) on a player's engine
 * queue, with its arguments: it runs on the player's own turn, as a script of
 * its own the debugger can hold. The engine's way to hand content something
 * that happened outside any script -- a hit the script debugger held back and
 * has now delivered. TORIRSSERVER_TRIGGER_NONE when the tree has no such
 * script.
 */
int
ToriRSServer_ScriptsQueueEngineProc(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* name,
    const int32_t* args,
    int argc);

/**
 * Queue `[trigger,<type>]` (or its category / wildcard binding) on `player`'s
 * engine queue, with `last_int` for the script to read: the reference's
 * `enqueueScript(script, PlayerQueueType.ENGINE)`. This is how the engine
 * reports something that happened to a player while some other script was
 * running -- `stat_advance` raising a level -- without running a script inside
 * that script's command: it runs on the player's own turn, at the engine-queue
 * drain, as a script of its own that the debugger can hold.
 *
 * Returns TORIRSSERVER_TRIGGER_RAN when queued, TORIRSSERVER_TRIGGER_NONE when
 * nothing is bound or the queue is full.
 */
int
ToriRSServer_ScriptsQueueEngineTrigger(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int trigger,
    int type,
    int32_t last_int);

/**
 * Dispatch "use item A on item B" — `[opheldu,…]` — over its four lookup rungs.
 *
 * The one member of the use-on family that is not an interaction: there is
 * nothing to walk to, so `OpHeldUHandler` resolves and runs it in the packet
 * handler. It is also the only trigger in the engine whose lookup **mutates the
 * player while it searches**, which is why it cannot be expressed as a call to
 * `ToriRSServer_ScriptsRunTrigger` (that resolves one `(type, category)` pair).
 *
 * The rungs, in the reference's order, none of them chaining to `_`:
 *
 *   1. `(OPHELDU, b.id, -1)`        — the item that was *clicked*
 *   2. `(OPHELDU, a.id, -1)`        — the item that was *dragged*, then SWAP
 *   3. `(OPHELDU, -1, b.category)`
 *   4. `(OPHELDU, -1, a.category)`  — then SWAP again
 *
 * **The swap is the contract, not an implementation detail.** It exchanges
 * `last_item`↔`last_useitem` and `last_slot`↔`last_useslot`, so that a script
 * bound to one of the two items always finds *itself* in `last_item` and the
 * other item in `last_useitem` — whichever order the player clicked them in.
 * Content relies on it: the reference's `[opheldu,ball_of_wool]` and
 * `[opheldu,unstrung_sapphire_amulet]` are both written reading `last_useitem`,
 * and only one of them can be the clicked item on any given click.
 *
 * **Rung 2's swap is outside its null check, and that is deliberate.** After a
 * failed rung 2 the state is left swapped, so a rung-3 (clicked item's
 * *category*) hit runs with `last_item` naming the *other* item — an inversion
 * relative to rungs 1 and 2. It is the reference's behaviour, 53 category
 * bindings in the reference tree observe it, and content is written against what
 * it observes. Ported deliberately; the selftest pins it so that "fixing" it
 * goes red.
 *
 * Categories are passed in rather than looked up here for the same reason the
 * rest of the dispatch takes them: the obj record lives on the world side.
 * Pass -1 for an obj with no category. Returns `enum ToriRSServerTriggerResult`; a
 * miss is the caller's to answer, and the answer is content's
 * `[proc,nothing_interesting_message]` — never an engine fallback, because
 * there is no engine use-on behaviour for one to fall back to.
 */
int
ToriRSServer_ScriptsRunOpheldu(
    struct ToriRSServer* srv,
    int obj_type,
    int obj_category,
    int use_obj_type,
    int use_obj_category);

/**
 * Run a `::command` as `[debugproc,<name>]`, with the words after it as its
 * declared arguments. Returns `enum ToriRSServerTriggerResult`: NONE when there is
 * no matching debugproc, RAN when it completed or parked, and FAILED when a
 * matching debugproc aborted.  Keeping FAILED distinct prevents a broken
 * command from falling through as though it never existed.
 *
 * The reference's own arrangement — see ClientCheatHandler — and the reason a
 * cheat need not be an engine change. `::pray 18` reaches Protect from Melee
 * through the same `~prayer_toggle` the button does.
 */
int
ToriRSServer_ScriptsRunDebugproc(
    struct ToriRSServer* srv,
    const char* line);

/*
 * quest-driver: t.cheat, in-process. Owner: core-scheduler.
 *
 * The same call handle_cheat already makes, with the verdict RETURNED instead
 * of being reported to stderr and thrown away. No packet, no socket: the
 * caller already holds the embedded struct ToriRSServer*, exactly as a real
 * cheat packet's handler does.
 */
int
ToriRSServer_RunDebugprocForTest(
    struct ToriRSServer* srv,
    const char* line);

/*
 * The C diagnostic ladder `handle_cheat` falls through to once content has
 * declined a line, with a verdict instead of `void`.
 *
 * RAN when a branch was taken, FAILED when a branch understood the command and
 * refused it (`::setvar` naming nothing, `::kill` finding nothing), NONE when
 * nothing matched -- and NONE is the caller's cue to say "Unknown command",
 * because a packet says that to a player and a test records it as `no_row`.
 * `text` has already had the client's "::" and the server's "~" removed.
 */
enum ToriRSServerTriggerResult
ToriRSServer_RunCheatLadder(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const char* text);

/*
 * This world's wall clock: CLOCK_REALTIME in milliseconds since the Unix
 * epoch -- or, in a seeded run (`npc_run_seed`) or a world whose date is its
 * ticks (`date_from_ticks`), 2026-01-01T00:00Z plus 600 ms a tick -- plus the
 * minutes `::clockskip` has advanced it (`srv->clock_skip_minutes`). Every wall-clock read content can see
 * (`date_minutes`, `date_runeday`) goes through here, so one skip moves all
 * of them together and none can disagree with another.
 */
long long
ToriRSServer_WorldRealtimeMs(const struct ToriRSServer* srv);

/* `::clockskip` bounds: one call moves at most a week, and the world never
 * runs more than a year ahead -- far below the point `date_minutes` (an int
 * of minutes since 1970, ~29.8 million in 2026) could wrap. */
#define TORIRSSERVER_CLOCK_SKIP_STEP_MAX (7 * 24 * 60)
#define TORIRSSERVER_CLOCK_SKIP_TOTAL_MAX (366 * 24 * 60)

/*
 * quest-driver: what `t.cheat` actually dispatches. Owner: core-scheduler.
 *
 * `handle_cheat`'s WHOLE job minus the packet: content's `[debugproc]` first,
 * then the ladder above. `ToriRSServer_RunDebugprocForTest` is only the first
 * half, and a test wired to it alone got `no_row` from `::give`, `::setlevel`,
 * `::spawn` and every other engine cheat -- a setup line that silently did
 * nothing (docs/QUEST_SERVER_CHEATS.md B). Same verdict vocabulary as above.
 */
enum ToriRSServerTriggerResult
ToriRSServer_RunCheatForTest(
    struct ToriRSServer* srv,
    const char* line);

/*
 * Has `::passive` been used on this npc TYPE? — the whole of what the two
 * combat decision points ask (`srv->passive_npc_types`, above).
 *
 * A predicate over a type number, so an unknown or negative type answers 0
 * rather than asserting: `npc->type` is what every caller has in hand and the
 * question "is type -1 passive" has an answer. The common case costs one
 * compare — a session that never ran the cheat has `passive_npc_type_count`
 * 0 — which is what lets this sit in the per-tick aggression sweep.
 */
int
ToriRSServer_WorldNpcTypeIsPassive(
    const struct ToriRSServer* srv,
    int npc_type);

/** Resume anything parked whose wait is over. Called by tick phases 1, 4 and 5. */
void
ToriRSServer_ScriptsResumeWorld(struct ToriRSServer* srv);
void
ToriRSServer_ScriptsResumeNpc(
    struct ToriRSServer* srv,
    int slot);
void
ToriRSServer_ScriptsResumePlayer(struct ToriRSServer* srv);

/**
 * Run due queue entries and tick the timers, on `srv->active_player`.
 *
 * Phase 5's own order, which is the reference's (`World.processPlayers`):
 * resume, queues (strong-close, normal, weak), then timers (normal, then soft).
 *
 * Both are gated on the reference's `canAccess()` — see `player_can_access`.
 * That gate is the difference between a queued script and an immediate one, and
 * without it a `[queue]` armed by a dialogue ran *through* the dialogue.
 */
void
ToriRSServer_ScriptsProcessQueues(struct ToriRSServer* srv);
void
ToriRSServer_ScriptsProcessTimers(struct ToriRSServer* srv);
/**
 * Fire the player's armed walktrigger if any (LostCity `processWalktrigger`).
 * Called by advance_player immediately before each planned tile; the candidate
 * is exposed as WALKSTEP_COORD for that call and cleared afterwards.
 */
void
ToriRSServer_ScriptsProcessWalktrigger(struct ToriRSServer* srv);
/**
 * Drain the engine queue — the zone family — on `srv->active_player`.
 *
 * Runs *after* the timers, which is where `World.processPlayers` calls
 * `processEngineQueue()`. Entries carry delay 0, so an entry queued by phase 10
 * of tick N runs in phase 5 of tick N+1 unless the player is busy, in which case
 * it waits rather than being dropped.
 */
void
ToriRSServer_ScriptsProcessEngineQueue(struct ToriRSServer* srv);

/** Discard every WEAK queue entry. Called by `ToriRSServer_WorldCloseModal`, which
 *  is the only thing that clears them (`Player.closeModal`). */
void
ToriRSServer_ScriptsClearWeakQueue(struct ToriRSServerPlayer* player);

/**
 * Release a p_pausebutton wait.
 *
 * Returns 1 when the click matched a registered resume button and the script
 * continued, 0 otherwise — an unmatched click must leave the script parked.
 */
int
ToriRSServer_ScriptsResumeButton(
    struct ToriRSServer* srv,
    int component_uid);

/**
 * Release a p_countdialog wait with the number the client sent.
 *
 * Separate from ToriRSServer_ScriptsResumeButton: the two waits are released by
 * different packets and neither may release the other — a click arriving while
 * a count dialog is up must leave the script parked.
 */
int
ToriRSServer_ScriptsResumeCountdialog(
    struct ToriRSServer* srv,
    int32_t value);

/** Release a p_namedialog wait with the decoded, non-NUL reply bytes. */
int
ToriRSServer_ScriptsResumeNamedialog(
    struct ToriRSServer* srv,
    const uint8_t* text,
    int len);

/**
 * End a script parked on a dialogue, because the interface it is blocked on is
 * being taken away. Returns 1 when one was actually discarded.
 *
 * Only a `p_pausebutton`, `p_countdialog`, or `p_namedialog` wait: these are
 * the waits whose
 * only way forward is a click on an interface that is about to stop existing,
 * so leaving them parked would wedge the player's single script slot until
 * logout. A `p_delay` wait survives — its clock is still running, and the
 * reference draws the line in the same place (`Player.closeModal()`).
 *
 * The execution test is also what makes this safe to call from a host command:
 * a script that is *running* reads SSVM_RUNNING, never one of these two, so it
 * can never free the state under its own feet.
 */
int
ToriRSServer_ScriptsCloseDialogue(struct ToriRSServer* srv);

/** Start a script by id on behalf of the player. For the selftest and for
 *  anything the engine reaches by id rather than by trigger. Returns 1 when a
 *  script ran or parked. */
int
ToriRSServer_ScriptsRunScript(
    struct ToriRSServer* srv,
    int script_id);

/** Run a named content proc immediately with int arguments (`name` includes the
 *  brackets, e.g. "[proc,give_combat_experience]"). The seam for keeping policy
 *  the reference expresses as a proc in content instead of as a C switch.
 *  Returns 1 when the proc ran; 0 for a missing script or an arity mismatch. */
int
ToriRSServer_ScriptsRunProc(
    struct ToriRSServer* srv,
    const char* name,
    const int32_t* args,
    int argc);

/** Offer every drop recorded during the death script that just returned to
 *  `[proc,collection_drop](obj, count)`, once per credited player who can see
 *  it, then empty the list. Called where kill credit is disarmed, while
 *  `loot_credit_players` still names the killers and `loot_credit_armed` is
 *  already 0. See `ToriRSServer.loot_credit_drops`. */
void
ToriRSServer_ScriptsFlushLootCredit(struct ToriRSServer* srv);

/** Run a named proc with an npc made active, so `npc_stat`/`npc_param`/
 *  `npc_damage` inside it resolve to that npc. The combat swing needs it. */
int
ToriRSServer_ScriptsRunProcOnNpc(
    struct ToriRSServer* srv,
    const char* name,
    int npc_slot);

/** Named NPC-context proc with integer arguments, for deterministic encounter
 * branches whose public trigger normally supplies the values indirectly. */
int
ToriRSServer_ScriptsRunProcArgsOnNpc(
    struct ToriRSServer* srv,
    const char* name,
    int npc_slot,
    const int32_t* args,
    int argc);

/** Value-returning counterpart for rules that need both the active player and
 * an active NPC (target-selection/caps in focused encounter tests). */
int
ToriRSServer_ScriptsRunProcIntOnNpc(
    struct ToriRSServer* srv,
    const char* name,
    int npc_slot,
    const int32_t* args,
    int argc,
    int32_t* out);

/** Say a content-owned message: runs `[proc,<name>]`, optionally with one
 *  string argument (an obj or skill name the engine had to look up). Silent
 *  when content does not define it — never a C fallback, which is how two
 *  copies of a sentence come to disagree. */
void
ToriRSServer_Say(
    struct ToriRSServer* srv,
    const char* name,
    const char* arg);

/** As above, with string arguments too — for a message content should word but
 *  only the engine knows a name for. `strv` entries are copied by the VM's
 *  string pool, so a caller may pass a stack buffer. */
int
ToriRSServer_ScriptsRunProcSv(
    struct ToriRSServer* srv,
    const char* name,
    const int32_t* args,
    int argc,
    const char* const* strv,
    int strc);

/** Value-returning, with string arguments. */
int
ToriRSServer_ScriptsRunProcIntSv(
    struct ToriRSServer* srv,
    const char* name,
    const int32_t* args,
    int argc,
    const char* const* strv,
    int strc,
    int32_t* out);

/** Run a named content proc and read one int back off its stack. For rules the
 *  reference states as a value-returning `[proc,...]` — a priority chain, a
 *  table lookup — which cannot be a single param read. Returns 1 and writes
 *  *out when the proc answered; 0 for a missing script, a bad arity, an abort
 *  or a suspend, in which case the caller keeps its own default. */
int
ToriRSServer_ScriptsRunProcInt(
    struct ToriRSServer* srv,
    const char* name,
    const int32_t* args,
    int argc,
    int32_t* out);

/** Queue a named script (`name` includes the brackets, e.g.
 *  "[queue,playerhit_n_retaliate]") on the player, `delay` ticks out, carrying
 *  one int argument. Lets the engine start an exchange content finishes.
 *  Returns 1 when queued; 0 for a missing script or a full queue. */
int
ToriRSServer_ScriptsQueueNamed(
    struct ToriRSServer* srv,
    const char* name,
    int delay,
    int32_t arg);

/* ------------------------------------------------------------------ */
/* Script primitives (torirs_server_scripts.c)                               */
/* ------------------------------------------------------------------ */

/*
 * Run a resolved Script* — the building block for `run_proc*`, `queue_named`,
 * and trigger dispatch. A NULL script is a no-op returning 0.
 */
int
ToriRSServer_ScriptsRunHook(
    struct ToriRSServer* srv,
    const struct SSVM_Script* script,
    const int32_t* args,
    int argc);

int
ToriRSServer_ScriptsRunHookSv(
    struct ToriRSServer* srv,
    const struct SSVM_Script* script,
    const int32_t* args,
    int argc,
    const char* const* strv,
    int strc);

int
ToriRSServer_ScriptsRunHookInt(
    struct ToriRSServer* srv,
    const struct SSVM_Script* script,
    const int32_t* args,
    int argc,
    int32_t* out);

int
ToriRSServer_ScriptsRunHookIntSv(
    struct ToriRSServer* srv,
    const struct SSVM_Script* script,
    const int32_t* args,
    int argc,
    const char* const* strv,
    int strc,
    int32_t* out);

int
ToriRSServer_ScriptsRunHookOnNpc(
    struct ToriRSServer* srv,
    const struct SSVM_Script* script,
    int npc_slot);

int
ToriRSServer_ScriptsQueueHook(
    struct ToriRSServer* srv,
    const struct SSVM_Script* script,
    int delay,
    int32_t arg);

/** The host command seam: every opcode the VM does not implement itself. */
int
ToriRSServer_ScriptCommand(
    struct SSVM_State* state,
    int opcode,
    int dot);

/*
 * The active-loc handle, both kinds (torirs_server_scripts.c).
 *
 * Positive is `scene slot + 1`; negative names a ZoneMap record by key, which
 * is how a script addresses a loc the scene window does not cover — the
 * reference's `World.getLoc` reaches every zone and content leans on that.
 * `ToriRSServer_ScriptLocResolve` decodes either, re-validating against the live
 * scene / ZoneMap, and returns NULL when the loc is gone. A zone-backed result
 * is a borrowed view valid until the next resolve; consumers copy what they
 * need, and mutations re-key on coordinates anyway.
 */
struct ToriRSServerSceneLoc*
ToriRSServer_ScriptLocResolve(
    struct ToriRSServer* srv,
    void* handle_ptr);

/*
 * The op's active loc (primary or secondary by its `.` operand) for a READ:
 * the live loc, else the one this handle's `loc_del` removed while the handle
 * still names it -- LostCity leaves `state.activeLoc` after `World.removeLoc`.
 * NULL when neither. Writes resolve through ToriRSServer_ScriptLocResolve.
 */
const struct ToriRSServerSceneLoc*
ToriRSServer_ScriptLocReadable(struct SSVM_State* state);

/** A handle for the ZoneMap record at this key, for SSVM_SetActive. */
void*
ToriRSServer_ScriptZoneLocHandle(
    int x,
    int z,
    int level,
    int shape);

/*
 * Per-domain opcode handlers (`ToriRSServer_Ops_*.c`).
 *
 * `ToriRSServer_ScriptCommand` offers each the opcode in turn; each returns 1 when it
 * handled it and 0 to pass. That is the same "1 means handled" contract the VM's
 * host callback already uses, so a domain file is a host callback in miniature
 * rather than a new mechanism — and `gen_opcode_coverage.py` globs these files, so
 * adding one cannot silently under-report coverage.
 *
 * The split is docs/archive/2026-07/osrs230_mockserver.md §6.1 step 2's remaining half. It is
 * being done by *adding* domains rather than by moving the existing switch, so
 * every step stays verifiable against a green selftest.
 */
int
ToriRSServer_OpsDb(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** The `*_param` family. See torirs_server_ops_param.c. */
int
ToriRSServer_OpsParam(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** The `loc_*` / `lc_*` config reads. See torirs_server_ops_loc.c. The loc family's
 *  *mutating* half stays in torirs_server_scripts.c's switch, with the scene and the
 *  revert queue it needs. */
int
ToriRSServer_OpsLoc(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** The `npc_*` / `nc_*` config reads and the hunt iterators. See
 *  torirs_server_ops_npc.c. Addressing, lifecycle and the mode machine stay in
 *  torirs_server_scripts.c's switch, with the world state they mutate. */
int
ToriRSServer_OpsNpc(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** The `obj_*` family — the reads and the removal of the *active ground obj* —
 *  plus the `oc_wearpos*` config reads. See torirs_server_ops_obj.c. `obj_add` stays
 *  in torirs_server_scripts.c's switch: it takes a coord rather than an active obj
 *  and is already implemented there. */
int
ToriRSServer_OpsObj(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** The inv *moves* — `inv_movefromslot`, `inv_dropslot` and the `inv_moveitem`
 *  family. See torirs_server_ops_inv.c. The rest of the inv family stays in
 *  torirs_server_scripts.c's switch; new inv opcodes land in the domain file. */
int
ToriRSServer_OpsInv(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** The `p_*` ops that re-issue the player's own interaction. See
 *  torirs_server_ops_player.c, whose header states why a re-issue is not a call into
 *  the engine's handler and what goes wrong when it is. */
int
ToriRSServer_OpsPlayer(
    struct SSVM_State* state,
    int opcode,
    int dot);

/** Versioned POH storage operations. Construction policy remains content. */
int
ToriRSServer_OpsPoh(
    struct SSVM_State* state,
    int opcode,
    int dot);

/*
 * Push a param onto the stack its *declaration* calls for — the shared seam of
 * the whole `*_param` family, defined in torirs_server_ops_param.c.
 *
 * It is shared rather than copied because the choice of stack is the entire
 * difficulty of the `runtime_typed` family and it does not vary by table — only
 * the lookup does. Two copies would be two places for the declared-vs-stored
 * disagreement to be handled differently, and that disagreement is the one
 * thing in this family worth being loud about.
 *
 * `sval`/`ival` are the stored value and `present` says whether the record
 * carried the param at all; a caller with no row passes present = 0 and the
 * other two are ignored. `record_kind`/`record_id` name the record in the abort
 * message and nothing else.
 */
void
ToriRSServer_PushTypedParam(
    struct SSVM_State* state,
    int param_id,
    const char* sval,
    int32_t ival,
    int present,
    const char* record_kind,
    int record_id);

/* ------------------------------------------------------------------ */
/* Encoders (torirs_server_encode.c)                                         */
/* ------------------------------------------------------------------ */

/**
 * Frame + ISAAC-scramble one packet and write it to the socket. `var` is 0
 * (fixed), 1 (var-u8) or 2 (var-u16).
 *
 * `pkt_name` is a **canonical** GameProtoPktName, not a wire opcode: the
 * revision's number comes from `world->wire` here, so one build can serve
 * either. A name this revision does not carry is dropped and reported once
 * (torirs_server_wire.h). The packet capture still records the RESOLVED opcode, so
 * selftest assertions written against wire numbers keep their meaning.
 */
void
ToriRSServer_Send(
    struct ToriRSServerPlayer* player,
    int pkt_name,
    const uint8_t* payload,
    int len,
    int var);

/** LOGOUT_WITHREASON's reason byte (RSProx: requested, kicked, updating). */
enum ToriRSServerLogoutReason
{
    TORIRSSERVER_LOGOUT_REQUESTED = 0,
    TORIRSSERVER_LOGOUT_KICKED = 1,
    TORIRSSERVER_LOGOUT_UPDATING = 2,
};

/**
 * Tell the client its session is over: LOGOUT_WITHREASON with `reason`, or a
 * bare LOGOUT on a wire that has no reasoned form (the 230 hybrid). Sent
 * before the session is killed; the connection's last flush carries it.
 *
 * The answer to the Logout button is REQUESTED: RSProx records 599 sessions
 * ending on `logout_withreason reason=requested`, 0-1 ticks after
 * `if_button logout:logout`. A client that sees it goes to the title screen
 * at once, instead of finding out from a socket that may never say.
 */
void
ToriRSServer_SendLogout(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerLogoutReason reason);

/**
 * A control frame (net/torirs_control.h) to `player`: the escape through the
 * session's cipher, then magic, type, length and `payload`, in the same output
 * stream as the packets, so it arrives exactly where it was sent among them.
 * Written only to a session whose login carried the ToriRS flag and whose
 * revision frames opcodes as pSmart1Or2; returns 1 when it was written (or
 * handed to a sessionless bot's sink), 0 otherwise.
 */
int
ToriRSServer_SendControl(
    struct ToriRSServerPlayer* player,
    int type,
    const uint8_t* payload,
    int len);

/**
 * LoginResponse.ReconnectOk — the answer to GAMERECONNECT.
 *
 * Sent raw (login responses are not ISAAC-framed) and carrying the
 * player-info init block, because the rebuild that follows a reconnect is a
 * REBUILD_NORMAL and states nothing about the player table. Marks the local
 * slot tracked so that rebuild does not repeat the block.
 *
 * Returns 1 when it was sent; 0 on a revision whose player stream is not v5,
 * or when the player has no session to send it to.
 */
int
ToriRSServer_SendReconnectOk(struct ToriRSServerPlayer* player);

void
ToriRSServer_SendRebuildNormal(struct ToriRSServerPlayer* player);
/** Player-scoped normal-world view at an arbitrary centre. Does not move the
 *  player, mutate the shared scene origin, or emit the login GPI init block. */
void
ToriRSServer_SendRebuildNormalAt(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z);
/** REBUILD_REGION: the instanced scene, built from the map-instance descriptor
 *  window rather than from the squares under it. */
void
ToriRSServer_SendRebuildRegion(struct ToriRSServerPlayer* player);
/** Whichever of the two the player's current tile calls for. Prefer this. */
void
ToriRSServer_SendRebuild(struct ToriRSServerPlayer* player);

/** Temporarily show one player a normal-world scene without moving them. */
void
ToriRSServer_WorldRemoteViewStart(
    struct ToriRSServerPlayer* player,
    int x,
    int z,
    int level,
    int ticks);
/** Restore the player's authoritative normal or instanced scene. Idempotent. */
void
ToriRSServer_WorldRemoteViewEnd(struct ToriRSServerPlayer* player);
void
ToriRSServer_SendIfOpentop(
    struct ToriRSServerPlayer* player,
    int group);
void
ToriRSServer_SendIfOpensub(
    struct ToriRSServerPlayer* player,
    int parent,
    int child,
    int group,
    int type);
/** IF_MOVESUB: move the sub at source_uid onto dest_uid. */
void
ToriRSServer_SendIfMovesub(
    struct ToriRSServerPlayer* player,
    int source_uid,
    int dest_uid);
/**
 * Open `group` as the gameframe root and remount HUD/tabs from the content
 * enum named after that interface (gameframe.enum). Updates the player's
 * gameframe_* slot uids from `<name>:mainmodal` etc.
 */
void
ToriRSServer_GameframeOpentop(
    struct ToriRSServerPlayer* player,
    int group);
/**
 * Switch the root to `group` the way Jagex's server does on a phone: IF_OPENTOP,
 * then one IF_MOVESUB per gameframe slot, by name, from the live root to the
 * new one -- the open interfaces are carried, not reopened. No enum remount and
 * no IF_RESYNC_V2 (RSProx index 4398: three switches, none of either).
 */
void
ToriRSServer_GameframeSwitchTop(
    struct ToriRSServerPlayer* player,
    int group);
void
ToriRSServer_SendIfSetevents(
    struct ToriRSServerPlayer* player,
    int uid,
    int from,
    int to,
    int events);
/** Explicit revision-239 event words. The classic wrapper above moves old
 * op bits 1..10 into events2 before calling this. */
void
ToriRSServer_SendIfSeteventsV2(
    struct ToriRSServerPlayer* player,
    int uid,
    int from,
    int to,
    uint32_t events1,
    uint32_t events2);
/** Send one authoritative snapshot. Revision 230 is deliberately a no-op: its
 * IF_RESYNC layout is different and its existing traffic remains unchanged. */
void
ToriRSServer_SendIfResyncV2(struct ToriRSServerPlayer* player);
/** Clear the old-style item array held directly by one interface component.
 * Revision 239 IF_CLEARINV; no-op on the unchanged revision-230 wire. */
void
ToriRSServer_SendIfClearinv(
    struct ToriRSServerPlayer* player,
    int uid);
/** Cause the golden client to run every onDialogAbort listener. Emitted before
 * any IF_CLOSESUB belonging to an interrupted dialogue. */
void
ToriRSServer_SendTriggerOndialogabort(struct ToriRSServerPlayer* player);
/** Tell the client the shape of the main modal about to mount, without a
 *  backdrop: TORIRSSERVER_MAINMODAL_SHAPE_*. Nothing is sent to a client older
 *  than revision 239. */
void
ToriRSServer_SendMainmodalShape(
    struct ToriRSServerPlayer* player,
    int shape);

/** RUNCLIENTSCRIPT: run a CS2 clientscript on the client with int arguments.
 *  The world map's `worldmap_transmitdata` is the one the mock needs — it is
 *  how the server tells the map where the player is standing. */
void
ToriRSServer_SendRunClientscript(
    struct ToriRSServerPlayer* player,
    int script_id,
    int const* args,
    int argc);

/**
 * RUNCLIENTSCRIPT with mixed int and string arguments.
 *
 * `types` is one character per argument in the reference's own alphabet — `'s'`
 * for a string, anything else for an int — and is what goes on the wire ahead of
 * the values. `strv[i]` is read for an `'s'`, `intv[i]` otherwise; the unused
 * side of each index is ignored, so a caller passes whichever array it has.
 *
 * The multi-choice dialogue is what this exists for: rev 230's option list is
 * built by clientscript `chatbox_multi_init(string title, string options)`,
 * where `options` is the rows joined with `|`. Its rows are `cc_create`d, so
 * there is nothing for `if_settext` to address and no other way to fill them in.
 */
void
ToriRSServer_SendRunClientscriptMixed(
    struct ToriRSServerPlayer* player,
    int script_id,
    const char* types,
    int const* intv,
    const char* const* strv,
    int argc);

/**
 * Revision-239 RUNCLIENTSCRIPT with the complete golden wire alphabet.
 *
 * `s`, `W`, `X` and byte 0xcf select string, int-array, string-array and long
 * respectively; every other type byte is a scalar int. This is intentionally
 * rev239-only because the classic client has no array/long decoder. Returns 1
 * when the payload was valid and queued, 0 for another revision or invalid /
 * oversized input.
 */
int
ToriRSServer_SendRunClientscriptTyped(
    struct ToriRSServerPlayer* player,
    int script_id,
    const char* types,
    const struct WireClientScriptArg* args,
    int argc);
/* Interface setters. `uid` is the packed (interface << 16) | child. */
void
ToriRSServer_SendIfSettext(
    struct ToriRSServerPlayer* player,
    int uid,
    const char* text);
void
ToriRSServer_SendIfSetnpchead(
    struct ToriRSServerPlayer* player,
    int uid,
    int npc_id);

struct RsprotBuf;
struct ToriRSServerWire;

/**
 * The 239+ appearance block of `player` as `wire` writes it in PLAYER_INFO's
 * appearance extended block: the wire's own encoding
 * (`ToriRSServerWire.appearance`), the same path the encoder takes. `wire` is
 * one of the 239+ wires. The client reads it with
 * `PktPlayerAppearance_DecodeAs` in the same encoding.
 */
void
ToriRSServer_AppearanceWrite(
    struct RsprotBuf* buf,
    const struct ToriRSServerPlayer* player,
    const struct ToriRSServerWire* wire);
void
ToriRSServer_SendIfSetplayerhead(
    struct ToriRSServerPlayer* player,
    int uid);
void
ToriRSServer_SendIfSetanim(
    struct ToriRSServerPlayer* player,
    int uid,
    int anim_id);
void
ToriRSServer_SendIfSetcolour(
    struct ToriRSServerPlayer* player,
    int uid,
    int colour);
void ToriRSServer_SendMinimapToggle(struct ToriRSServerPlayer* player, int state);
/** HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS (`pkt_name`): the client's world menu offers
 *  only Examine for that kind while `hidden` is set (`hidenpcops` and its twins). */
void ToriRSServer_SendHideOps(struct ToriRSServerPlayer* player, int pkt_name, int hidden);
void
ToriRSServer_SendIfSethide(
    struct ToriRSServerPlayer* player,
    int uid,
    int hide);
void
ToriRSServer_SendIfSetmodel(
    struct ToriRSServerPlayer* player,
    int uid,
    int model_id);
void
ToriRSServer_SendIfSetobject(
    struct ToriRSServerPlayer* player,
    int uid,
    int obj_id,
    int value);
void
ToriRSServer_SendIfSetposition(
    struct ToriRSServerPlayer* player,
    int uid,
    int x,
    int y);
void
ToriRSServer_SendIfSetscroll(
    struct ToriRSServerPlayer* player,
    int uid,
    int position);
/** Revision-239 model-component setters. The authoritative protocol has no
 * compatible packet for these on this project's revision-230 wire, so all
 * seven are deliberate no-ops there rather than guessed legacy encodings. */
void
ToriRSServer_SendIfSetrotatespeed(
    struct ToriRSServerPlayer* player,
    int uid,
    int x_speed,
    int y_speed);
void
ToriRSServer_SendIfSetangle(
    struct ToriRSServerPlayer* player,
    int uid,
    int zoom,
    int angle_x,
    int angle_y);
/**
 * Render a live npc's head in a model component.
 *
 * `client_npc_slot` is THIS CLIENT's name for the npc, not the world pool slot:
 * the client resolves it with `RS_EntitySync_FindNpc`, which is keyed by the
 * slot NPC_INFO published (struct ToriRSServerPlayerSlotMap). A caller holding a
 * world slot must put it through ToriRSServer_SlotMapClient first and skip the
 * packet when there is no name, exactly as the hint arrow does.
 *
 * Spelled out because nothing reaches this from content yet -- the two callers
 * are selftests passing a literal -- so the first real one will be writing the
 * call from scratch with a world slot in hand.
 */
void
ToriRSServer_SendIfSetnpcheadActive(
    struct ToriRSServerPlayer* player,
    int uid,
    int client_npc_slot);
void
ToriRSServer_SendIfSetplayermodelBasecolour(
    struct ToriRSServerPlayer* player,
    int uid,
    int index,
    int colour);
void
ToriRSServer_SendIfSetplayermodelBodytype(
    struct ToriRSServerPlayer* player,
    int uid,
    int body_type);
void
ToriRSServer_SendIfSetplayermodelObj(
    struct ToriRSServerPlayer* player,
    int uid,
    int obj_id);
void
ToriRSServer_SendIfSetplayermodelSelf(
    struct ToriRSServerPlayer* player,
    int uid,
    int copy_objs);
void
ToriRSServer_SendCamReset(struct ToriRSServerPlayer* player);
/** CAM_UNLOCK: widen (1) or restore (0) the client's camera pitch limits. */
void
ToriRSServer_SendCamUnlock(
    struct ToriRSServerPlayer* player,
    int unlock);
/** Restore the client's varps to the values the server last sent (VARP_SYNC). */
void
ToriRSServer_SendVarpSync(struct ToriRSServerPlayer* player);
/**
 * Move / point the camera at a WORLD coordinate.
 *
 * World, not scene-local, and the distinction is the packet's whole content at
 * revision 239: CamMoveToV2 and CamLookAtV2 carry 16-bit ABSOLUTE coordinates
 * ("a specific coordinate in the root world"), where the classic packet carries
 * a byte each of scene-local 0..103. Passing scene-local into the V2 body puts
 * the camera near the world origin, thousands of tiles from the scene -- which
 * renders as a black viewport with the subject a dot in the distance, not as
 * anything that looks like a camera bug.
 *
 * So the caller states the coordinate and the encoder decides how to say it;
 * the scene-local subtraction that used to be at the call site now lives beside
 * the classic writer that needs it.
 */
void
ToriRSServer_SendCamMovetoCycles(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int cycles,
    int ignore_terrain,
    int easing);

void
ToriRSServer_SendCamRotatetoCoordinate(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int cycles,
    int easing);

void
ToriRSServer_SendCamMoveto(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int rate,
    int rate2);
void
ToriRSServer_SendCamLookat(
    struct ToriRSServerPlayer* player,
    int world_x,
    int world_z,
    int height,
    int rate,
    int rate2);
void
ToriRSServer_SendCamShake(
    struct ToriRSServerPlayer* player,
    int axis,
    int jitter,
    int amplitude,
    int frequency);
void
ToriRSServer_SendIfClosesub(
    struct ToriRSServerPlayer* player,
    int uid);

/**
 * The content spelling of a component the client clicked on its live gameframe.
 *
 * The inverse of the outgoing role rewrite: content names gameframe components
 * on `toplevel_osrs_stretch` and the engine moves them onto whichever frame is
 * live (Fixed `toplevel`, Modern `toplevel_pre_eoc`, ...). A click comes back
 * on the live frame's own component, so a trigger written on the content
 * spelling would answer on one layout only. When `uid` is on the live frame
 * and `toplevel_osrs_stretch` has a component of the same role name, that is
 * returned; anything else comes back unchanged.
 */
int
ToriRSServer_CanonicalGameframeUid(
    struct ToriRSServerPlayer const* player,
    int uid);

/**
 * `chatbox:line0` for each of the chatbox's 500 lines (`chatbox:line0` to
 * `line499`), anything else unchanged. Which line a message stands on is the
 * client's alone, so content has one trigger for them all.
 */
int
ToriRSServer_CanonicalChatLineUid(int uid);

/**
 * Keep the enemy health overlay (interface `hpbar_hud`) in step with what this
 * player is fighting: open it, feed it, close it. Once per tick, after the
 * combat tick has settled the target. See torirs_server_hpbar.c.
 */
void
ToriRSServer_HpBarTick(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/**
 * A script's IF_SETHIDE, seen by the overlay: hiding `hpbar_hud:hp` (a fade
 * does) leaves the panel open and fed but invisible, and only clientscript
 * 2376 shows it again. `ToriRSServer_HpBarTick` sends that when the panel
 * moves on to another npc.
 */
void
ToriRSServer_HpBarNoteSethide(
    struct ToriRSServerPlayer* player,
    int uid,
    int hide);

/** No helper is wanted. Not a helper id -- see `ToriRSServer_HelperWantedFor`. */
#define TORIRSSERVER_HELPER_NONE 0
/** The clue-step infobox, All Settings row 275. Builder: clientscript 6631. */
#define TORIRSSERVER_HELPER_CLUE 1
/** The Agility helper, row 163. Builder: clientscript 5170. */
#define TORIRSSERVER_HELPER_AGILITY 2
/** The Slayer helper, row 184. Builder: clientscript 5317. */
#define TORIRSSERVER_HELPER_SLAYER 3

/**
 * Which helper this player's state calls for, and with what argument.
 *
 * The whole decision, factored out of the tick so the selftest can ask it
 * directly: an empty helper panel and a helper that never opened are the same
 * picture, so the choice has to be observable without one.
 *
 * Returns a TORIRSSERVER_HELPER_* value, or TORIRSSERVER_HELPER_NONE. `*out_arg`
 * is the builder's argument -- only the clue helper takes one -- and is written
 * on every return.
 */
int
ToriRSServer_HelperWantedFor(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int* out_arg);

/**
 * Keep the helper panel (`helper_generic`) and the Blast Furnace coffer HUD in
 * step with what this player is doing: open, build, close. Once per tick,
 * beside the enemy health overlay. See torirs_server_helper.c.
 */
void
ToriRSServer_HelperTick(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);
/** Record a mount into (or out of) the gameframe's modal slots. Called by the
 *  IF_OPENSUB / IF_CLOSESUB encoders, so no opener has to remember to; `group`
 *  is 0 for a close. CLOSE_MODAL is what reads it back. */
void
ToriRSServer_NoteModalMount(
    struct ToriRSServer* srv,
    int uid,
    int group);
/** Cache clientscript `messagebox_bind_actions` (content's
 *  ^clientscript_messagebox_bind_actions, interface_chat/osrs243/chat.constant). */
#define TORIRSSERVER_CLIENTSCRIPT_MESSAGEBOX_BIND_ACTIONS 1508

/**
 * toplevel_mainmodal_background(colour, trans) and its older twin
 * toplevel_mainmodal_open: what the main modal looks like, sent before it
 * mounts. A `trans` of -1 or more is a 512x334 slot (with that backdrop if
 * both are 0 or more); -2 is 512 wide and as tall as the game view; -3 is the
 * whole game view (clientscript toplevel_resize_909).
 */
#define TORIRSSERVER_CLIENTSCRIPT_MAINMODAL_BACKGROUND 917
#define TORIRSSERVER_CLIENTSCRIPT_MAINMODAL_OPEN 2524
#define TORIRSSERVER_MAINMODAL_SHAPE_SMALL (-1)
#define TORIRSSERVER_MAINMODAL_SHAPE_TALL (-2)

/** A messagebox leaving the chat modal: clientscript 1508
 *  (`messagebox_bind_actions`) with "0" when `messagebox` is what the chat
 *  modal holds, nothing otherwise. Jagex sends it every time a messagebox is
 *  shut or replaced (RSProx index 4646: 128 of 128, never for another
 *  interface); the box's own open sends one too, from content. */
void
ToriRSServer_MessageboxUnbind(struct ToriRSServerPlayer* player);
/** Open the "Enter amount" prompt. Zero payload; the answer arrives as
 *  RESUME_P_COUNTDIALOG. */
void
ToriRSServer_SendIfOpencountdialog(struct ToriRSServerPlayer* player);

void
ToriRSServer_SendVarpSmall(
    struct ToriRSServerPlayer* player,
    int id,
    int value);
/** p2 id, p4 value — for anything VARP_SMALL's signed byte cannot hold. */
void
ToriRSServer_SendVarpLarge(
    struct ToriRSServerPlayer* player,
    int id,
    int value);

void
ToriRSServer_SendStat(
    struct ToriRSServerPlayer* player,
    int stat,
    int level,
    int xp,
    int boosted);
/** Tell the client which player index it is. Sent once, in the login burst. */
void
ToriRSServer_SendUpdatePid(
    struct ToriRSServerPlayer* player,
    int local_pid);

void
ToriRSServer_SendRunEnergy(
    struct ToriRSServerPlayer* player,
    int hundredths);
void
ToriRSServer_SendRunWeight(
    struct ToriRSServerPlayer* player,
    int kilograms);
/**
 * The map square whose *region* rules (music, ambient bed) apply to a player.
 *
 * Not `player->x >> 6` inside an instance: an instanced player's own square is
 * out past the edge of the real map and describes nothing, so this resolves
 * through the square the instance was copied from. See the long note at the
 * definition for why every instanced encounter was silent before it existed.
 */
void
ToriRSServer_RegionSquareFor(
    struct ToriRSServerPlayer* player,
    int* out_map_x,
    int* out_map_z);

/**
 * The same, to the tile: inside an instance the template tile the player's
 * tile was copied from, and its plane, else the player's own. Music areas
 * smaller than a square (k_ToriRSServer_MusicAreas) are matched against it.
 */
void
ToriRSServer_RegionTileFor(
    struct ToriRSServerPlayer* player,
    int* out_x,
    int* out_z,
    int* out_level);

/**
 * The varp that holds a music row's unlock bit, from the row's music VARIABLE
 * (DBTable 44 `music:variable`'s first half, 1..27): clientscript 7305's
 * mapping, 1 -> varp 20 (musicmulti_1) ... 27 -> varp 5238 (musicmulti_27).
 * -1 for an index with no word (0, negative, or past 27).
 */
int
ToriRSServer_MusicVariableVarp(int variable);

void
ToriRSServer_SendAmbientsoundStart(
    struct ToriRSServerPlayer* player,
    int id,
    int fade);

void
ToriRSServer_SendAmbientsoundStop(
    struct ToriRSServerPlayer* player,
    int fade);

/** Revision-adapted MIDI_SONG; rev 239 writes the 10-byte V2 envelope. */
void
ToriRSServer_SendMidiSong(
    struct ToriRSServerPlayer* player,
    int id);
/**
 * Send MIDI_SONG with its complete V2 envelope. All four timing arguments are
 * client cycles (20 ms), exactly as the reference scheduler receives them:
 * outgoing delay/duration, then incoming delay/duration. The ordinary sender
 * retains script9630's default profile; region music uses this entry point for
 * its explicit fade-in/fade-out profile.
 */
void
ToriRSServer_SendMidiSongEnvelope(
    struct ToriRSServerPlayer* player,
    int id,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed);
/* MIDI_SONG_WITHSECONDARY: the track and its secondary arrangement, with the
 * same envelope. Falls back to MIDI_SONG on a revision with no writer. */
void
ToriRSServer_SendMidiSongWithSecondary(
    struct ToriRSServerPlayer* player,
    int id,
    int secondary_id,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed);
/* MIDI_SONG_STOP. Silence is its own packet: MIDI_SONG's id field cannot say
 * "nothing", only "this track", and the 239 client's 65535 sentinel starts
 * nothing rather than stopping what is playing. */
void
ToriRSServer_SendMidiSongStop(
    struct ToriRSServerPlayer* player,
    int fade_out_delay,
    int fade_out_speed);
/* MIDI_JINGLE. `length_ms` is the jingle's own duration (see
 * `SS_OP_MIDI_LENGTH`) -- the client decodes it but does not act on it, so a
 * wrong value is invisible by ear and only the wire-layout tests catch it. */
void
ToriRSServer_SendMidiJingle(
    struct ToriRSServerPlayer* player,
    int id,
    int length_ms);
/* VARP_LONG: a client long varp (`send_varp_long`). */
void ToriRSServer_SendVarpLong(struct ToriRSServerPlayer* player, int id, int64_t value);
/* UPDATE_STOCKMARKET_SLOT: one Grand Exchange offer slot (`stockmarket_slot`). */
void
ToriRSServer_SendStockmarketSlot(
    struct ToriRSServerPlayer* player,
    int slot,
    int status,
    int obj,
    int64_t price,
    int count,
    int completed_count,
    int64_t completed_gold);
/* SYNTH_SOUND. Declared here because two callers want it: `SS_OP_SOUND_SYNTH`,
 * where a script asks for a noise, and torirs_server_combat.c, where an npc makes one
 * without a script being involved. */
void
ToriRSServer_SendSynthSound(
    struct ToriRSServerPlayer* player,
    int id,
    int loops,
    int delay);
void
ToriRSServer_SendMessage(
    struct ToriRSServerPlayer* player,
    const char* text);
void
ToriRSServer_SendMessageTyped(
    struct ToriRSServerPlayer* player,
    int type,
    const char* text);
/** The same, naming the player the line is about (`name`, or NULL). The client drops
 *  the line when that player is on its ignore list, and puts the name in the line's
 *  right-click menu: a trade request (type 101) is accepted from there. */
void
ToriRSServer_SendMessageFrom(
    struct ToriRSServerPlayer* player,
    int type,
    const char* name,
    const char* text);
/*
 * HINT_ARROW's `type` byte. The reference's own values -- LostCity's
 * `HintArrowEncoder` writes them and rev 239's `class268.method6676` reads
 * them; the client mirrors them as APP_HINT_ARROW_* in src/app.h.
 *
 * COORD and NPC were 1 and 2 the other way round here until 2026-09-15, and
 * the client had the same pair reversed, so the two agreed with each other and
 * with no real server on either lane.
 *
 * The coord forms are 2..6: the tile's centre, then the midpoint of its west,
 * east, south or north edge (`class268.method6676`). `hint_coord`'s first
 * argument is that number, so a script can centre the arrow on a loc wider
 * than one tile: its centre is a tile centre or a tile edge on each axis.
 */
enum
{
    TORIRSSERVER_HINT_ARROW_NPC = 1,
    TORIRSSERVER_HINT_ARROW_COORD = 2,
    TORIRSSERVER_HINT_ARROW_COORD_WEST = 3,
    TORIRSSERVER_HINT_ARROW_COORD_EAST = 4,
    TORIRSSERVER_HINT_ARROW_COORD_SOUTH = 5,
    TORIRSSERVER_HINT_ARROW_COORD_NORTH = 6,
    TORIRSSERVER_HINT_ARROW_PLAYER = 10,
    TORIRSSERVER_HINT_ARROW_CLEAR = 255
};

/**
 * HINT_ARROW: point the player at an npc, a player, or an absolute tile.
 *
 * `type` is the wire's own selector -- 1 npc, 2..6 coord, 10 player, 255 clear --
 * and the remaining three fields mean different things per type. The four
 * `hint_*` script opcodes are the intended callers; see the definition.
 */
void
ToriRSServer_SendHintArrow(
    struct ToriRSServerPlayer* player,
    int type,
    int id,
    int z,
    int height);

/**
 * Point this client's hint arrow at something, in the server's own terms.
 *
 * The same five arguments as ToriRSServer_SendHintArrow with one difference that
 * is the whole reason both exist: for TORIRSSERVER_HINT_ARROW_NPC, `id` is the
 * WORLD pool slot, not the client's name for it. Nothing goes on the wire here
 * -- the arrow is re-stated after each NPC_INFO, which is the only point at
 * which that name is known. See struct ToriRSServerPlayerHintArrow.
 *
 * This is what the four `hint_*` script opcodes call. ToriRSServer_SendHintArrow
 * remains the raw encoder for callers that already hold a client slot.
 */
void
ToriRSServer_SetHintArrow(
    struct ToriRSServerPlayer* player,
    int type,
    int id,
    int z,
    int height);

/** Forget the arrow and the record of what was sent. For a client that has
 *  just been handed a fresh set of npc names. */
void
ToriRSServer_HintArrowReset(struct ToriRSServerPlayer* player);

/* A script's `hint_stop`: the arrow cleared, and the clear sent this tick. */
void
ToriRSServer_HintArrowStop(struct ToriRSServerPlayer* player);

void
ToriRSServer_SendUnsetMapFlag(struct ToriRSServerPlayer* player);
/** SET_MAP_FLAG with scene-local (x, z). Server-owned yellow cross. */
void
ToriRSServer_SendSetMapFlag(
    struct ToriRSServerPlayer* player,
    int local_x,
    int local_z);
void
ToriRSServer_SendTickEnd(struct ToriRSServerPlayer* player);

/**
 * PACKET_GROUP_START: the packets sent between Begin and End reach the client
 * as one group, announced by their total on-wire size, as Jagex sends each
 * tick's world updates (RSProx, every tick of every 239+ session:
 * `packet_group_start length=N`, SET_ACTIVE_WORLD, the rebuild, PLAYER_INFO,
 * NPC_INFO, the zone updates, `packet_group_end bytesconsumed=N`). The client
 * holds its frame until all N bytes are in, so the group applies together.
 *
 * The members are queued as they are sent and written at End, after the
 * header, so the cipher, the recording and every capture see the wire's
 * order. A revision without the packet, or a group past 65,535 bytes (its u2
 * length), goes out ungrouped. Groups do not nest.
 */
void
ToriRSServer_PacketGroupBegin(struct ToriRSServerPlayer* player);
void
ToriRSServer_PacketGroupEnd(struct ToriRSServerPlayer* player);
/** The slots' queues, kept from group to group, at the world's shutdown. */
void
ToriRSServer_PacketGroupsFree(void);

/*
 * Social. The five server->client packets of the friend / ignore / private-chat
 * feature; docs/archive/2026-08/FRIENDS_PRIVATE_CHAT.md §3.2 is the wire table and
 * src/torirsserver/torirs_server_friends.h is the service that decides what goes in them.
 *
 * These encoders decide nothing. In particular `world` below is already the
 * answer `isVisibleTo` gave — 0 means "offline OR not visible to this viewer",
 * and the encoder cannot tell which, deliberately, because the client cannot
 * either.
 */

/** One friend-list entry: p8 name37, p1 world (the rs wires), or the display
 *  name, its previous spelling and the world (rev 239+). Both the login dump
 *  (one packet per friend) and every delta afterwards use this. `rank` is the
 *  friend's friends-chat rank in the viewer's channel (0 a plain friend, 1
 *  Recruit .. 6 General: RSProx index 759 [3198], `rank=2` beside Normo), which
 *  the chat-channel setup panel's list draws (torirs_server_friendchat.h). */
void
ToriRSServer_SendUpdateFriendlist(
    struct ToriRSServerPlayer* player,
    int64_t name37,
    int world,
    int rank);

/*
 * Friends chat (the chat-channel tab, interface 7). The service that decides
 * what goes in these is torirs_server_friendchat.h; every layout is RSProt's
 * one row for revisions 222..242 (3rd/rsprot/packets/update_friendchat_*.c,
 * message_friendchannel.c), the client's own readers.
 */

/** One channel member as UPDATE_FRIENDCHAT_CHANNEL_FULL lists it. */
struct ToriRSServerFriendchatMemberOut
{
    const char* name;
    int world;
    int rank;
};

/** The whole channel: the owner's display name, the channel's base-37 name,
 *  the kick rank and every member in join order (RSProx index 758 [8]). */
void
ToriRSServer_SendFriendchatChannelFull(
    struct ToriRSServerPlayer* player,
    const char* owner,
    int64_t channel37,
    int kick_rank,
    const struct ToriRSServerFriendchatMemberOut* members,
    int count);

/** The empty UPDATE_FRIENDCHAT_CHANNEL_FULL: "you are in no channel", sent at
 *  login and with every leave, kick and removal (RSProx index 753 [0], [954]). */
void
ToriRSServer_SendFriendchatChannelLeft(struct ToriRSServerPlayer* player);

/** One member joined, changed rank (`add` again, RSProx index 754 [186]) or
 *  left: `rank` -128 is the delete (index 761 [98]). */
void
ToriRSServer_SendFriendchatChannelUser(
    struct ToriRSServerPlayer* player,
    const char* name,
    int world,
    int rank);

/** One line said in the channel: the sender's display name, the channel's
 *  base-37 name, the sender's world and per-world message counter, the
 *  sender's crown, then the Huffman text (RSProx index 236 [131217]). */
void
ToriRSServer_SendMessageFriendchannel(
    struct ToriRSServerPlayer* player,
    const char* sender,
    int64_t channel37,
    int world,
    int32_t counter,
    int crown,
    const char* text);

/** The same entry for a friend who was just renamed: the rev 239+ client finds
 *  the row by the previous name and renames it rather than adding a second. */
void
ToriRSServer_SendUpdateFriendlistRenamed(
    struct ToriRSServerPlayer* player,
    int64_t name37,
    int world,
    int rank);

/** Empty UPDATE_FRIENDLIST: required to promote rev-239's social store from
 * FRIENDLIST_LOADED's "loading" state when the account has no entries. */
void
ToriRSServer_SendUpdateFriendlistEmpty(struct ToriRSServerPlayer* player);

/** Ignore list entries: p8 name37 * count on the rs wires, whose client
 *  replaces its store wholesale; one added entry each on a wire that states
 *  entries (ToriRSServer_WireIgnoreListByEntry), whose client changes its
 *  list entry by entry (rev-239 class428.method9746). */
void
ToriRSServer_SendUpdateIgnorelist(
    struct ToriRSServerPlayer* player,
    const int64_t* names37,
    int count);

/** Does this player's wire state UPDATE_IGNORELIST entry by entry (an entry
 *  is a change to the list held), rather than as the whole list? */
int
ToriRSServer_WireIgnoreListByEntry(struct ToriRSServerPlayer* player);

/** 0 loading, 1 connecting, 2 online. Sent once, after the login dump. */
void
ToriRSServer_SendFriendlistLoaded(
    struct ToriRSServerPlayer* player,
    int status);

/** An incoming private message. `message_id` must be non-zero — the client
 *  dedupes against a zero-filled ring and drops a 0. `from_name` is the sender's
 *  name as it is shown: base 37 makes one of "_Bob" and "Bob", and a report names
 *  whoever the line names. A 2004 wire sends `from37` alone. */
void
ToriRSServer_SendMessagePrivate(
    struct ToriRSServerPlayer* player,
    int64_t from37,
    const char* from_name,
    int32_t message_id,
    int staff_mod,
    const char* text);

/** The three chat filter modes, echoed back so the client's UI agrees with the
 *  server's copy. */
void
ToriRSServer_SendChatFilterSettings(
    struct ToriRSServerPlayer* player,
    int public_mode,
    int private_mode,
    int trade_mode);

/** Whose copy of an inventory a packet fills: the client keeps the player's own and
 *  another player's apart (its invother_* reads), so somebody else's hold can be
 *  shown to a player who has one too. */
enum ToriRSServerInvCopy
{
    TORIRSSERVER_INV_OWN = 0,
    TORIRSSERVER_INV_OTHER = 1,
};

/** Whole container. `component` is the packed (interface << 16 | child) uid the
 *  container binds to. */
void
ToriRSServer_SendInvFull(
    struct ToriRSServerPlayer* player,
    int component,
    int container,
    enum ToriRSServerInvCopy copy,
    const struct ToriRSServerItem* slots,
    int slot_count);

/** Only the slots whose bit is set in `dirty`. No-op when `dirty` is 0. */
void
ToriRSServer_SendInvPartial(
    struct ToriRSServerPlayer* player,
    int component,
    int container,
    enum ToriRSServerInvCopy copy,
    const struct ToriRSServerItem* slots,
    int slot_count,
    uint32_t dirty);

/** Stop the client's global transmit listener for `container`. Revision 230
 *  identifies the component; revision 239 identifies the inventory id. */
void
ToriRSServer_SendInvStopTransmit(
    struct ToriRSServerPlayer* player,
    int component,
    int container,
    enum ToriRSServerInvCopy copy);

/*
 * Zone updates.
 *
 * A zone sub-packet carries no coordinate — only `pos`, the tile's offset inside
 * an 8x8 zone. Which zone that is comes from the UPDATE_ZONE_* packet before it,
 * and the client keeps it as state, so the header and the sub-packets are only
 * ever correct together. Callers are torirs_server_zone.c and nothing else.
 */
/** Name a zone as the target of the sub-packets that follow. `full` picks
 *  UPDATE_ZONE_FULL_FOLLOWS, which also resets the client's memory of the zone;
 *  otherwise UPDATE_ZONE_PARTIAL_FOLLOWS, which does not. Coordinates are in
 *  zone units. */
void
ToriRSServer_SendZoneHeaderAt(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    int full,
    int origin_tile_x,
    int origin_tile_z);

void
ToriRSServer_SendZoneEnclosedAt(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    const uint8_t* blob,
    int len,
    int origin_tile_x,
    int origin_tile_z);

void
ToriRSServer_SendZoneHeader(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    int full);

/**
 * 1 when this revision carries MAP_ANIM_SPECIFIC as its own top-level packet
 * (239: prot 90). The zone flush sends a one-player MAP_ANIM that way; a
 * revision without it falls back to the zone MAP_ANIM addressed to that player.
 */
int
ToriRSServer_MapAnimSpecificSupported(const struct ToriRSServerWire* wire);

/**
 * MAP_ANIM_SPECIFIC (MapAnimSpecificEncoder, 239: p1Alt2 height, p2Alt2 id,
 * p3Alt2 coordInBuildAreaPacked, p2Alt2 delay) for a MAPANIM zone event in
 * zone (zone_x, zone_z): the tile as the player's build area spells it, zone
 * corner << 16 | << 8 plus the in-zone nibbles. No zone header; the client
 * plays it on its own plane.
 */
void
ToriRSServer_SendMapAnimSpecific(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    const struct ToriRSServerZoneEvent* event);

/** One sub-packet, applied to whichever zone was last named. */
void
ToriRSServer_SendZoneSub(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerZoneEvent* event);

/**
 * Can this revision send this zone event as a packet of its own?
 *
 * At revision 230 every zone sub-packet is also a top-level opcode, so a
 * receiver-scoped event (loot only its killer may see) goes out on its own
 * after a PARTIAL_FOLLOWS header. At 239 the obj family and MAP_PROJANIM_V2
 * have NO top-level prot -- they exist only inside
 * UPDATE_ZONE_PARTIAL_ENCLOSED -- so the same send resolves to opcode -1 and
 * is dropped, silently, for exactly the events that matter to one player.
 *
 * The answer is per revision and per event, which is why it is a function and
 * not a flag on the event.
 */
int
ToriRSServer_ZoneSubStandalone(
    const struct ToriRSServerWire* wire,
    int kind);

/** Can this revision put the zone event `kind` on the wire at all? SOUND_AREA
 *  exists only where the revision has a zone payload writer for it. */
int
ToriRSServer_ZoneSubSupported(
    const struct ToriRSServerWire* wire,
    int kind);

/** The same sub-packet, encoded into a caller-owned buffer instead of sent —
 *  this is what makes a zone's shared blob shared. Returns the bytes written. */
int
ToriRSServer_EncodeZoneSub(
    const struct ToriRSServerWire* wire,
    uint8_t* dst,
    int max,
    const struct ToriRSServerZoneEvent* event);

/** Set or clear one of the five right-click ops on other players. A NULL or
 *  empty `text` clears the slot. */
void
ToriRSServer_SendSetPlayerOp(
    struct ToriRSServerPlayer* player,
    int slot,
    int primary,
    const char* text);

/** A whole shared blob as one UPDATE_ZONE_PARTIAL_ENCLOSED. */
void
ToriRSServer_SendZoneEnclosed(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    const uint8_t* blob,
    int len);

/** Phase 8: put expired loc mutations back. */
void
ToriRSServer_WorldLocReverts(struct ToriRSServer* srv);

/**
 * One area sound, the way Jagex sends it: a single SOUND_AREA zone packet at
 * (x, z, level) heard within `range` tiles (full volume within `drop_off`),
 * loops 1 -- what `sound_area` / `sound_area_size` send and what an npc with a
 * `defend_sound_range` / `death_sound_range` param makes. `sound` -1 is sent
 * too (65535 on the wire): Jagex's `sound_area id=-1` for an npc that has no
 * sound. A revision with no SOUND_AREA packet gets a SYNTH_SOUND per player in
 * range instead (none for -1). The tick log gets a SOUND row, source "area",
 * for each player in range either way.
 */
void
ToriRSServer_WorldSoundArea(
    struct ToriRSServer* srv,
    int sound,
    int delay,
    int x,
    int z,
    int level,
    int range,
    int drop_off);

/** ToriRSServer_WorldSoundArea with the packet's loop count (`sound_area_loops`:
 *  the Varrock Museum's animatronics loop theirs 2-4 times, RSProx 4340). */
void
ToriRSServer_WorldSoundAreaLoops(
    struct ToriRSServer* srv,
    int sound,
    int loops,
    int delay,
    int x,
    int z,
    int level,
    int range,
    int drop_off);

/** Ticks left before the timed loc on (x, z, level, shape) reverts; 0 when
 *  nothing on that tile and layer is timed (`loc_lifetime`). */
int
ToriRSServer_WorldLocLifetime(
    const struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape);

/** Move the timed loc's revert on (x, z, level, shape) to `ticks` from now,
 *  sending nothing (`loc_setlifetime`). 0 when nothing there is timed. */
int
ToriRSServer_WorldLocSetLifetime(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int ticks);

/** Schedule a revert `duration` ticks out. `duration <= 0` means never, and
 *  `loc_id < 0` means "remove it again", which is how a `loc_add` expires. */
int
ToriRSServer_WorldLocRevertQueue(
    struct ToriRSServer* srv,
    int duration,
    int loc_id,
    int shape,
    int angle,
    int x,
    int z,
    int level);

/** Phase 8: drop the objs whose flight time has run out. */
void
ToriRSServer_WorldObjDelayed(struct ToriRSServer* srv);

/**
 * Schedule a drop `delay` ticks out, to then live `duration` ticks.
 *
 * `delay <= 0` drops it now rather than next tick, so a caller that computed a
 * zero delay does not get a one-tick pause it did not ask for. Returns 0 with
 * nothing scheduled when the table is full — the obj is *lost* in that case,
 * which is the honest failure: the caller has already taken it out of the
 * inventory, and there is no way back into a container from here.
 *
 * `owner` is the player the obj lands owned by, or NULL for nobody.
 */
int
ToriRSServer_WorldObjDelayedQueue(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* owner,
    int delay,
    int duration,
    int obj_id,
    int count,
    int x,
    int z,
    int level);

void
ToriRSServer_SendPlayerInfo(struct ToriRSServerPlayer* player);
void
ToriRSServer_SendSetActiveWorld(struct ToriRSServerPlayer* player);
/** SET_ACTIVE_WORLD naming any view: 0 for the root, 1..15 for a vessel's.
 *  The sandwich around a deck-addressed packet is the only caller that wants
 *  a non-root id; `ToriRSServer_SendSetActiveWorld` is this with 0. */
void
ToriRSServer_SendSetActiveWorldId(
    struct ToriRSServerPlayer* player,
    int world_id,
    int level);
void
ToriRSServer_SendNpcInfo(struct ToriRSServerPlayer* player);

/**
 * Would PLAYER_INFO put `other` in `observer`'s tracked set this tick?
 *
 * The encoder's own admission test, exported so the world selftest can ask it
 * rather than restate it. It reads OBSERVATION coordinates, so a player on a
 * vessel deck answers yes to a shore player the hull has sailed alongside even
 * though their feet are hundreds of squares apart in the map-instance pool
 * (docs/archive/2026-08/SAILING_PLAN.md S2.4).
 */
int
ToriRSServer_PlayerObservable(
    const struct ToriRSServerPlayer* observer,
    const struct ToriRSServerPlayer* other);

/**
 * WORLDENTITY_INFO_V7 for this observer, plus the SET_ACTIVE_WORLD-sandwiched
 * REBUILD_WORLDENTITY_V4 that any entity spawning in it owes.
 *
 * Sends nothing when the observer tracks no entity and none is spawning, so a
 * world with no vessels puts no new bytes on any wire.
 */
void
ToriRSServer_SendWorldEntityInfo(struct ToriRSServerPlayer* player);

/** REBUILD_WORLDENTITY_V4 for one vessel's deck. Only meaningful inside a
 *  SET_ACTIVE_WORLD sandwich naming that vessel's view: the packet carries no
 *  view id of its own. */
void
ToriRSServer_SendRebuildWorldEntity(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerVessel* vessel);

/**
 * Recompute every player's observation coordinates for this tick
 * (docs/archive/2026-08/SAILING_PLAN.md S2.4).
 *
 * A player on a vessel deck stands in the map-instance pool; `obs_*` is that
 * tile projected through the vessel transform into root-world coordinates, and
 * it is what the entity streams use for range tests and low-resolution
 * placements. Run once per tick, before anything is encoded, so every
 * observer's PLAYER_INFO agrees about where everyone was.
 */
void
ToriRSServer_WorldRefreshObservation(struct ToriRSServer* srv);

/**
 * Where this player's scene, wire origin and zone window are anchored: their
 * feet — unless those feet stand on a vessel deck, in which case the deck tile
 * projected through the hull transform into root space (the same projection
 * `obs_*` carries, computed on demand because rebuild decisions can run before
 * the per-tick refresh). See player_scene_anchor in torirs_server_world.c.
 */
void
ToriRSServer_PlayerSceneAnchor(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int* out_x,
    int* out_z);

/**
 * Where `player` stands for RANGE / LoS / adjacency judgments made against a
 * point at (other_x, other_z) — the sailing reach seam. Identity for everyone
 * ashore, and for a rider judged against something on their OWN deck (both
 * live in deck space). A rider judged against anything OFF the deck answers
 * with the PROJECTED tile — the deck tile pushed through the hull into the
 * root world, the same one the shore sees them at — which is what lets them
 * fish, shoot and cast over the gunwale.
 */
/** A deck tile projected to the root frame (level becomes the hull's); any
 *  other tile passes through unchanged. The shared cross-frame rule for zone
 *  events and script measurement ops. */
void
ToriRSServer_RootTile(
    struct ToriRSServer* srv,
    int* x,
    int* z,
    int* level);

void
ToriRSServer_PlayerReachTile(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int other_x,
    int other_z,
    int* out_x,
    int* out_z);

/** The LEVEL companion of ToriRSServer_PlayerReachTile: the rider's own level is
 *  a deck plane (planking at plane 1), incomparable with root levels — reach
 *  against an off-deck point answers the HULL's root level instead. */
int
ToriRSServer_PlayerReachLevel(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* player,
    int other_x,
    int other_z);

/**
 * One npc's projection, out of band with the per-tick sweep.
 *
 * Called by that sweep, and by `npc_spawn`, which stands an npc on a tile no
 * sweep has seen yet. An encoder reached in between would otherwise read a
 * stale `obs_*` — the previous occupant's for a recycled slot, 0,0 for a fresh
 * one — and place the npc there.
 *
 * `ToriRSServer_WorldNpcTeleport` needs no such call: it runs in a movement
 * phase, and the sweep is the first thing `phase_info` does, so the wire never
 * sees a teleported npc through a pre-teleport projection.
 */
void
ToriRSServer_WorldNpcRefreshObservation(
    struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc);

/**
 * How many NPC TRANSFORMATION blocks have been written since the process
 * started, on either wire.
 *
 * For the selftest. A transformation makes the client rebuild the npc's model
 * and re-apply its `readyanim`, cancelling whatever it was animating — so one
 * written for an npc that never transformed reads, in the game, as "npcs have
 * no attack, defend or death animation" while every server-side check still
 * passes. See the counter's definition.
 */
long
ToriRSServer_EncodeNpcTransformationWrites(void);
long
ToriRSServer_EncodeNpcTransformationUnrequested(void);

/* Per-client npc names — see struct ToriRSServerPlayerSlotMap. */
void
ToriRSServer_SlotMapReset(struct ToriRSServerPlayer* player);

int
ToriRSServer_SlotMapAcquire(
    struct ToriRSServerPlayer* player,
    int world_slot);

int
ToriRSServer_SlotMapWorld(
    const struct ToriRSServerPlayer* player,
    int client_slot);

int
ToriRSServer_SlotMapClient(
    const struct ToriRSServerPlayer* player,
    int world_slot);

/** As ToriRSServer_SlotMapRelease, recording WHY for TORIRSSERVER_NPC_TRACE. The reason
 *  is the diagnostic: a released slot is a despawn on the client, and the
 *  re-add gets a different slot. */
/** `follower_npc`: (type << 16) | client npc index, set by `npc_setfollower`. */
#define TORIRSSERVER_VARP_FOLLOWER_NPC 447

/** Record/clear this player's follower. NULL clears. */
void
ToriRSServer_WorldNpcSetFollower(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerNpc* npc,
    int slot);

/** The player's follower npc, or NULL when there is none or it has died. */
struct ToriRSServerNpc*
ToriRSServer_WorldNpcFollower(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int* out_slot);

void
ToriRSServer_SlotMapReleaseWhy(
    struct ToriRSServerPlayer* player,
    int world_slot,
    char const* why);

void
ToriRSServer_SlotMapRelease(
    struct ToriRSServerPlayer* player,
    int world_slot);

/*
 * Line-of-sight and pack reads for the test driver (torirs_server_los_query.c;
 * docs/archive/2026-10/minigames/waves_loop/SEAM_TRIAGE_2026-10-03b.md "driver: los_and_pack").
 *
 * READ-ONLY. Nothing here decides anything for the game: every answer is one
 * of the server's own routines (ToriRSServer_SceneLineOfSight / LineOfWalk /
 * Approached, the ones content's `lineofsight`/`lineofwalk`, the AP rung and
 * the npc's ranged reach call), asked with the arguments those callers pass,
 * so a test reads what the server would decide this tick instead of a
 * reimplementation that could drift from it.
 */

/* At most this many tiles of the ray's box are listed as blockers. */
#define TORIRSSERVER_LOS_BLOCKERS_MAX 16

struct ToriRSServerLosBlocker
{
    int x, z;
    int flags; /* raw collision flags (world/map/collision_map.h) */
};

struct ToriRSServerLosReading
{
    int level;
    int sx, sz, sw, sh; /* source footprint: south-west tile, width, height */
    int dx, dz, dw, dh; /* destination footprint */
    /** 1 when the scene has one built window holding both footprints' corner
     *  tiles; every routine answers 0 (blocked) when it does not. */
    int in_scene;
    /** ToriRSServer_SceneLineOfSight(..., extra 0): RuneScript `lineofsight`
     *  and HuntVis.LINEOFSIGHT. */
    int line_of_sight;
    /** ToriRSServer_SceneApproached: the AP / ranged-reach test -- 0 when the
     *  footprints overlap, else line_of_sight with extra
     *  COLL_FLAG_BLOCK_NPC_AND_PLAYERS (LostCity GameMap.isApproached). */
    int approached;
    /** ToriRSServer_SceneLineOfWalk(..., extra 0): `lineofwalk`. */
    int line_of_walk;
    /** The footprints overlap (approached is 0 for that reason alone). */
    int intersect;
    /** Chebyshev gap between the footprints: 0 overlapping, 1 adjacent. */
    int gap;
    int src_flags; /* collision flags under the source's south-west tile */
    int dst_flags; /* and the destination's */
    /** Tiles of the box spanning both footprints whose flags carry a sight
     *  bit (wall *_PROJ, LOC, LOC_PROJ_BLOCKER, BLOCK_NPC_AND_PLAYERS):
     *  the candidates that decided a `0`. A diagnostic list, not a ray trace. */
    int blocker_count;
    int blockers_truncated;
    struct ToriRSServerLosBlocker blockers[TORIRSSERVER_LOS_BLOCKERS_MAX];
};

/** Ask every line routine about one pair of footprints. Widths and heights
 *  must be >= 1. Never fails: a tile outside the scene reads as blocked,
 *  exactly as the routines answer it for the game. */
void
ToriRSServer_LosQuery(
    int level,
    int sx,
    int sz,
    int sw,
    int sh,
    int dx,
    int dz,
    int dw,
    int dh,
    struct ToriRSServerLosReading* out);

/** What an npc is aiming at, from the server's own fields. */
enum ToriRSServerPackTargetKind
{
    TORIRSSERVER_PACK_TARGET_NONE = 0,
    TORIRSSERVER_PACK_TARGET_PLAYER, /* combat_target, or a mode holding a pid */
    TORIRSSERVER_PACK_TARGET_NPC,    /* combat_target_npc (generation checked) */
};

struct ToriRSServerPackRow
{
    int slot; /* world slot (the tick log's key) */
    int type;
    int x, z, level;
    int size;
    int hitpoints;
    int max_hitpoints;
    int dying;         /* death_tick >= 0 */
    int attackrange;   /* the npc record's, 1 = melee */
    int mode;          /* LostCity npcmode numbering, see struct ToriRSServerNpc */
    int target_kind;   /* enum ToriRSServerPackTargetKind */
    int target_pid;    /* TARGET_PLAYER: the pid; else -1 */
    int target_slot;   /* TARGET_NPC: the world slot; else -1 */
    int target_type;   /* TARGET_NPC: that npc's type; else -1 */
    int target_via_mode; /* 1 when the player target is the MODE's, not combat */
    int face_entity;   /* raw latch: npc slot, FACE_PLAYER_BASE + pid, or -1 */
    int walk_x, walk_z; /* the queued waypoint (npc_walk / pursuit), or -1 */
    /** The tick log's newest npc_anim for this slot since it spawned:
     *  seq and the SERVER tick; -1 when the log is off or has none. */
    int anim_seq;
    int anim_tick;
    /** The npc's ranged reach to the player THIS tick, asked the way
     *  torirs_server_combat.c asks it before an npc with attackrange > 1
     *  fires: ToriRSServer_SceneApproached from the player's reach tile
     *  (1x1) to the npc's footprint -- backwards, LostCity
     *  PathingEntity.inApproachDistance. */
    int sees_player;
    /** Plain line of sight the same way round (extra 0): occupancy-blind. */
    int los_player;
    /** Chebyshev gap from the npc's footprint to the player's tile. */
    int gap_player;
};

/**
 * Every active npc on `pid`'s level whose footprint lies within `radius`
 * (Chebyshev, tile gap) of that player, nearest first: the NEAREST `max`
 * when more qualify. `only_slot` >= 0 reads that one world slot alone (-1:
 * every slot). Returns the count. `pid` must name an active player.
 */
int
ToriRSServer_NpcPackRead(
    struct ToriRSServer* srv,
    int pid,
    int radius,
    int only_slot,
    struct ToriRSServerPackRow* out,
    int max);

#endif
